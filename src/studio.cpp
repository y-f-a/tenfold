#include "studio.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>

#include "drums.h"
#include "fx.h"

namespace tf {

namespace {

double floorMod(double a, double m) {
    const double r = std::fmod(a, m);
    const double w = r < 0 ? r + m : r;
    // A hair below zero wraps to m itself in floating point; that position
    // would never play, so it is the start.
    return w >= m - 1e-9 ? 0.0 : w;
}

constexpr int kHistory = 4096;     // live commands remembered per part, for captures
constexpr int kReplayHeld = 96;    // replayed sounds a part can have on at once
constexpr int kReplayBit = 1 << 30;

int replayId(int id, int slot, int layer) {
    return kReplayBit | (std::clamp(layer, 0, kMaxClipLayers - 1) << 27) | (slot << 24) | (id & 0xFFFFFF);
}

// The lengths a clip snaps to, in beats.
// A take of a bar or more keeps its whole bars (a three-bar phrase stays
// three bars: rounding it to four would play a bar of silence every round);
// shorter ones snap to 1, 2 or 4 beats.
double snapLength(double beats) {
    if (beats >= 3.0)
        return std::clamp(std::round(beats / kBeatsPerBar), 1.0, 16.0) * kBeatsPerBar;
    static const double lengths[] = {1, 2, 4};
    double best = 4, bestErr = 1e9;
    for (double l : lengths) {
        const double err = std::fabs(std::log2(beats / l));
        if (err < bestErr) {
            bestErr = err;
            best = l;
        }
    }
    return best;
}

// Channel defaults for parts that don't say: a little room, a little pump.
const float kDefaultChannel[ChannelCount] = {0.8f, 0.5f, 0.5f, 0.15f, 0.0f, 0.6f, 0.0f, 0.0f};
const float kDefaultMaster[MasterCount] = {0.35f, 0.1f, 0.5f, 0.35f, 0.5f, 0.0f, 0.8f};

// The echo's divisions of the beat, picked by EchoTime.
const double kEchoBeats[] = {0.25, 0.5, 0.75, 1.0, 1.5, 2.0};

// A channel's DJ filter at v (0 low-pass .. 0.5 open .. 1 high-pass).
void setChannelFilter(Svf &fl, Svf &fr, float v, float &cached, float rate) {
    if (std::fabs(v - cached) < 0.002f)
        return;
    cached = v;
    float hz;
    if (v < 0.5f)
        hz = 60.0f * std::exp2(v / 0.5f * 8.4f); // 60 Hz .. 20 kHz
    else
        hz = 20.0f * std::exp2((v - 0.5f) / 0.5f * 9.6f); // 20 Hz .. 15 kHz
    fl.set(hz, 0.95f, rate);
    fr.set(hz, 0.95f, rate);
}

}

// An export's stems (exportStems): each tap is one stem's own channel strip
// (a voice's: its own filter, set as the part's channel is), its own room
// (the studio's, with the same settings, so each stem carries its own
// tail), and its own master section, which takes the gains the master gave
// the whole mix.
struct Studio::Stems {
    StemSink *sink = nullptr;
    StemOptions opt;
    struct Tap {
        int part = 0;
        bool voice = false;
        const float *dryL = nullptr, *dryR = nullptr; // what the engine played, before the channel
        Svf filtL, filtR;
        float filtSet = -1;
        Reverb reverb;
        TapeEcho echo;
        Svf masterL, masterR;
        float masterFiltSet = -1;
        Svf sideLp, lowBand;
        DcBlock dcL, dcR;
        float delayL[Limiter::W] = {}, delayR[Limiter::W] = {};
        int delayPos = 0;
        float outL[kBlock] = {}, outR[kBlock] = {};
        float preL[kBlock] = {}, preR[kBlock] = {}; // the block up to the master's drive
        float env = 0, envAt[kBlock] = {};          // how loud it is there, for its share of the drive
    };
    std::vector<std::unique_ptr<Tap>> taps;
    std::vector<const float *> tapL, tapR;
    // What the block's mixer did, kept for the taps: each part through its
    // channel, the gain it had at each sample (level, mute, pump), its pan,
    // filter and sends; and the master's gains at each sample.
    float postL[kMaxParts][kBlock] = {}, postR[kMaxParts][kBlock] = {};
    float gain[kMaxParts][kBlock] = {};
    float panL[kMaxParts] = {}, panR[kMaxParts] = {}, filt[kMaxParts] = {}, rs[kMaxParts] = {}, es[kMaxParts] = {};
    float lowK[kBlock] = {}, glue[kBlock] = {}, lim[kBlock] = {}, roomDuck[kBlock] = {};
    float echoGain[kBlock][2] = {}, shimGain[kBlock] = {};
    float driveL[kBlock] = {}, driveR[kBlock] = {}; // what the drive added to the mix
    // Each part's channel settings as the mixer has them this moment (Mute
    // and Solo set by the Song page take effect from the start of the block
    // they fall due in), for whether a note is heard.
    std::vector<const float *> channels;
    bool audible(int part) const {
        bool anySolo = false;
        for (const float *ch : channels)
            anySolo |= ch[Solo] > 0.5f;
        const float *ch = channels[size_t(part)];
        return ch[Mute] < 0.5f && (!anySolo || ch[Solo] > 0.5f);
    }
    float wet = 1, mgain = 1, master[MasterCount] = {};
    float echoSeconds = 0.5f;
};
static_assert(Limiter::W - 1 == Studio::kStemLatency, "the stems wait as long as the limiter looks ahead");

struct Studio::ClipEdit {
    enum State { Pending, Applying, Canceled, Rejected, Applied };
    std::atomic<State> state{Pending};
    ClipSet::Clip expected;
    ClipSet::Clip replacement;
    bool keepPhase = false;
    std::vector<size_t> captured;
    uint64_t captureRevision = 0;
};

struct Studio::PartState {
    std::unique_ptr<PartEngine> engine;
    bool direct = false; // has a monitor bus, mixed after the limiter: a part that monitors the microphone
    float monL[kBlock] = {}, monR[kBlock] = {};
    Svf monFiltL, monFiltR;
    float monFiltSet = -1;
    float channelTarget[ChannelCount] = {};
    float channelHome[ChannelCount] = {}; // as the part came: where starting over puts it
    float channel[ChannelCount] = {};
    float muteGain = 1;
    Svf filtL, filtR;
    float filtSet = -1;
    float peak = 0, rms = 0;
    float bufL[kBlock] = {}, bufR[kBlock] = {};

    struct Logged {
        double beat;
        Command c;
        bool recent;
    };
    std::vector<Logged> history;
    size_t historyHead = 0; // total ever written
    size_t recentConsumed = 0;
    uint64_t recentRevision = 0;

    using Event = ClipEvent;
    struct Clip {
        std::vector<Event> events;
        double length = 0; // beats; 0 = empty
        double anchor = 0; // a beat where the clip's position is 0
    };
    Clip clips[kClipSlots];
    // The last few takes, as the slots were before them, newest last, so a
    // take can be taken back: its slot gets its old clip, and the clip that
    // was playing plays again.
    static constexpr int kUndo = kUndoSteps;
    struct Before {
        std::vector<Event> events;
        double length = 0, anchor = 0;
        int slot = -1, playing = -1;
    };
    Before undo[kUndo];
    int undoCount = 0;
    // What Ctrl+Z took back, newest last, for Ctrl+Shift+Z; a new change
    // forgets it.
    Before redo[kUndo];
    int redoCount = 0;
    int playing = -1;
    int queued = -1;
    uint32_t takes = 0;       // clips made from what was played, ever
    bool catchUp = false;     // a new clip's first block also plays what it just passed
    bool catchUpHeld = false; // …only the sounds still held at that point, and settings
    double catchFrom = 0;     // where in the clip it joins (its window's start)
    double queuedAt = 0;
    bool stopQueued = false;
    double stopAt = 0;
    bool overdub = false;
    bool overdubSaved = false; // an undo step is open for this overdub pass
    bool overdubWrote = false; // an event was written into this overdub pass
    int overdubSlot = -1;      // the slot that open overdub undo step belongs to
    double overdubLastBeat = -1e18;
    int recording = -1;
    int waitingBeats = 0; // TakeOnHit, until the first live onset
    double recStart = 0, recEnd = -1, recOrigin = 0;
    int recLayerInto = -1; // a take that lands layered into this slot's clip
    double recFrom = -1e18; // a layer leaves out what was played before this beat
    bool recRecount = false; // a retake of a take already counted: its landing isn't a new one
    bool recAudio = false;   // the take is recorded audio: recSound is the clip
    Command recSound;
    int recMaxBars = 16;
    int held[kReplayHeld] = {};
    int heldCount = 0;

    // Voices (VoiceView): what the Song page set for some of them, and the
    // voices the loops hold, counted again whenever the loops change.
    struct VoiceSet {
        int key = -1;
        float level = 1;
        bool mute = false, solo = false;
    };
    VoiceSet voiceSet[kVoiceRows];
    int voiceSets = 0;
    // One of them is soloed: the others of its kind are silent. Layers
    // solo among layers, the other voices (pads, stems) among themselves.
    bool voiceSolo[2] = {};
    VoiceView voiceRow[kVoiceRows];
    int voiceRows = 0;
    uint64_t voiceSig = ~0ull; // what the loops were when they were last counted
    bool isLayer(int key) const { return engine->voiceLayer(key) >= 0; }
    // The level a voice is heard at, mutes and solos counted in.
    float voiceLevelOf(int key) const {
        const bool solo = voiceSolo[isLayer(key) ? 1 : 0];
        for (int i = 0; i < voiceSets; ++i)
            if (voiceSet[i].key == key)
                return voiceSet[i].mute || (solo && !voiceSet[i].solo) ? 0.0f : voiceSet[i].level;
        return solo ? 0.0f : 1.0f;
    }
    void voicesChanged() {
        voiceSolo[0] = voiceSolo[1] = false;
        int keys[kVoiceRows];
        float levels[kVoiceRows];
        for (int i = 0; i < voiceSets; ++i)
            voiceSolo[isLayer(voiceSet[i].key) ? 1 : 0] |= voiceSet[i].solo;
        for (int i = 0; i < voiceSets; ++i) {
            keys[i] = voiceSet[i].key;
            levels[i] = voiceLevelOf(voiceSet[i].key);
        }
        engine->voiceLevels(keys, levels, voiceSets, voiceSolo[0] ? 0.0f : 1.0f);
    }
    // The voices in the loops: every clip's commands asked which they
    // sound, the most played kept when there are more than fit, in the
    // order of their keys.
    void countVoices() {
        struct Tally {
            int key, hits;
        };
        constexpr int kMost = 96;
        Tally t[kMost];
        int n = 0;
        for (const Clip &clip : clips) {
            if (clip.length <= 0)
                continue;
            for (const Event &e : clip.events) {
                int keys[kVoiceKeys];
                const int k = std::min(kVoiceKeys, engine->voicesOf(e.c, e.layer, keys));
                for (int j = 0; j < k; ++j) {
                    int at = 0;
                    while (at < n && t[at].key != keys[j])
                        ++at;
                    if (at == n) {
                        if (n == kMost)
                            continue;
                        t[n++] = {keys[j], 0};
                    }
                    ++t[at].hits;
                }
            }
        }
        if (n > kVoiceRows) {
            std::partial_sort(t, t + kVoiceRows, t + n, [](const Tally &a, const Tally &b) { return a.hits > b.hits; });
            n = kVoiceRows;
        }
        // The loop's layers first, then the other voices, each by key.
        std::sort(t, t + n, [&](const Tally &a, const Tally &b) {
            const bool la = isLayer(a.key), lb = isLayer(b.key);
            return la != lb ? la : a.key < b.key;
        });
        VoiceView was[kVoiceRows];
        std::copy(voiceRow, voiceRow + kVoiceRows, was);
        const int wasRows = voiceRows;
        for (int i = 0; i < n; ++i) {
            voiceRow[i] = {t[i].key, t[i].hits, 0.0f, engine->voiceLayer(t[i].key)};
            for (int j = 0; j < wasRows; ++j)
                if (was[j].key == t[i].key)
                    voiceRow[i].heard = was[j].heard;
        }
        voiceRows = n;
    }
};

struct Studio::Impl : AudioContext {
    float rate = 48000;
    Transport transportState;
    Harmony harmonyState;
    double blockTime = 0; // touch clock at the block's first sample

    const Transport &transport() const override { return transportState; }
    const Harmony &harmony() const override { return harmonyState; }
    double now() const override { return blockTime; }
    int offsetOf(double t, int n) const override {
        if (t <= 0)
            return 0;
        const double o = (t - blockTime) * double(rate);
        return o <= 0 ? 0 : o >= double(n) ? n - 1 : int(o);
    }
    void pump(int offset, float strength) override {
        if (pumpCount < 8)
            pumps[pumpCount++] = {std::clamp(offset, 0, kBlock - 1), clampf(strength, 0, 1)};
    }
    void setChord(int root, const int *tones, int count) override {
        Harmony &h = harmonyState;
        count = std::clamp(count, 1, 4);
        bool same = h.chordRoot == root && h.chordCount == count;
        for (int i = 0; i < count; ++i)
            same = same && h.chordTones[i] == tones[i];
        if (same)
            return;
        h.chordRoot = root;
        h.chordCount = count;
        for (int i = 0; i < count; ++i)
            h.chordTones[i] = tones[i];
        ++h.chordSeq;
    }
    const float *duck() const override { return duckEnv; }
    const float *input() const override { return inputLive ? inBlock : nullptr; }
    float *monitor(int channel) override { return channel ? monitorR : monitorL; }
    void note(int key, float midi, float velocity, int offset, int length) override {
        if (!midiTap || !midiTap->load(std::memory_order_relaxed) || !midiQueue || activePart < 0)
            return;
        Studio::LiveNote ev;
        ev.part = activePart;
        ev.key = key;
        ev.midi = midi;
        ev.velocity = clampf(velocity, 0.0f, 1.0f);
        ev.lengthSamples = length;
        const int64_t at = int64_t(transportState.sample) + offset;
        ev.sample = uint64_t(std::max<int64_t>(0, at));
        midiQueue->push(ev);
    }
    int activePart = -1;
    std::atomic<bool> *midiTap = nullptr;
    SpscQueue<Studio::LiveNote, 4096> *midiQueue = nullptr;
    float *monitorL = nullptr, *monitorR = nullptr;
    float directEnv = 0; // the monitor bus's own limiter
    float inBlock[kBlock] = {};
    bool inputLive = false;
    // The monitored parts' own path round the limiter: the master filter
    // and gain, no look-ahead.
    Svf directL, directR;
    float directFiltSet = -1;

    struct Pump {
        int offset;
        float strength;
    };
    Pump pumps[8];
    int pumpCount = 0;
    float duckEnv[kBlock] = {};
    float duckTarget = 0, duckLevel = 0;

    // Messages timed later than the coming block (a part scheduling ahead, a
    // mixer move set for the bar line), held until their block.
    static constexpr int kPending = 1024;
    SpscQueue<Studio::DebugEvent, 16384> debug;
    StudioMsg pending[kPending];
    int pendingCount = 0;
    bool dispatching = false;

    float masterTarget[MasterCount] = {};
    float master[MasterCount] = {};
    Reverb reverb;
    TapeEcho echo;
    Saturator satL, satR;
    Svf masterL, masterR;
    float masterFiltSet = -1;
    Svf sideLp, lowBand;
    float lowEnv = 0, glueEnv = 0;
    DcBlock dcL, dcR;
    Limiter limiter;

    bool metronome = false;
    bool metronomeHeld = false; // on, but silent while the song is paused
    // On (until the player turns it off), Space and overdubs pull onsets
    // toward the sixteenths; off, a loop keeps the playing as it was heard.
    bool quantise = true;
    float clickEnv = 0, clickPhase = 0, clickHz = 1000;
    long lastBeat = -1;

    float cpu = 0, cpuPeak = 0, peak = 0, rms = 0;
    uint64_t lastPublish = 0;

    std::unique_ptr<Studio::Stems> stems; // an export's (exportStems), else none
};

namespace {

// A part's engine during an export: it plays as it would, and says what
// notes it sounds; beside it, the voices split from it (addVoice), each a
// twin of it hearing only its share of the commands, in a context that
// gives it the studio's clock, harmony and pump but lets it change none of
// them (the part itself sets the chord and pumps the mix).
class FanOut : public PartEngine {
public:
    struct PartContext : AudioContext {
        AudioContext *s = nullptr;
        StemSink *sink = nullptr;
        int part = 0;
        const Studio::Stems *stems = nullptr; // whether the mix hears the part (no mute, no solo elsewhere)
        const Transport &transport() const override { return s->transport(); }
        const Harmony &harmony() const override { return s->harmony(); }
        double now() const override { return s->now(); }
        int offsetOf(double t, int n) const override { return s->offsetOf(t, n); }
        void pump(int offset, float strength) override { s->pump(offset, strength); }
        void setChord(int root, const int *tones, int count) override { s->setChord(root, tones, count); }
        const float *duck() const override { return s->duck(); }
        const float *input() const override { return s->input(); }
        float *monitor(int channel) override { return s->monitor(channel); }
        void note(int key, float midi, float velocity, int offset, int length) override {
            // A note the mix doesn't hear (the Song page has the part
            // muted) isn't in the MIDI either: it only ends what its key held.
            // Judged by the mute as it stands now, as the block this note
            // plays in hears it: a part brought back on the ONE of a drop
            // has its mute lifted before that block's notes are played.
            if (stems && !stems->audible(part)) {
                if (length > 0)
                    return;
                midi = -1;
            }
            const int64_t at = int64_t(s->transport().sample) + offset;
            sink->note(part, uint64_t(std::max<int64_t>(0, at)), key, midi, velocity, length);
        }
    };
    struct VoiceContext : AudioContext {
        AudioContext *s = nullptr;
        float monL[kBlock] = {}, monR[kBlock] = {};
        const Transport &transport() const override { return s->transport(); }
        const Harmony &harmony() const override { return s->harmony(); }
        double now() const override { return s->now(); }
        int offsetOf(double t, int n) const override { return s->offsetOf(t, n); }
        void pump(int, float) override {}
        void setChord(int, const int *, int) override {}
        const float *duck() const override { return s->duck(); }
        const float *input() const override { return s->input(); }
        float *monitor(int channel) override { return s->monitor(channel) ? (channel ? monR : monL) : nullptr; }
    };
    struct Voice {
        std::unique_ptr<PartEngine> engine;
        std::function<bool(Command &)> keep;
        VoiceContext ctx;
        float bufL[kBlock] = {}, bufR[kBlock] = {};
    };

    FanOut(std::unique_ptr<PartEngine> inner, AudioContext *studio, StemSink *sink, int part,
           const Studio::Stems *stems)
        : m_inner(std::move(inner)) {
        m_ctx.stems = stems;
        m_ctx.s = studio;
        m_ctx.sink = sink;
        m_ctx.part = part;
    }
    Voice *add(std::unique_ptr<PartEngine> twin, std::function<bool(Command &)> keep, float rate) {
        auto v = std::make_unique<Voice>();
        twin->init(rate);
        v->engine = std::move(twin);
        v->keep = std::move(keep);
        v->ctx.s = m_ctx.s;
        m_voices.push_back(std::move(v));
        return m_voices.back().get();
    }

    void init(float rate) override { m_inner->init(rate); }
    void command(const Command &c, AudioContext &) override {
        m_inner->command(c, m_ctx);
        for (auto &v : m_voices) {
            Command mine = c;
            if (v->keep(mine))
                v->engine->command(mine, v->ctx);
        }
    }
    void render(float *l, float *r, int n, AudioContext &) override {
        m_inner->render(l, r, n, m_ctx);
        for (auto &v : m_voices) {
            std::fill(v->bufL, v->bufL + n, 0.0f);
            std::fill(v->bufR, v->bufR + n, 0.0f);
            std::fill(v->ctx.monL, v->ctx.monL + n, 0.0f);
            std::fill(v->ctx.monR, v->ctx.monR + n, 0.0f);
            v->engine->render(v->bufL, v->bufR, n, v->ctx);
            for (int i = 0; i < n; ++i) {
                v->bufL[i] += v->ctx.monL[i];
                v->bufR[i] += v->ctx.monR[i];
            }
        }
    }
    void silence(bool hard) override {
        m_inner->silence(hard);
        for (auto &v : m_voices)
            v->engine->silence(hard);
    }
    void publish(float *data) override { m_inner->publish(data); }
    int voices() const override { return m_inner->voices(); }
    bool layersDropDoubles() const override { return m_inner->layersDropDoubles(); }
    void clipChanged(int slot, bool clearBase = false) override {
        m_inner->clipChanged(slot, clearBase);
        for (auto &v : m_voices)
            v->engine->clipChanged(slot, clearBase);
    }
    std::unique_ptr<PartEngine> twin() const override { return m_inner->twin(); }
    // The Song page's voices are the part's own business; each voice of
    // the export hears the same levels.
    int voicesOf(const Command &c, int layer, int *keys) const override { return m_inner->voicesOf(c, layer, keys); }
    bool voiceApply(Command &c, float level) const override { return m_inner->voiceApply(c, level); }
    int voiceLayer(int key) const override { return m_inner->voiceLayer(key); }
    int clipLayers() const override { return m_inner->clipLayers(); }
    bool voicesTakeLevel() const override { return m_inner->voicesTakeLevel(); }
    int voicesEpoch() const override { return m_inner->voicesEpoch(); }
    void voiceLevels(const int *keys, const float *levels, int n, float rest) override {
        m_inner->voiceLevels(keys, levels, n, rest);
        for (auto &v : m_voices)
            v->engine->voiceLevels(keys, levels, n, rest);
    }

private:
    std::unique_ptr<PartEngine> m_inner;
    PartContext m_ctx;
    std::vector<std::unique_ptr<Voice>> m_voices;
};

}

Studio::Studio(float rate)
    : m_rate(rate), d(std::make_unique<Impl>()), m_recentDrums(std::make_unique<TripleBuffer<RecentDrums>>()) {
    d->rate = rate;
    d->midiTap = &m_midiTap;
    d->midiQueue = &m_midiNotes;
    d->transportState.rate = rate;
    d->transportState.bpm = 124;
    d->transportState.beatsPerSample = 124.0 / 60.0 / rate;
    d->harmonyState.tuning.set(9, 0, 4, false);
    d->reverb.init(rate);
    d->echo.init(rate);
    d->limiter.init(rate);
    d->sideLp.set(120.0f, 0.7f, rate);
    d->lowBand.set(150.0f, 0.7f, rate);
    for (int i = 0; i < MasterCount; ++i)
        d->master[i] = d->masterTarget[i] = kDefaultMaster[i];
    m_record.assign(kRecordFrames * 2, 0.0f);
    m_input.assign(kInputRing, 0.0f);
}

Studio::~Studio() = default;

int Studio::addPart(std::unique_ptr<PartEngine> engine, const float *channel, bool monitors) {
    auto p = std::make_unique<PartState>();
    p->direct = monitors;
    engine->init(m_rate);
    p->engine = std::move(engine);
    for (int i = 0; i < ChannelCount; ++i)
        p->channel[i] = p->channelTarget[i] = p->channelHome[i] = channel ? channel[i] : kDefaultChannel[i];
    p->history.resize(kHistory);
    for (auto &u : p->undo)
        u.events.reserve(kClipEvents);
    for (auto &u : p->redo)
        u.events.reserve(kClipEvents);
    for (auto &c : p->clips)
        c.events.reserve(kClipEvents);
    m_parts.push_back(std::move(p));
    return int(m_parts.size()) - 1;
}

PartEngine *Studio::engine(int part) const {
    return part >= 0 && part < int(m_parts.size()) ? m_parts[size_t(part)]->engine.get() : nullptr;
}

bool Studio::post(const StudioMsg &m) {
    std::lock_guard lock(m_postLock);
    return m_queue.push(m);
}

int Studio::activeVoices() const {
    int n = 0;
    for (auto &p : m_parts)
        n += p->engine->voices();
    return n;
}

// --- clips ------------------------------------------------------------------

namespace {

void sortClip(std::vector<Studio::PartState::Event> &e) {
    std::stable_sort(e.begin(), e.end(), [](const auto &a, const auto &b) { return a.pos < b.pos; });
}

bool sameLayer0Params(const std::vector<Studio::PartState::Event> &a,
                      const std::vector<Studio::PartState::Event> &b) {
    size_t i = 0, j = 0;
    auto next = [](const std::vector<Studio::PartState::Event> &v, size_t &k) {
        while (k < v.size() && (v[k].layer != 0 || v[k].c.type != Command::Param))
            ++k;
        return k < v.size();
    };
    while (true) {
        const bool ha = next(a, i), hb = next(b, j);
        if (ha != hb)
            return false;
        if (!ha)
            return true;
        if (std::fabs(a[i].pos - b[j].pos) > 1e-6 || a[i].c.i[0] != b[j].c.i[0] || a[i].c.f[0] != b[j].c.f[0] ||
            a[i].c.f[1] != b[j].c.f[1])
            return false;
        ++i;
        ++j;
    }
}

bool sameClipContent(const ClipSet::Clip &expected, double length, const std::vector<ClipEvent> &events) {
    return expected.length == length &&
           std::equal(expected.events.begin(), expected.events.end(), events.begin(), events.end(),
                      [](const ClipEvent &a, const ClipEvent &b) {
                          return a.pos == b.pos && a.layer == b.layer && a.c.type == b.c.type &&
                                 a.c.flags == b.c.flags && a.c.id == b.c.id && a.c.t == b.c.t &&
                                 std::equal(std::begin(a.c.i), std::end(a.c.i), std::begin(b.c.i)) &&
                                 std::equal(std::begin(a.c.f), std::end(a.c.f), std::begin(b.c.f));
                      });
}

}

bool Studio::sameClip(const ClipSet::Clip &a, const ClipSet::Clip &b) {
    return sameClipContent(a, b.length, b.events);
}

static void releaseHeld(Studio::PartState &p, Studio::Impl &s) {
    for (int i = 0; i < p.heldCount; ++i) {
        Command off;
        off.type = Command::Off;
        off.id = p.held[i];
        p.engine->command(off, s);
    }
    p.heldCount = 0;
}

// Keeps a slot as it is, so the change about to be made (a take, an edit)
// can be taken back. The vectors' room is reserved, so this never allocates.
static Studio::PartState::Before &keepForUndo(Studio::PartState &p, int slot, bool fresh = true) {
    if (fresh)
        p.redoCount = 0; // a new change: what was taken back can't come back
    if (p.undoCount == Studio::PartState::kUndo) {
        for (int i = 1; i < Studio::PartState::kUndo; ++i)
            std::swap(p.undo[i - 1], p.undo[i]);
        --p.undoCount;
    }
    auto &before = p.undo[p.undoCount++];
    const auto &clip = p.clips[slot];
    before.events.assign(clip.events.begin(), clip.events.end());
    before.length = clip.length;
    before.anchor = clip.anchor;
    before.slot = slot;
    before.playing = p.playing;
    return before;
}

static void stopClip(Studio::PartState &p, Studio::Impl &s) {
    releaseHeld(p, s);
    p.playing = -1;
    p.stopQueued = false;
}

static void startClip(Studio::PartState &p, Studio::Impl &s, int slot, double anchor) {
    if (p.playing >= 0)
        releaseHeld(p, s);
    p.playing = slot;
    p.clips[slot].anchor = anchor;
    p.queued = -1;
    p.stopQueued = false;
    p.catchUp = false;
    // A clip of recorded audio started part way (launched at a bar its
    // sound began before, a take landing off its bar line, one coming back
    // with Ctrl+Z) joins its audio where it is, at once, rather than a pass
    // later.
    for (const auto &e : p.clips[slot].events)
        if (e.c.flags & Command::Sampled) {
            p.catchUp = true;
            p.catchUpHeld = true;
            p.catchFrom = 0;
            break;
        }
}

// Makes a clip from what the part played between beats b0 and b1. With
// stretch, the take is scaled to the snapped length (a rhythm tapped in its
// own time); without, it is cut to it (a recording in the studio's time).
static void debugOn(Studio::Impl &s, int part, int src, const Command &c) {
    if (c.type != Command::On && c.type < Command::User)
        return;
    Studio::DebugEvent e;
    e.kind = 0;
    e.part = part;
    e.src = src;
    e.t = c.t > 0 ? c.t : s.blockTime;
    e.heard = std::max(e.t, s.blockTime);
    const Transport &tr = s.transportState;
    e.beat = tr.beat + (e.heard - s.blockTime) / tr.secondsPerBeat();
    e.id = c.id;
    e.i0 = c.i[0];
    e.flags = c.flags;
    e.v = c.f[0];
    e.type = int(c.type);
    s.debug.push(e);
}

static void debugClip(Studio::Impl &s, int part, const Studio::PartState &p, int slot, double b0, double b1);

// play: start it at once (a new loop); a take about to be layered into the
// playing loop isn't started, so that loop plays on undisturbed.
static void makeClip(Studio::PartState &p, Studio::Impl &s, int slot, double b0, double b1, float quantize,
                     double anchor, bool stretch, double playedFrom = -1e18, bool play = true) {
    const double raw = b1 - b0;
    if (slot < 0 || slot >= kClipSlots || raw < 0.2)
        return;
    const double len = snapLength(raw);
    const double k = stretch ? len / raw : 1.0;
    auto &clip = p.clips[slot];
    const int prevRedo = p.redoCount;
    keepForUndo(p, slot);
    if (p.playing == slot)
        stopClip(p, s);
    clip.events.clear();
    clip.length = len;

    struct Open {
        int id;
        double origPos, newPos;
    };
    Open open[64];
    int openCount = 0;
    const size_t head = p.historyHead;
    const size_t from = head > size_t(kHistory) ? head - size_t(kHistory) : 0;
    constexpr double eps = 1e-6;
    constexpr double grid = 0.25;
    // A take reaches an eighth of a beat early at both ends: a note landed a
    // hair before the bar line belongs to that bar, not to the one before.
    // (A first loop's window sits where the grid fits the playing best, not
    // on its first hit, so that hit may land just before it.)
    const double early = 0.125;
    bool playedOnTheOne = false;
    // Positions in the clip count from the anchor. A take in the studio's
    // time may start anywhere (the last cycle of a pattern played across a
    // bar line); its anchor is on the bar grid, so the clip keeps its place
    // against the bars when it is launched again. The window's start is at
    // `start` in the clip, and the loop joins there.
    const double origin = stretch ? b0 : anchor;
    const double start = stretch ? 0.0 : b0 - origin;
    // What was already going on when a take in the studio's time began: a
    // note still held (a bass root landed before the bar and held through
    // it) and the last setting of each knob. Both go in at the clip's start,
    // so the loop sounds the way the take did.
    if (!stretch) {
        Command held[32];
        Command heldMove[32]; // the last Move of each held sound (a slide into the bar)
        bool heldMoved[32] = {};
        int heldCount = 0;
        Command knobs[32];
        int knobCount = 0;
        for (size_t h = from; h < head; ++h) {
            const auto &lg = p.history[h % size_t(kHistory)];
            if (lg.beat >= b0 - early - eps)
                break;
            const Command &c = lg.c;
            // A layer carries in no sound begun before it: that one is the
            // loop's own, and it would sound twice.
            if (c.type == Command::On && !(c.flags & Command::Quantize) && lg.beat >= playedFrom - eps) {
                // A sound already held, struck again with the same id (a
                // chop going round on the Sampler) is still one sound: the
                // newest strike stands for it, and its one Off ends it.
                int i = 0;
                while (i < heldCount && held[i].id != c.id)
                    ++i;
                if (i < heldCount) {
                    held[i] = c;
                    heldMoved[i] = false;
                } else if (heldCount < 32) {
                    heldMoved[heldCount] = false;
                    held[heldCount++] = c;
                }
            } else if (c.type == Command::Move) {
                for (int i = 0; i < heldCount; ++i)
                    if (held[i].id == c.id) {
                        heldMove[i] = c;
                        heldMoved[i] = true;
                    }
            } else if (c.type == Command::Off) {
                for (int i = 0; i < heldCount; ++i)
                    if (held[i].id == c.id) {
                        --heldCount;
                        held[i] = held[heldCount];
                        heldMove[i] = heldMove[heldCount];
                        heldMoved[i] = heldMoved[heldCount];
                        break;
                    }
            } else if (c.type == Command::Param && lg.beat >= playedFrom - eps) {
                // A layer carries in no setting made before it either: the
                // loop has its own, and it would set it again in the middle.
                int i = 0;
                while (i < knobCount && knobs[i].i[0] != c.i[0])
                    ++i;
                if (i < 32) {
                    knobs[i] = c;
                    knobCount = std::max(knobCount, i + 1);
                }
            }
        }
        for (int i = 0; i < knobCount; ++i)
            clip.events.push_back({floorMod(start, len), knobs[i], -1e18});
        for (int i = 0; i < heldCount && openCount < 64; ++i) {
            clip.events.push_back({floorMod(start, len), held[i], -1e18});
            if (heldMoved[i])
                clip.events.push_back({floorMod(start, len), heldMove[i], -1e18});
            open[openCount++] = {held[i].id, start, start};
        }
    }
    for (size_t h = from; h < head; ++h) {
        const auto &lg = p.history[h % size_t(kHistory)];
        if (lg.beat >= b1 - 0.12 && (lg.c.type == Command::On || (lg.c.flags & Command::Quantize)))
            playedOnTheOne = true;
        if (lg.beat < b0 - early - eps || lg.beat >= b1 - early - eps)
            continue;
        // A layer holds only what was played over the loop, never the
        // playing the loop was made from, its settings included: those are
        // the loop's already, and a part that keeps them per layer would
        // set them twice.
        if (lg.beat < playedFrom - eps)
            continue;
        if (int(clip.events.size()) >= kClipEvents - 64)
            break;
        double pos = (lg.beat - origin) * k;
        // A note reached early (a hair before the window) starts it.
        if (!stretch && pos < start)
            pos = start;
        Command c = lg.c;
        if (c.type == Command::On || (c.flags & Command::Quantize)) {
            const double target = std::round(pos / grid) * grid;
            const double q = pos + double(quantize) * (target - pos);
            if (c.type == Command::On) {
                // (One entry a sound: a held one struck again is still it.)
                int i = 0;
                while (i < openCount && open[i].id != c.id)
                    ++i;
                if (i < openCount)
                    open[i] = {c.id, pos, q};
                else if (openCount < 64)
                    open[openCount++] = {c.id, pos, q};
            }
            pos = q;
        } else if (c.type == Command::Move) {
            bool found = false;
            for (int i = 0; i < openCount; ++i)
                if (open[i].id == c.id) {
                    pos = open[i].newPos + std::max(0.0, pos - open[i].origPos);
                    found = true;
                    break;
                }
            if (!found)
                continue; // movement of something that started before the take
        } else if (c.type == Command::Off) {
            bool found = false;
            for (int i = 0; i < openCount; ++i)
                if (open[i].id == c.id) {
                    pos = open[i].newPos + std::max(1.0 / 64, pos - open[i].origPos);
                    open[i] = open[--openCount];
                    found = true;
                    break;
                }
            if (!found)
                continue; // the end of something that started before the take
        }
        // (In a first loop, a hit a hair before its ONE plays just before
        // the ONE comes round.)
        clip.events.push_back({pos < 0 && !stretch ? 0.0 : floorMod(pos, len), c, -1e18});
    }
    // Sounds still held when the take ended stop just before it comes round.
    for (int i = 0; i < openCount; ++i) {
        Command off;
        off.type = Command::Off;
        off.id = open[i].id;
        clip.events.push_back({floorMod(start + len - 1.0 / 32, len), off, -1e18});
    }
    sortClip(clip.events);
    if (clip.events.empty()) {
        // Nothing was caught: the slot goes back to what it held, and redo
        // history stays intact (including a Retake that just popped a take).
        auto &b = p.undo[--p.undoCount];
        p.redoCount = prevRedo;
        clip.events.assign(b.events.begin(), b.events.end());
        clip.length = b.length;
        clip.anchor = b.anchor;
        if (b.playing == slot && clip.length > 0)
            startClip(p, s, slot, clip.anchor);
        return;
    }
    if (std::getenv("TENFOLD_DEBUG")) {
        std::fprintf(stderr, "tenfold: clip slot %d len %.3f anchor %.4f now %.4f:", slot, len, anchor, s.transportState.beat);
        for (auto &e : clip.events)
            std::fprintf(stderr, " %d@%.4f", int(e.c.type), e.pos);
        std::fprintf(stderr, "\n");
    }
    p.engine->clipChanged(slot, true);
    if (!play) {
        clip.anchor = anchor;
        ++p.takes;
        return;
    }
    startClip(p, s, slot, anchor);
    p.catchFrom = floorMod(start, len);
    ++p.takes;
    // A loop closed by a key rather than a note on its ONE (Space with nothing
    // playing) starts a moment after its downbeat: play what it just passed.
    p.catchUp = stretch && !playedOnTheOne;
    // A take whose end already passed (Space pressed just after a bar line)
    // starts part way in: the sounds held at that point, and the settings
    // before it, play at once rather than a whole loop later.
    if (!stretch && s.transportState.beat > b1 + 1e-6) {
        p.catchUp = true;
        p.catchUpHeld = true;
    } else {
        p.catchUpHeld = false;
    }
}

// a ← a + b. Layered: both at once, the shorter repeated to the longer's
// length, each in its place against the bars. Chained: a, then b. b stays.
// Kept for Ctrl+Z; `count` says whether it counts as a take of its own.
static bool mergeInto(Studio::PartState &p, Studio::Impl &s, int a, int b, bool chain, bool count) {
    if (a < 0 || a >= kClipSlots || b < 0 || b >= kClipSlots || a == b || p.clips[a].length <= 0 ||
        p.clips[b].length <= 0)
        return false;
    auto &before = keepForUndo(p, a); // also the source for a's own events
    const auto &other = p.clips[b];
    const double lenA = before.length, lenB = other.length;
    const double len = chain ? lenA + lenB : std::max(lenA, lenB);
    // A playing clip that keeps its length plays straight on: its events are
    // swapped under it, and what it holds now stays held (its own events
    // keep their ids, so their Offs still come). Only a clip that grows
    // starts again from its new top.
    const bool was = p.playing == a;
    const bool restart = was && std::fabs(len - lenA) > 1e-9;
    if (restart)
        stopClip(p, s);
    auto &dst = p.clips[a];
    dst.events.clear();
    dst.length = len;
    dst.anchor = before.anchor;
    // The other clip's sounds get ids of their own, so a note in one never
    // ends a note in the other.
    auto otherId = [](Command c) {
        c.id ^= 0x800000;
        return c;
    };
    auto room = [&] { return int(dst.events.size()) < kClipEvents; };
    if (chain) {
        for (const auto &e : before.events)
            if (room())
                dst.events.push_back(e);
        for (const auto &e : other.events)
            if (room())
                dst.events.push_back({lenA + e.pos, otherId(e.c), -1e18, e.layer});
    } else {
        // Layered, the other clip plays on layers of its own, above the
        // ones this clip has (a mono part gives each layer its own voice);
        // its ids stay as they were, the layer telling them apart.
        int top = 0;
        for (const auto &e : before.events)
            top = std::max(top, e.layer);
        const int layers = p.engine ? std::clamp(p.engine->clipLayers(), 1, kMaxClipLayers) : kClipLayers;
        for (double k = 0; k < len - 1e-9; k += lenA)
            for (const auto &e : before.events)
                if (room())
                    dst.events.push_back({k + e.pos, e.c, -1e18, e.layer});
        const double shift = floorMod(other.anchor - before.anchor, lenB);
        for (double k = 0; k < len - 1e-9; k += lenB)
            for (const auto &e : other.events)
                if (room())
                    dst.events.push_back({floorMod(k + e.pos + shift, len),
                                          top + 1 + e.layer < layers ? e.c : otherId(e.c), -1e18,
                                          std::min(layers - 1, top + 1 + e.layer)});
    }
    // Hits the hand played along with the loop come in again in the layer,
    // a hair off the loop's own: on a part that says so, they are left out
    // (with their Offs). Marked first, then removed; nothing allocates.
    if (!chain && p.engine && p.engine->layersDropDoubles()) {
        int top = 0;
        for (const auto &e : before.events)
            top = std::max(top, e.layer);
        auto near = [&](double x, double y) { return std::fabs(floorMod(x - y + len / 2, len) - len / 2) < 0.125; };
        const size_t n = std::min(dst.events.size(), size_t(kClipEvents));
        uint8_t drop[kClipEvents] = {};
        int ids[64];
        int idCount = 0;
        for (size_t i = 0; i < n; ++i) {
            const auto &e = dst.events[i];
            if (e.layer <= top || e.c.type == Command::Off || e.c.type == Command::Move || e.c.type == Command::Param)
                continue;
            for (size_t k = 0; k < n; ++k) {
                const auto &f = dst.events[k];
                if (f.layer <= top && f.c.type == e.c.type && f.c.i[0] == e.c.i[0] && near(f.pos, e.pos)) {
                    drop[i] = 1;
                    if (idCount < 64)
                        ids[idCount++] = e.c.id;
                    break;
                }
            }
        }
        for (size_t i = 0; i < n; ++i)
            if (dst.events[i].layer > top && dst.events[i].c.type == Command::Off)
                for (int k = 0; k < idCount; ++k)
                    drop[i] |= dst.events[i].c.id == ids[k];
        size_t w = 0;
        for (size_t i = 0; i < dst.events.size(); ++i)
            if (i >= n || !drop[i])
                dst.events[w++] = dst.events[i];
        dst.events.resize(w);
    }
    sortClip(dst.events);
    if (restart)
        startClip(p, s, a, dst.anchor);
    if (count)
        ++p.takes;
    return true;
}

// A clip of recorded audio: one sound, the take's audio, which the part's
// engine keeps. It sits at the clip's start and comes round with it; the
// window b0..b1 needn't start on the bar (a word sung before the ONE), so
// the sound says how far into the audio the clip's start falls. joinedLate:
// the loop's start has passed already (a take landing after its bar line,
// a loop that sets the tempo as Space is pressed), so it joins part way
// in, the audio in its place.
static void makeAudioClip(Studio::PartState &p, Studio::Impl &s, int slot, double b0, double b1, double origin,
                          Command sound, bool play, bool joinedLate) {
    const double raw = b1 - b0;
    if (slot < 0 || slot >= kClipSlots || raw < 0.2)
        return;
    const double len = snapLength(raw);
    auto &clip = p.clips[slot];
    keepForUndo(p, slot);
    if (p.playing == slot)
        stopClip(p, s);
    clip.events.clear();
    clip.length = len;
    clip.anchor = origin;
    sound.type = Command::On;
    sound.flags |= Command::Sampled;
    sound.i[3] = int(std::lround(floorMod(origin - b0, len) * s.transportState.samplesPerBeat()));
    clip.events.push_back({0.0, sound, -1e18, 0});
    ++p.takes;
    if (!play)
        return;
    (void)joinedLate; // startClip joins a clip of audio in place, late or not
    startClip(p, s, slot, origin);
}

static void debugClip(Studio::Impl &s, int part, const Studio::PartState &p, int slot, double b0, double b1) {
    if (slot < 0 || slot >= kClipSlots)
        return;
    const auto &clip = p.clips[slot];
    Studio::DebugEvent e;
    e.kind = 1;
    e.part = part;
    e.src = slot;
    e.a = b0;
    e.b = b1;
    e.len = clip.length;
    e.anchor = clip.anchor;
    e.events = int(clip.events.size());
    e.heard = s.blockTime;
    e.beat = s.transportState.beat;
    s.debug.push(e);
    int n = 0;
    for (const auto &ev : clip.events) {
        if (++n > 400)
            break;
        Studio::DebugEvent x;
        x.kind = 2;
        x.part = part;
        x.src = slot;
        x.a = ev.pos;
        x.type = int(ev.c.type);
        x.id = ev.c.id;
        x.i0 = ev.c.i[0];
        x.flags = ev.c.flags;
        x.v = ev.c.f[0];
        s.debug.push(x);
    }
}

bool Studio::popDebug(DebugEvent &e) { return d->debug.pop(e); }

bool Studio::popLiveNote(LiveNote &out) { return m_midiNotes.pop(out); }

void Studio::apply(const StudioMsg &m) {
    Impl &s = *d;
    Transport &tr = s.transportState;
    const double nowBeat = tr.beat;
    auto beatOf = [&](double t) {
        if (t <= 0)
            return nowBeat;
        return nowBeat + (t - s.blockTime) * tr.bpm / 60.0;
    };
    auto nextBar = [&] { return std::ceil(nowBeat / kBeatsPerBar - 1e-9) * kBeatsPerBar; };
    const bool hasPart = m.part >= 0 && m.part < int(m_parts.size());
    PartState *p = hasPart ? m_parts[size_t(m.part)].get() : nullptr;

    switch (m.kind) {
    case StudioMsg::ToPart: {
        if (!p)
            return;
        const Command &c = m.cmd;
        const bool later = !s.dispatching && c.t > s.blockTime + double(kBlock) / double(s.rate) &&
                           s.pendingCount < Impl::kPending;
        // Kept where it is heard. One that reached the studio after its
        // time (the touch's frame older than this block: the wait for the
        // block, a drum reading how hard it landed) plays now, at the
        // block's start, and the player hears it there and plays to that,
        // so a loop keeps it there too, not at the earlier time it carries.
        const double b = later ? beatOf(c.t) : std::max(beatOf(c.t), nowBeat);
        if (!(c.flags & Command::NoRecord)) {
            if (p->recording >= 0 && p->waitingBeats &&
                (c.type == Command::On || c.type == Command::User || (c.flags & Command::Quantize))) {
                p->recOrigin = p->recStart = p->recFrom = b;
                p->recEnd = b + p->waitingBeats;
                p->waitingBeats = 0;
            }
            p->history[p->historyHead % size_t(kHistory)] = {b, c, !p->overdub && p->recording < 0};
            ++p->historyHead;
            if (p->overdub && p->playing >= 0) {
                auto &clip = p->clips[p->playing];
                if (clip.length > 0 && int(clip.events.size()) < kClipEvents) {
                    // If overdub was turned on before a clip played, a different
                    // clip is now playing, or a full loop elapsed since the last
                    // overdubbed phrase, open a fresh undo step so Ctrl+Z takes
                    // back only this addition.
                    const bool newPhrase =
                        p->overdubWrote &&
                        (c.type == Command::On || (c.flags & Command::Quantize) || c.type == Command::Param) &&
                        b - p->overdubLastBeat >= clip.length - 1e-6;
                    if (!p->overdubSaved || p->overdubSlot != p->playing || newPhrase) {
                        keepForUndo(*p, p->playing);
                        ++p->takes;
                        p->overdubSaved = true;
                        p->overdubWrote = false;
                        p->overdubSlot = p->playing;
                        Studio::DebugEvent e;
                        e.kind = 3;
                        e.part = m.part;
                        e.src = p->playing;
                        e.beat = b;
                        e.events = int(clip.events.size());
                        s.debug.push(e);
                    }
                    // Quantise on: most of the way to the nearest
                    // sixteenth. Off: as played, where it was heard.
                    double pos = floorMod(b - clip.anchor, clip.length);
                    if (s.quantise && (c.type == Command::On || (c.flags & Command::Quantize))) {
                        const double target = std::round(pos / 0.25) * 0.25;
                        pos = floorMod(pos + 0.85 * (target - pos), clip.length);
                    }
                    // Kept sorted; the capacity is reserved, so this never allocates.
                    auto at = std::upper_bound(clip.events.begin(), clip.events.end(), pos,
                                               [](double v, const PartState::Event &e) { return v < e.pos; });
                    clip.events.insert(at, {pos, c, b + 0.3});
                    p->overdubWrote = true;
                    p->overdubLastBeat = b;
                }
            }
        }
        if (later) {
            s.pending[s.pendingCount++] = m;
            break;
        }
        if (c.type == Command::Move && m_midiTap.load(std::memory_order_relaxed)) {
            LiveNote expr;
            expr.part = m.part;
            expr.key = c.id;
            expr.midi = -2.0f; // expression-only update (slide / pressure)
            expr.slide = clampf(c.f[1], 0.0f, 1.0f);
            expr.pressure = clampf(c.f[2], 0.0f, 1.0f);
            expr.sample = s.transportState.sample;
            m_midiNotes.push(expr);
        }
        debugOn(s, m.part, -1, c);
        s.activePart = m.part;
        p->engine->command(c, s);
        s.activePart = -1;
        break;
    }
    case StudioMsg::Capture: {
        if (!p)
            return;
        const double b0 = beatOf(m.d0), b1 = beatOf(m.d1);
        bool anyPlaying = false;
        for (auto &q : m_parts)
            anyPlaying |= q->playing >= 0 || q->queued >= 0;
        const double secs = m.d1 - m.d0;
        if (!anyPlaying && !s.metronome && secs > 0.15) {
            // Nothing else is playing: this loop is the clock. When the tempo
            // was already set (e.g. from a dropped sample or by the player),
            // keep it; otherwise derive a whole BPM between 88 and 176.
            const bool keepTempo = m.value != 0;
            const double len = keepTempo ? snapLength(secs * tr.bpm / 60.0) : freeLoopBeats(secs);
            const double bpm = keepTempo ? tr.bpm : std::round(len * 60.0 / secs);
            const double oldBpm = tr.bpm, oldBeat = nowBeat;
            const double bar = nextBar() + kBeatsPerBar;
            tr.bpm = bpm;
            tr.beatsPerSample = bpm / 60.0 / double(s.rate);
            tr.beat = bar + (s.blockTime - m.d1) * bpm / 60.0;
            // Everything remembered was timed on the old clock: move it onto
            // the new one, so later captures line up too.
            for (auto &q : m_parts) {
                ++q->recentRevision;
                for (auto &lg : q->history)
                    lg.beat = tr.beat + (lg.beat - oldBeat) * bpm / oldBpm;
            }
            if (m.audio) {
                makeAudioClip(*p, s, m.slot, bar - len, bar, bar, m.cmd, true, tr.beat > bar);
            } else if (keepTempo) {
                // Keep exact event timing at the studio's BPM (no time-stretching
                // if Space landed slightly early or late).
                const double actual = secs * bpm / 60.0;
                const double b1 = actual > len ? bar - (actual - len) : bar;
                const double b0 = b1 - len;
                makeClip(*p, s, m.slot, b0, b1, m.f, b0, false);
            } else {
                makeClip(*p, s, m.slot, bar - secs * bpm / 60.0, bar, m.f, bar, true);
            }
            debugClip(s, m.part, *p, m.slot, bar - secs * bpm / 60.0, bar);
            break;
        }
        const double anchor = std::round(b1);
        if (m.audio)
            makeAudioClip(*p, s, m.slot, anchor - snapLength(b1 - b0), anchor, anchor, m.cmd, true, tr.beat > anchor);
        else
            makeClip(*p, s, m.slot, b0, b1, m.f, anchor, true);
        debugClip(s, m.part, *p, m.slot, b0, b1);
        break;
    }
    case StudioMsg::Record:
        if (!p || m.slot < 0 || m.slot >= kClipSlots)
            return;
        p->recording = m.slot;
        p->waitingBeats = 0;
        p->recStart = nextBar();
        p->recOrigin = p->recStart;
        p->recLayerInto = -1;
        p->recEnd = -1;
        p->recMaxBars = std::clamp(m.value, 1, 16);
        break;
    case StudioMsg::StopRecord:
        if (!p || p->recording < 0)
            return;
        {
            // A stop just after a bar line means that bar line.
            const double into = floorMod(nowBeat, kBeatsPerBar);
            double end = into < 0.5 ? nowBeat - into : nextBar();
            p->recEnd = std::max(end, p->recStart + 1.0);
        }
        break;
    case StudioMsg::TakeOnHit:
        if (!p || m.slot < 0 || m.slot >= kClipSlots || p->clips[m.slot].length > 0 ||
            p->recording >= 0 || p->overdub || m.value < 1 || snapLength(m.value) != m.value)
            return;
        p->recording = m.slot;
        p->waitingBeats = m.value;
        p->recEnd = -1;
        p->recMaxBars = 16;
        p->recLayerInto = -1;
        p->recAudio = p->recRecount = false;
        break;
    case StudioMsg::TakeBars:
        if (!p || m.slot < 0 || m.slot >= kClipSlots || m.d1 <= m.d0)
            return;
        // The same path as a recording that closes at d1: when the clock
        // reaches it, the history between d0 and d1 becomes the clip, its
        // start on d0's bar, so it carries on from d1 without a seam.
        p->recording = m.slot;
        p->waitingBeats = 0;
        p->recStart = m.d0;
        p->recEnd = m.d1;
        p->recLayerInto = m.value > 0 ? m.value - 1 : -1;
        p->recFrom = p->recLayerInto >= 0 ? m.d2 : -1e18;
        p->recRecount = false;
        p->recAudio = m.audio;
        p->recSound = m.cmd;
        {
            // The clip's anchor: the window's start rounded down to the grid
            // its length lives on (the bar, or the beat for shorter loops).
            const double len = snapLength(m.d1 - m.d0);
            const double g = std::min(len, double(kBeatsPerBar));
            p->recOrigin = std::floor(m.d0 / g + 1e-9) * g;
        }
        p->recMaxBars = 16;
        break;
    case StudioMsg::Retake: {
        // The take just made, again with another window (↑↓ after Space).
        // Still waiting: only its window changes. Landed: it is taken back
        // as Ctrl+Z would, and the new one lands in its place, counted as
        // the same take, so one Ctrl+Z still takes it all back.
        if (!p || m.slot < 0 || m.slot >= kClipSlots || m.d1 <= m.d0)
            return;
        const int into = m.value > 0 ? m.value - 1 : -1;
        const int undoSlot = into >= 0 ? into : m.slot;
        bool landed = false;
        if (p->recording != m.slot && p->undoCount > 0 && p->undo[p->undoCount - 1].slot == undoSlot) {
            StudioMsg u = m;
            u.kind = StudioMsg::UndoTake;
            apply(u);
            landed = true;
        }
        StudioMsg t = m;
        t.kind = StudioMsg::TakeBars;
        apply(t);
        p->recRecount = landed;
        break;
    }
    case StudioMsg::Recapture: {
        // A loop that set the tempo, again with more or fewer rounds of its
        // pattern: taken back as Ctrl+Z would, then captured anew in its
        // place, counted as the same take.
        if (!p || m.slot < 0 || m.slot >= kClipSlots || m.d1 <= m.d0)
            return;
        bool landed = false;
        if (p->undoCount > 0 && p->undo[p->undoCount - 1].slot == m.slot) {
            StudioMsg u = m;
            u.kind = StudioMsg::UndoTake;
            apply(u);
            landed = true;
        }
        const uint32_t before = p->takes;
        StudioMsg c = m;
        c.kind = StudioMsg::Capture;
        apply(c);
        if (landed) {
            if (p->takes > before) {
                --p->takes;
            } else if (p->redoCount > 0) {
                StudioMsg r = m;
                r.kind = StudioMsg::RedoTake;
                apply(r);
            }
        }
        break;
    }
    case StudioMsg::CancelRecord:
        if (p)
            p->recording = -1;
        break;
    case StudioMsg::Overdub:
        if (!p)
            return;
        // Playing into the loop that plays (a roll kept over it, a pass
        // overdubbed) is a change to that loop: Ctrl+Z takes it back.
        if (m.value != 0 && !p->overdub && p->playing >= 0 && p->clips[p->playing].length > 0) {
            keepForUndo(*p, p->playing);
            ++p->takes;
            p->overdubSaved = true;
            p->overdubWrote = false;
            p->overdubSlot = p->playing;
            p->overdubLastBeat = nowBeat;
            Studio::DebugEvent e;
            e.kind = 3;
            e.part = m.part;
            e.src = p->playing;
            e.beat = nowBeat;
            e.events = int(p->clips[p->playing].events.size());
            s.debug.push(e);
        } else if (m.value == 0) {
            p->overdubSaved = false;
            p->overdubWrote = false;
            p->overdubSlot = -1;
        }
        if (m.value) {
            p->recentConsumed = p->historyHead;
            ++p->recentRevision;
        }
        p->overdub = m.value != 0;
        break;
    case StudioMsg::Launch:
        if (!p || m.slot < 0 || m.slot >= kClipSlots || p->clips[m.slot].length <= 0)
            return;
        if (m.value) {
            startClip(*p, s, m.slot, m.value == 2 ? p->clips[m.slot].anchor : nowBeat);
        } else {
            p->queued = m.slot;
            p->queuedAt = nextBar();
            p->stopQueued = false;
        }
        break;
    case StudioMsg::Resume: {
        // A pause ends: what played plays again, from the top of a bar. With
        // nothing playing or being recorded, that bar is now: the clock moves
        // on to the next bar line (what was played is moved with it, so a
        // phrase Space takes still lines up), and the loops start there at
        // once, on the one, rather than waiting up to a bar in silence.
        bool idle = true;
        for (auto &q : m_parts)
            idle &= q->playing < 0 && q->queued < 0 && q->recording < 0;
        const double bar = nextBar();
        if (idle && bar - nowBeat > 1e-9) {
            const double delta = bar - nowBeat;
            tr.beat += delta;
            for (auto &q : m_parts) {
                ++q->recentRevision;
                for (auto &lg : q->history)
                    lg.beat += delta;
            }
        }
        const uint64_t which = uint64_t(m.d0);
        for (size_t i = 0; i < m_parts.size() && i < size_t(kMaxParts); ++i) {
            const int slot = int((which >> (4 * i)) & 0xFu) - 1;
            PartState &q = *m_parts[i];
            if (slot < 0 || slot >= kClipSlots || q.clips[slot].length <= 0)
                continue;
            if (idle) {
                startClip(q, s, slot, tr.beat);
            } else {
                q.queued = slot;
                q.queuedAt = bar;
                q.stopQueued = false;
            }
        }
        break;
    }
    case StudioMsg::Stop:
        if (!p)
            return;
        p->queued = -1;
        if (m.value || p->playing < 0) {
            stopClip(*p, s);
        } else {
            p->stopQueued = true;
            p->stopAt = nextBar();
        }
        break;
    case StudioMsg::Clear:
        if (!p || m.slot < 0 || m.slot >= kClipSlots)
            return;
        // Kept for Ctrl+Z like a take: clearing a slot can be taken back.
        if (p->clips[m.slot].length > 0) {
            keepForUndo(*p, m.slot);
            ++p->takes;
        }
        if (p->playing == m.slot)
            stopClip(*p, s);
        if (p->queued == m.slot)
            p->queued = -1;
        p->clips[m.slot].events.clear();
        p->clips[m.slot].length = 0;
        p->engine->clipChanged(m.slot, true);
        break;
    case StudioMsg::SetChannel:
    case StudioMsg::SetMaster:
        if (!s.dispatching && m.d0 > s.blockTime + double(kBlock) / double(s.rate) &&
            s.pendingCount < Impl::kPending) {
            s.pending[s.pendingCount++] = m;
            break;
        }
        if (m.kind == StudioMsg::SetMaster) {
            if (m.slot >= 0 && m.slot < MasterCount)
                s.masterTarget[m.slot] = clampf(m.f, 0, 1);
            break;
        }
        if (p && m.slot >= 0 && m.slot < ChannelCount)
            p->channelTarget[m.slot] = clampf(m.f, 0, 1);
        break;
    case StudioMsg::SetVoice: {
        if (!p)
            return;
        if (m.value < 0) {
            p->voiceSets = 0;
        } else {
            const float level = clampf(m.f, 0, 1);
            const bool mute = (m.slot & 1) != 0, solo = (m.slot & 2) != 0;
            // As played and neither muted nor soloed: nothing to keep of it.
            const bool plain = level > 0.999f && !mute && !solo;
            int at = 0;
            while (at < p->voiceSets && p->voiceSet[at].key != m.value)
                ++at;
            if (plain) {
                if (at < p->voiceSets)
                    p->voiceSet[at] = p->voiceSet[--p->voiceSets];
            } else if (at < kVoiceRows) {
                p->voiceSet[at] = {m.value, level, mute, solo};
                p->voiceSets = std::max(p->voiceSets, at + 1);
            }
        }
        p->voicesChanged();
        break;
    }
    case StudioMsg::DropLayer: {
        if (!p || m.value < 0)
            return;
        const int layer = m.value;
        for (int slot = 0; slot < kClipSlots; ++slot) {
            auto &clip = p->clips[slot];
            if (clip.length <= 0)
                continue;
            bool has = false, rest = false;
            for (const auto &e : clip.events) {
                has |= e.layer == layer;
                rest |= e.layer != layer;
            }
            if (!has)
                continue;
            keepForUndo(*p, slot);
            ++p->takes;
            // What the layer has sounding now ends with it.
            if (p->playing == slot) {
                for (int i = 0; i < p->heldCount;) {
                    if (replayLayer(p->held[i]) == layer) {
                        Command off;
                        off.type = Command::Off;
                        off.id = p->held[i];
                        p->engine->command(off, s);
                        p->held[i] = p->held[--p->heldCount];
                    } else {
                        ++i;
                    }
                }
            }
            if (!rest) {
                if (p->playing == slot)
                    stopClip(*p, s);
                if (p->queued == slot)
                    p->queued = -1;
                clip.events.clear();
                clip.length = 0;
            } else {
                clip.events.erase(std::remove_if(clip.events.begin(), clip.events.end(),
                                                 [&](const PartState::Event &e) { return e.layer == layer; }),
                                  clip.events.end());
            }
            p->engine->clipChanged(slot, layer == 0 || !rest);
        }
        break;
    }
    case StudioMsg::Tempo:
        tr.bpm = std::clamp(m.d0, 30.0, 300.0);
        tr.beatsPerSample = tr.bpm / 60.0 / double(s.rate);
        break;
    case StudioMsg::Key:
        s.harmonyState.tuning.set(std::clamp(int(m.part), 0, 11), m.slot, m.value, false);
        ++s.harmonyState.chordSeq;
        break;
    case StudioMsg::Metronome:
        s.metronome = (m.value & 1) != 0;
        s.metronomeHeld = (m.value & 2) != 0;
        break;
    case StudioMsg::Quantise:
        s.quantise = m.value != 0;
        break;
    case StudioMsg::LinkSync: {
        const double bpm = std::clamp(m.d0, 30.0, 300.0);
        tr.bpm = bpm;
        tr.beatsPerSample = tr.bpm / 60.0 / double(s.rate);
        // Align bar phase (4 beats) to the Ableton Link timeline.
        const double targetPhase = floorMod(m.d1, double(kBeatsPerBar));
        const double curPhase = floorMod(tr.beat, double(kBeatsPerBar));
        double err = targetPhase - curPhase;
        if (err > 0.5 * kBeatsPerBar)
            err -= kBeatsPerBar;
        if (err < -0.5 * kBeatsPerBar)
            err += kBeatsPerBar;
        const bool anyPlaying = std::any_of(m_parts.begin(), m_parts.end(),
                                            [](const auto &pp) { return pp->playing >= 0; });
        if (m.value != 0 || !anyPlaying || std::fabs(err) > 0.35) {
            if (std::fabs(err) > 0.002)
                tr.beat += err;
        } else if (std::fabs(err) > 0.002) {
            // Smooth micro-nudge while clips are playing so loops stay glitch-free.
            tr.beat += std::clamp(err * 0.25, -0.02, 0.02);
        }
        break;
    }
    case StudioMsg::CopyClip: {
        // slot → value: the copy keeps the clip's place against the bars.
        const int to = m.value;
        if (!p || m.slot < 0 || m.slot >= kClipSlots || to < 0 || to >= kClipSlots || to == m.slot ||
            p->clips[m.slot].length <= 0)
            return;
        keepForUndo(*p, to);
        const bool was = p->playing == to;
        if (was)
            stopClip(*p, s);
        auto &dst = p->clips[to];
        const auto &src = p->clips[m.slot];
        dst.events.assign(src.events.begin(), src.events.end());
        dst.length = src.length;
        dst.anchor = src.anchor;
        p->engine->clipChanged(to, true);
        if (was)
            startClip(*p, s, to, dst.anchor);
        ++p->takes;
        break;
    }
    case StudioMsg::MergeClips:
        if (p)
            mergeInto(*p, s, m.slot, m.value, m.f >= 0.5f, true);
        break;
    case StudioMsg::UndoTake: {
        if (!p || p->undoCount == 0)
            return;
        auto &b = p->undo[--p->undoCount];
        auto &clip = p->clips[b.slot];
        {
            // As it is now, for Ctrl+Shift+Z.
            if (p->redoCount == PartState::kUndo) {
                for (int i = 1; i < PartState::kUndo; ++i)
                    std::swap(p->redo[i - 1], p->redo[i]);
                --p->redoCount;
            }
            auto &r = p->redo[p->redoCount++];
            r.events.assign(clip.events.begin(), clip.events.end());
            r.length = clip.length;
            r.anchor = clip.anchor;
            r.slot = b.slot;
            r.playing = p->playing;
        }
        if (p->playing == b.slot)
            stopClip(*p, s);
        if (p->recording == b.slot)
            p->recording = -1;
        p->overdub = false; // a pass still going would write into what came back
        p->overdubSaved = false;
        p->overdubWrote = false;
        p->overdubSlot = -1;
        clip.events.assign(b.events.begin(), b.events.end());
        clip.length = b.length;
        clip.anchor = b.anchor;
        p->engine->clipChanged(b.slot, clip.length <= 0 || !sameLayer0Params(p->redo[p->redoCount - 1].events, clip.events));
        {
            Studio::DebugEvent e;
            e.kind = 4;
            e.part = m.part;
            e.src = b.slot;
            e.beat = nowBeat;
            e.len = b.length;
            e.events = int(b.events.size());
            e.id = b.playing;
            e.i0 = p->undoCount;
            s.debug.push(e);
        }
        // What was playing before the take plays again, in its own time.
        if (b.playing >= 0 && p->clips[b.playing].length > 0)
            startClip(*p, s, b.playing, p->clips[b.playing].anchor);
        break;
    }
    case StudioMsg::RedoTake: {
        if (!p || p->redoCount == 0)
            return;
        auto &r = p->redo[--p->redoCount];
        keepForUndo(*p, r.slot, false); // Ctrl+Z again takes it back again
        auto &clip = p->clips[r.slot];
        if (p->playing == r.slot || (r.playing != p->playing))
            stopClip(*p, s);
        if (p->recording == r.slot)
            p->recording = -1;
        p->overdub = false;
        p->overdubSaved = false;
        p->overdubWrote = false;
        p->overdubSlot = -1;
        clip.events.assign(r.events.begin(), r.events.end());
        clip.length = r.length;
        clip.anchor = r.anchor;
        p->engine->clipChanged(r.slot, clip.length <= 0 || !sameLayer0Params(p->undo[p->undoCount - 1].events, clip.events));
        if (r.playing >= 0 && p->clips[r.playing].length > 0)
            startClip(*p, s, r.playing, p->clips[r.playing].anchor);
        break;
    }
    case StudioMsg::ClearAll:
        s.pendingCount = 0;
        for (auto &q : m_parts) {
            stopClip(*q, s);
            q->queued = -1;
            q->stopQueued = false;
            q->recording = -1;
            q->overdub = false;
            q->overdubSaved = false;
            q->overdubWrote = false;
            q->overdubSlot = -1;
            q->undoCount = 0;
            q->redoCount = 0;
            q->recentConsumed = q->historyHead;
            ++q->recentRevision;
            for (int c = 0; c < kClipSlots; ++c) {
                q->clips[c].events.clear();
                q->clips[c].length = 0;
                q->engine->clipChanged(c, true);
            }
            q->engine->silence(false);
            // The mix goes home too: no part left muted, soloed or turned
            // down from the song before.
            for (int i = 0; i < ChannelCount; ++i)
                q->channelTarget[i] = q->channelHome[i];
            // And every voice of its loops as played.
            q->voiceSets = 0;
            q->voicesChanged();
        }
        for (int i = 0; i < MasterCount; ++i)
            s.masterTarget[i] = kDefaultMaster[i];
        break;
    case StudioMsg::ReadClips: {
        // Copied into room the reader made, never allocating here: a clip
        // that has grown past it says so, and the reader asks again.
        auto &set = *static_cast<ClipSet *>(m.ptr);
        set.parts = std::min(int(m_parts.size()), kMaxParts);
        set.tooSmall = false;
        for (int pi = 0; pi < set.parts; ++pi) {
            const PartState &q = *m_parts[size_t(pi)];
            set.playing[pi] = q.playing;
            for (int c = 0; c < kClipSlots; ++c) {
                const auto &from = q.clips[c];
                auto &to = set.clips[pi][c];
                to.length = from.length;
                to.anchor = from.anchor;
                to.events.clear();
                if (from.events.size() > to.events.capacity())
                    set.tooSmall = true;
                else
                    to.events.assign(from.events.begin(), from.events.end());
            }
        }
        m_exchanged.store(m.value, std::memory_order_release);
        break;
    }
    case StudioMsg::WriteClips: {
        // A song opened: its clips in place of every part's, swapped (the
        // writer made their room, so later takes don't allocate either).
        // Nothing plays and nothing can be taken back; the session launches
        // what the song had playing.
        auto &set = *static_cast<ClipSet *>(m.ptr);
        s.pendingCount = 0;
        for (int pi = 0; pi < int(m_parts.size()); ++pi) {
            PartState &q = *m_parts[size_t(pi)];
            stopClip(q, s);
            q.queued = -1;
            q.stopQueued = false;
            q.recording = -1;
            q.overdub = false;
            q.overdubSaved = false;
            q.overdubWrote = false;
            q.overdubSlot = -1;
            q.undoCount = 0;
            q.redoCount = 0;
            q.recentConsumed = q.historyHead;
            ++q.recentRevision;
            q.engine->silence(false);
            if (pi >= set.parts || pi >= kMaxParts)
                continue;
            for (int c = 0; c < kClipSlots; ++c) {
                auto &to = q.clips[c];
                auto &from = set.clips[pi][c];
                std::swap(to.events, from.events);
                std::swap(to.length, from.length);
                std::swap(to.anchor, from.anchor);
                q.engine->clipChanged(c, true);
            }
        }
        m_exchanged.store(m.value, std::memory_order_release);
        break;
    }
    case StudioMsg::EditClip: {
        auto &edit = *static_cast<ClipEdit *>(m.ptr);
        auto pending = ClipEdit::Pending;
        if (!edit.state.compare_exchange_strong(pending, ClipEdit::Applying)) {
            // The caller timed out before the audio thread took the edit.
            edit.state.store(ClipEdit::Rejected, std::memory_order_release);
            break;
        }
        if (!p || m.slot < 0 || m.slot >= kClipSlots || p->recording >= 0 || p->overdub) {
            edit.state.store(ClipEdit::Rejected, std::memory_order_release);
            break;
        }
        auto &clip = p->clips[m.slot];
        const bool staleCapture = !edit.captured.empty() &&
            (p->queued >= 0 || p->stopQueued || p->recentRevision != edit.captureRevision ||
             clip.anchor != edit.expected.anchor || (p->playing >= 0 && p->playing != m.slot));
        if (!sameClipContent(edit.expected, clip.length, clip.events) || staleCapture) {
            edit.state.store(ClipEdit::Rejected, std::memory_order_release);
            break;
        }
        auto &replacement = edit.replacement;
        if (!sameClipContent(replacement, clip.length, clip.events)) {
            keepForUndo(*p, m.slot);
            const bool clearBase = replacement.length <= 0 || !sameLayer0Params(clip.events, replacement.events);
            if (p->playing == m.slot) {
                if (replacement.length <= 0)
                    stopClip(*p, s);
                else
                    releaseHeld(*p, s);
            }
            if (replacement.length <= 0 && p->queued == m.slot)
                p->queued = -1;
            clip.events.swap(replacement.events);
            if (clip.length <= 0 && edit.keepPhase)
                clip.anchor = replacement.anchor;
            clip.length = replacement.length;
            p->engine->clipChanged(m.slot, clearBase);
            ++p->takes;
        }
        if (m.value && p->playing < 0 && clip.length > 0)
            startClip(*p, s, m.slot, edit.keepPhase ? clip.anchor : nowBeat);
        if (!edit.captured.empty()) {
            const auto from = p->historyHead - std::min(p->historyHead, size_t(kHistory));
            for (const auto index : edit.captured) {
                if (index >= from && index < p->historyHead)
                    p->history[index % size_t(kHistory)].recent = false;
            }
            ++p->recentRevision;
        }
        edit.state.store(ClipEdit::Applied, std::memory_order_release);
        break;
    }
    case StudioMsg::Silence:
        for (int i = 0; i < s.pendingCount;)
            if (s.pending[i].kind == StudioMsg::ToPart && (m.part < 0 || s.pending[i].part == m.part))
                s.pending[i] = s.pending[--s.pendingCount];
            else
                ++i;
        for (int i = 0; i < int(m_parts.size()); ++i)
            if (m.part < 0 || m.part == i) {
                m_parts[size_t(i)]->heldCount = 0;
                m_parts[size_t(i)]->engine->silence(m.value != 0);
            }
        break;
    }
}

// --- rendering ----------------------------------------------------------------

void Studio::pushInput(const float *mono, int frames) {
    uint64_t head = m_inHead.load(std::memory_order_relaxed);
    for (int i = 0; i < frames; ++i, ++head)
        m_input[head & (kInputRing - 1)] = mono[i];
    m_inHead.store(head, std::memory_order_release);
}

void Studio::setInput(int state, float inputMs, float outputMs) {
    m_inMs.store(inputMs, std::memory_order_relaxed);
    m_outMs.store(outputMs, std::memory_order_relaxed);
    m_inState.store(state, std::memory_order_release);
}

void Studio::pullInput(float *dst, int n) {
    const uint64_t head = m_inHead.load(std::memory_order_acquire);
    uint64_t tail = m_inTail.load(std::memory_order_relaxed);
    int i = 0;
    for (; i < n && tail < head; ++i, ++tail)
        dst[i] = m_input[tail & (kInputRing - 1)];
    // Run dry (the capture late this once): the last sample fades out
    // rather than stepping to silence, which would click in the ears.
    float last = i > 0 ? dst[i - 1] : m_inLast;
    for (; i < n; ++i)
        dst[i] = last *= 0.97f;
    m_inLast = n > 0 ? dst[n - 1] : m_inLast;
    m_inTail.store(tail, std::memory_order_release);
}

void Studio::drain() {
    StudioMsg m;
    d->blockTime = m_time0 + double(m_sample) / double(m_rate);
    d->transportState.sample = m_sample; // a command heard now is heard at the coming block's start
    while (m_queue.pop(m))
        apply(m);
}

bool Studio::exchange(StudioMsg::Kind kind, ClipSet &set) {
    StudioMsg m;
    m.kind = kind;
    m.ptr = &set;
    {
        std::lock_guard lock(m_postLock);
        m.value = ++m_ticket;
        if (!m_queue.push(m))
            return false;
    }
    // On the thread that renders, or with nothing rendering yet, this
    // thread is the one that may touch the clips: the queue is applied
    // here, in order, as the next block would.
    const std::thread::id renderer = m_renderer.load(std::memory_order_acquire);
    if (renderer == std::thread::id() || renderer == std::this_thread::get_id()) {
        drain();
        return m_exchanged.load(std::memory_order_acquire) == m.value;
    }
    // Live: a block comes every few milliseconds. A second is the audio
    // thread gone quiet (a stalled device), and the caller says so.
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (std::chrono::steady_clock::now() < until) {
        if (m_exchanged.load(std::memory_order_acquire) == m.value)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

// Both work on a set of their own on the heap: if the audio thread doesn't
// answer in time, it may still read the message later, so that set is left
// to it (a few bytes lost, once, on a device that has stalled) rather than
// freed under it.
bool Studio::readClips(ClipSet &out) {
    auto work = std::make_unique<ClipSet>();
    // Room for a few hundred events a clip first; a clip with more says so,
    // and the second time there is room for the most a clip can hold.
    for (int attempt = 0; attempt < 2; ++attempt) {
        for (auto &part : work->clips)
            for (auto &clip : part)
                clip.events.reserve(attempt == 0 ? 256 : size_t(kClipEvents));
        if (!exchange(StudioMsg::ReadClips, *work)) {
            (void)work.release();
            return false;
        }
        if (!work->tooSmall) {
            out = std::move(*work);
            return true;
        }
    }
    return false;
}

bool Studio::writeClips(ClipSet &in) {
    auto work = std::make_unique<ClipSet>(std::move(in));
    for (auto &part : work->clips)
        for (auto &clip : part)
            clip.events.reserve(size_t(kClipEvents));
    if (!exchange(StudioMsg::WriteClips, *work)) {
        (void)work.release();
        return false;
    }
    in = std::move(*work);
    return true;
}

bool Studio::editClip(int part, int slot, const ClipSet::Clip &expected, const ClipSet::Clip &replacement,
                      bool launch, bool keepPhase, const RecentDrums *capture) {
    if (part < 0 || part >= kMaxParts || part >= partCount() || slot < 0 || slot >= kClipSlots ||
        expected.events.size() > kClipEvents || replacement.events.size() > kClipEvents ||
        !std::isfinite(replacement.length) || replacement.length < 0)
        return false;
    double last = 0;
    for (const auto &e : replacement.events) {
        if (!std::isfinite(e.pos) || e.pos < last || e.pos >= replacement.length || e.layer < 0)
            return false;
        last = e.pos;
    }

    std::lock_guard lock(m_clipEditLock);
    if (m_clipEdit && m_clipEdit->state.load(std::memory_order_acquire) == ClipEdit::Canceled)
        return false; // the queue still holds this payload

    m_clipEdit = std::make_unique<ClipEdit>();
    auto &edit = *m_clipEdit;
    edit.expected = expected;
    edit.replacement = replacement;
    edit.keepPhase = keepPhase;
    if (capture) {
        edit.captureRevision = capture->revision;
        edit.captured.reserve(capture->count);
        for (size_t i = 0; i < capture->count; ++i)
            edit.captured.push_back(capture->hits[i].index);
    }
    if (edit.replacement.events.empty())
        edit.replacement.length = 0;
    edit.replacement.events.reserve(kClipEvents);
    StudioMsg m;
    m.kind = StudioMsg::EditClip;
    m.part = part;
    m.slot = slot;
    m.value = launch;
    m.ptr = &edit;
    if (!post(m)) {
        m_clipEdit.reset();
        return false;
    }

    const std::thread::id renderer = m_renderer.load(std::memory_order_acquire);
    if (renderer == std::thread::id() || renderer == std::this_thread::get_id())
        drain();
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    for (;;) {
        const auto state = edit.state.load(std::memory_order_acquire);
        if (state == ClipEdit::Rejected || state == ClipEdit::Applied) {
            m_clipEdit.reset();
            return state == ClipEdit::Applied;
        }
        if (state == ClipEdit::Pending && std::chrono::steady_clock::now() >= until) {
            auto pending = ClipEdit::Pending;
            if (edit.state.compare_exchange_strong(pending, ClipEdit::Canceled))
                return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

void Studio::render(float *out, int frames) {
    const auto t0 = std::chrono::steady_clock::now();
    m_renderer.store(std::this_thread::get_id(), std::memory_order_release);
    drain();
    // The microphone: this render takes as many samples as it plays. What
    // waits beyond that is latency, so it is kept as small as the capture's
    // timing allows: an underrun (the capture came after us this time)
    // holds a little back from then on, and what stays waiting for a whole
    // second beyond that is skipped, once.
    d->inputLive = m_inState.load(std::memory_order_acquire) != StudioView::NoInput;
    m_quantum = frames;
    if (d->inputLive) {
        const uint64_t head = m_inHead.load(std::memory_order_acquire);
        uint64_t tail = m_inTail.load(std::memory_order_relaxed);
        if (head - tail > kInputRing - uint64_t(frames))
            tail = head - uint64_t(frames); // far behind (the stream stalled): start again from now
        const int waiting = int(head - tail);
        if (waiting < frames && m_inState.load(std::memory_order_relaxed) == StudioView::InputLive && head > 0) {
            m_inSlack = std::min(m_inSlack + 64, 2048);
            m_inCalm = 0;
        } else if ((m_inCalm += uint64_t(frames)) > uint64_t(m_rate) * 10 && m_inSlack > 0) {
            // Ten seconds without one: the capture keeps its time again,
            // and the slack it asked for goes back, a little at a time.
            m_inSlack = std::max(0, m_inSlack - 32);
            m_inCalm = 0;
        }
        const int spare = std::max(0, waiting - frames);
        m_inLow = std::min(m_inLow, spare);
        if (m_sample - m_inLowSince >= uint64_t(m_rate)) {
            if (m_inLow > m_inSlack + 32)
                tail += uint64_t(m_inLow - m_inSlack);
            m_inLow = 1 << 30;
            m_inLowSince = m_sample;
        }
        m_inTail.store(tail, std::memory_order_release);
        m_inReserve.store(std::max(0, int(head - tail) - frames), std::memory_order_relaxed);
    }
    float l[kBlock], r[kBlock];
    int done = 0;
    while (done < frames) {
        const int n = std::min(kBlock, frames - done);
        renderBlock(l, r, n);
        for (int i = 0; i < n; ++i) {
            out[2 * (done + i)] = l[i];
            out[2 * (done + i) + 1] = r[i];
        }
        done += n;
    }
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    const double load = took / (double(frames) / m_rate);
    m_lastLoad = load;
    d->cpu += (float(load) - d->cpu) * 0.05f;
    d->cpuPeak = std::max(float(load), d->cpuPeak * 0.995f);
    if (m_sample - d->lastPublish >= uint64_t(m_rate / 120)) {
        d->lastPublish = m_sample;
        publish();
    }
}

void Studio::renderBlock(float *outL, float *outR, int n) {
    Impl &s = *d;
    Transport &tr = s.transportState;
    tr.sample = m_sample;
    s.blockTime = m_time0 + double(m_sample) / double(m_rate);
    if (s.inputLive)
        pullInput(s.inBlock, n);
    const double b0 = tr.beat, b1 = tr.beat + double(n) * tr.beatsPerSample;
    const double spb = tr.secondsPerBeat();

    // Messages that were waiting for this block.
    if (s.pendingCount > 0) {
        const double end = s.blockTime + double(n) / double(m_rate);
        s.dispatching = true;
        for (int i = 0; i < s.pendingCount;) {
            const StudioMsg &m = s.pending[i];
            const double when = m.kind == StudioMsg::ToPart ? m.cmd.t : m.d0;
            if (when < end) {
                const StudioMsg due = m;
                s.pending[i] = s.pending[--s.pendingCount];
                if (due.kind == StudioMsg::ToPart) {
                    if (due.part >= 0 && due.part < int(m_parts.size())) {
                        debugOn(s, due.part, -1, due.cmd);
                        s.activePart = due.part;
                        m_parts[size_t(due.part)]->engine->command(due.cmd, s);
                        s.activePart = -1;
                    }
                } else {
                    apply(due);
                }
            } else {
                ++i;
            }
        }
        s.dispatching = false;
    }

    // Clips: what starts, stops and records on a boundary in this block, then
    // the events that fall in it.
    for (auto &pp : m_parts) {
        PartState &p = *pp;
        const int pi = int(&pp - m_parts.data());
        if (p.stopQueued && p.stopAt < b1)
            stopClip(p, s);
        if (p.queued >= 0 && p.queuedAt < b1)
            startClip(p, s, p.queued, p.queuedAt);
        if (p.recording >= 0 && !p.waitingBeats) {
            const double maxEnd = p.recStart + kBeatsPerBar * p.recMaxBars;
            const double end = p.recEnd >= 0 ? std::min(p.recEnd, maxEnd) : maxEnd;
            if (end < b1) {
                const int slot = p.recording;
                p.recording = -1;
                const uint32_t takesBefore = p.takes;
                const int layerInto = p.recLayerInto;
                const bool layering = layerInto >= 0 && layerInto != slot && p.clips[layerInto].length > 0;
                if (p.recAudio)
                    makeAudioClip(p, s, slot, p.recStart, end, p.recOrigin, p.recSound, !layering, b0 > end + 1e-6);
                else // tightened by quantise, or (off) as played, laid back or pushed
                    makeClip(p, s, slot, p.recStart, end, s.quantise ? 0.6f : 0.0f, p.recOrigin, false, p.recFrom,
                             !layering);
                p.recAudio = false;
                p.recFrom = -1e18;
                if (p.recRecount) {
                    if (p.takes > takesBefore) {
                        --p.takes; // the take it replaces was counted already
                    } else if (p.redoCount > 0) {
                        // Resized window caught nothing: restore the take Retake
                        // just popped so it isn't lost and undo stays in sync.
                        StudioMsg r;
                        r.kind = StudioMsg::RedoTake;
                        r.part = int8_t(pi);
                        apply(r);
                        p.recLayerInto = -1;
                    }
                }
                p.recRecount = false;
                if (p.takes > takesBefore) {
                    p.overdubSaved = false;
                    p.overdubWrote = false;
                    p.overdubSlot = -1;
                }
                debugClip(s, pi, p, slot, p.recStart, end);
                // Layered onto the loop that was playing: the take goes into
                // that clip, which plays on with both, and its own slot is
                // freed. One Ctrl+Z takes the layer back off.
                const int into = p.recLayerInto;
                p.recLayerInto = -1;
                if (into >= 0 && into != slot && p.clips[slot].length > 0 && p.clips[into].length > 0) {
                    --p.undoCount; // the take's own slot was empty: nothing to keep
                    p.catchUp = false;
                    mergeInto(p, s, into, slot, false, false);
                    p.undo[p.undoCount - 1].playing = into;
                    if (p.playing == slot)
                        stopClip(p, s);
                    p.clips[slot].events.clear();
                    p.clips[slot].length = 0;
                    // The loop plays on through the merge, not from its top.
                    if (p.playing != into)
                        startClip(p, s, into, p.clips[into].anchor);
                    debugClip(s, pi, p, into, p.recStart, end);
                }
            }
        }
        if (p.playing < 0)
            continue;
        auto &clip = p.clips[p.playing];
        if (clip.length <= 0)
            continue;
        const double pos0 = floorMod(b0 - clip.anchor, clip.length);
        const double span = b1 - b0;
        auto fire = [&](const PartState::Event &e, double pos) {
            if (b0 + (pos - pos0) <= e.after)
                return;
            Command c = e.c;
            c.id = replayId(c.id, p.playing, e.layer);
            c.t = s.blockTime + (pos - pos0) * spb;
            // Recorded audio joined part way in (a catch-up): its time is
            // when it should have begun, so it plays from that far in.
            if (c.flags & Command::Sampled)
                c.t -= floorMod(pos - e.pos, clip.length) * spb;
            debugOn(s, pi, p.playing, c);
            // Its voice, as the Song page set it: lit there as it sounds,
            // turned down or left out here. (A command that sounds several
            // voices at once is the engine's own to split: voiceLevels.)
            // (Of several, a layer's own level is applied here, as one
            // voice's is: muting a loop's layer mutes all it sounds.)
            {
                int keys[kVoiceKeys];
                const int voices = std::min(kVoiceKeys, p.engine->voicesOf(c, e.layer, keys));
                if (p.voiceSets > 0)
                    for (int k = 0; k < voices; ++k)
                        if (voices == 1 || p.isLayer(keys[k])) {
                            const float level = p.voiceLevelOf(keys[k]);
                            if (level < 0.999f && !p.engine->voiceApply(c, level))
                                return;
                            break;
                        }
                for (int k = 0; k < voices; ++k)
                    for (int r = 0; r < p.voiceRows; ++r)
                        if (p.voiceRow[r].key == keys[k])
                            p.voiceRow[r].heard = 1.0f;
            }
            if (c.type == Command::On) {
                bool already = false;
                for (int i = 0; i < p.heldCount; ++i)
                    already |= p.held[i] == c.id;
                if (already) {
                    Command off;
                    off.type = Command::Off;
                    off.id = c.id;
                    p.engine->command(off, s);
                } else if (p.heldCount < kReplayHeld) {
                    p.held[p.heldCount++] = c.id;
                }
            } else if (c.type == Command::Off) {
                for (int i = 0; i < p.heldCount; ++i)
                    if (p.held[i] == c.id) {
                        p.held[i] = p.held[--p.heldCount];
                        break;
                    }
            }
            s.activePart = pi;
            p.engine->command(c, s);
            s.activePart = -1;
        };
        auto fireRange = [&](double from, double to, double base) {
            auto it = std::lower_bound(clip.events.begin(), clip.events.end(), from,
                                       [](const PartState::Event &e, double v) { return e.pos < v; });
            for (; it != clip.events.end() && it->pos < to; ++it)
                fire(*it, it->pos + base);
        };
        if (p.catchUp) {
            p.catchUp = false;
            // How far the clip has run since its join, and each event's
            // place in that run, counted round from the join.
            const double run = floorMod(pos0 - p.catchFrom, clip.length);
            auto since = [&](const PartState::Event &e) { return floorMod(e.pos - p.catchFrom, clip.length); };
            // Just passed (a quarter of a beat at most): everything it
            // passed plays at once, a hit on the ONE included, rather than
            // a whole loop later.
            if (!p.catchUpHeld || run < 0.25) {
                if (run > 0 && run < 0.25)
                    for (auto &e : clip.events)
                        if (since(e) < run)
                            fire(e, pos0);
            } else if (run > 0) {
                // Settings first: the latest of each Param and of each
                // non-onset command a part uses for its state, so the bar
                // plays the way the take sounded.
                auto isSetting = [](const Command &c) {
                    return c.type == Command::Param ||
                           (c.type >= Command::User && (!(c.flags & Command::Quantize) || (c.flags & Command::Continue)));
                };
                for (auto &e : clip.events) {
                    if (!isSetting(e.c) || since(e) >= run)
                        continue;
                    bool later = false;
                    for (auto &f : clip.events)
                        later |= &f != &e && f.layer == e.layer && isSetting(f.c) && f.c.type == e.c.type &&
                                 (e.c.type != Command::Param || f.c.i[0] == e.c.i[0]) && since(f) < run &&
                                 since(f) > since(e);
                    if (!later)
                        fire(e, pos0);
                }
                // Then the sounds still held at this point.
                for (auto &e : clip.events) {
                    if (e.c.type != Command::On || since(e) >= run)
                        continue;
                    bool ended = false;
                    for (auto &f : clip.events)
                        ended |= f.c.type == Command::Off && f.c.id == e.c.id && since(f) >= since(e) && since(f) < run;
                    if (!ended)
                        fire(e, pos0);
                }
            }
        }
        fireRange(pos0, std::min(pos0 + span, clip.length), 0);
        if (pos0 + span > clip.length)
            fireRange(0, pos0 + span - clip.length, clip.length);
    }

    // The pump: per-sample, a couple of milliseconds down, about a beat back.
    {
        const float release = std::exp(-1.0f / (float(0.09 + 0.25 * spb) * s.rate));
        const float attack = 1.0f - std::exp(-1.0f / (0.002f * s.rate));
        for (int i = 0; i < n; ++i) {
            for (int k = 0; k < s.pumpCount; ++k)
                if (s.pumps[k].offset == i)
                    s.duckTarget = std::max(s.duckTarget, s.pumps[k].strength);
            s.duckTarget *= release;
            s.duckLevel += s.duckTarget > s.duckLevel ? (s.duckTarget - s.duckLevel) * attack
                                                      : (s.duckTarget - s.duckLevel);
            s.duckEnv[i] = s.duckLevel;
        }
        s.pumpCount = 0;
    }

    // Every part's dry signal.
    for (auto &pp : m_parts) {
        const int pi = int(&pp - m_parts.data());
        std::fill(pp->bufL, pp->bufL + n, 0.0f);
        std::fill(pp->bufR, pp->bufR + n, 0.0f);
        if (pp->direct) {
            std::fill(pp->monL, pp->monL + n, 0.0f);
            std::fill(pp->monR, pp->monR + n, 0.0f);
            s.monitorL = pp->monL;
            s.monitorR = pp->monR;
        }
        s.activePart = pi;
        pp->engine->render(pp->bufL, pp->bufR, n, s);
        s.activePart = -1;
        s.monitorL = s.monitorR = nullptr;
    }

    // Smoothed settings.
    const float smooth = 1.0f - std::exp(-float(n) / (0.03f * s.rate));
    for (int i = 0; i < MasterCount; ++i)
        s.master[i] += (s.masterTarget[i] - s.master[i]) * smooth;
    bool anySolo = false;
    for (auto &pp : m_parts) {
        for (int i = 0; i < ChannelCount; ++i)
            pp->channel[i] += (pp->channelTarget[i] - pp->channel[i]) * smooth;
        anySolo |= pp->channelTarget[Solo] > 0.5f;
    }

    // Mixer: each channel through its filter, level, pan and pump, into the
    // mix and the room's sends.
    float mixL[kBlock] = {}, mixR[kBlock] = {}, sendRL[kBlock] = {}, sendRR[kBlock] = {}, sendEL[kBlock] = {},
          sendER[kBlock] = {};
    float directL[kBlock] = {}, directR[kBlock] = {};
    bool anyDirect = false;
    auto setFilter = [&](Svf &fl, Svf &fr, float v, float &cached) { setChannelFilter(fl, fr, v, cached, s.rate); };
    Stems *st = s.stems.get();
    for (auto &pp : m_parts) {
        PartState &p = *pp;
        const int pi = int(&pp - m_parts.data());
        const float *ch = p.channel;
        const bool audible = p.channelTarget[Mute] < 0.5f && (!anySolo || p.channelTarget[Solo] > 0.5f);
        const float muteTarget = audible ? 1.0f : 0.0f;
        const float g = (ch[Gain] / 0.8f) * (ch[Gain] / 0.8f);
        const float panL = std::min(1.0f, 2.0f * (1.0f - ch[Pan])), panR = std::min(1.0f, 2.0f * ch[Pan]);
        const float filt = ch[Filter];
        const bool lp = filt < 0.49f, hp = filt > 0.51f;
        if (lp || hp) {
            setFilter(p.filtL, p.filtR, filt, p.filtSet);
            if (p.direct)
                setFilter(p.monFiltL, p.monFiltR, filt, p.monFiltSet);
        }
        const float rs = ch[ReverbSend] * ch[ReverbSend], es = ch[EchoSend] * ch[EchoSend];
        float pk = 0, sq = 0;
        for (int i = 0; i < n; ++i) {
            p.muteGain += (muteTarget - p.muteGain) * 0.01f;
            float L = p.bufL[i], R = p.bufR[i];
            if (lp) {
                L = p.filtL.step(L).low;
                R = p.filtR.step(R).low;
            } else if (hp) {
                L = p.filtL.step(L).high;
                R = p.filtR.step(R).high;
            }
            const float gain = g * p.muteGain * (1.0f - ch[PumpDepth] * s.duckEnv[i]);
            L *= gain * panL;
            R *= gain * panR;
            mixL[i] += L;
            mixR[i] += R;
            if (st) {
                st->postL[pi][i] = L;
                st->postR[pi][i] = R;
                st->gain[pi][i] = gain;
            }
            if (p.direct) {
                // The monitor bus: the same channel, its own filter, into
                // the path round the limiter.
                float ML = p.monL[i], MR = p.monR[i];
                if (lp) {
                    ML = p.monFiltL.step(ML).low;
                    MR = p.monFiltR.step(MR).low;
                } else if (hp) {
                    ML = p.monFiltL.step(ML).high;
                    MR = p.monFiltR.step(MR).high;
                }
                ML *= gain * panL;
                MR *= gain * panR;
                directL[i] += ML;
                directR[i] += MR;
                L += ML;
                R += MR;
            }
            sendRL[i] += L * rs;
            sendRR[i] += R * rs;
            sendEL[i] += L * es;
            sendER[i] += R * es;
            pk = std::max(pk, std::max(std::fabs(L), std::fabs(R)));
            sq += L * L + R * R;
        }
        p.peak = std::max(pk, p.peak * 0.97f);
        p.rms += (std::sqrt(sq / float(2 * n)) - p.rms) * 0.1f;
        anyDirect |= p.direct;
        if (st) {
            st->panL[pi] = panL;
            st->panR[pi] = panR;
            st->filt[pi] = filt;
            st->rs[pi] = rs;
            st->es[pi] = es;
        }
    }

    // The room: echo into reverb, both pumping with the kick a little.
    const float *M = s.master;
    s.reverb.set(M[RoomSize], M[RoomShimmer]);
    s.echo.set(M[EchoFeedback], float(spb * kEchoBeats[std::clamp(int(M[EchoTime] * 5.99f), 0, 5)]));
    const float wet = 0.6f + 0.8f * M[RoomSize];
    const float mf = M[MasterFilter];
    const bool mlp = mf < 0.49f, mhp = mf > 0.51f;
    if (mlp || mhp) {
        setFilter(s.masterL, s.masterR, mf, s.masterFiltSet);
        if (anyDirect)
            setFilter(s.directL, s.directR, mf, s.directFiltSet);
    }
    const float drive = M[MasterDrive];
    const float pre = 1.0f + drive * drive * 12.0f;
    const float satComp = 0.5f / std::max(0.5f, fastTanh(0.5f * pre));
    const float mgain = (M[MasterGain] / 0.8f) * (M[MasterGain] / 0.8f);

    float peak = 0;
    double sumSq = 0;
    const double spbSamples = tr.samplesPerBeat();
    for (int i = 0; i < n; ++i) {
        float eL, eR, rL, rR;
        if (st) {
            // An export: the room's soft clips are kept, for each stem's
            // room to take the same gains (renderStems).
            s.echo.process(sendEL[i], sendER[i], eL, eR, LinkMode::Lead, st->echoGain[i]);
            s.reverb.process(sendRL[i] + 0.5f * eL, sendRR[i] + 0.5f * eR, rL, rR, LinkMode::Lead, &st->shimGain[i]);
        } else {
            s.echo.process(sendEL[i], sendER[i], eL, eR);
            s.reverb.process(sendRL[i] + 0.5f * eL, sendRR[i] + 0.5f * eR, rL, rR);
        }
        const float roomDuck = 1.0f - 0.35f * s.duckEnv[i];
        float L = mixL[i] + (eL + rL * wet) * roomDuck, R = mixR[i] + (eR + rR * wet) * roomDuck;

        if (mlp) {
            L = s.masterL.step(L).low;
            R = s.masterR.step(R).low;
        } else if (mhp) {
            L = s.masterL.step(L).high;
            R = s.masterR.step(R).high;
        }
        if (drive > 0.01f) {
            const float dryL = L, dryR = R;
            L = lerpf(L, s.satL.process(L, pre, 0.0f) * satComp, std::min(1.0f, drive * 3.0f));
            R = lerpf(R, s.satR.process(R, pre, 0.0f) * satComp, std::min(1.0f, drive * 3.0f));
            if (st) {
                st->driveL[i] = L - dryL;
                st->driveR[i] = R - dryR;
            }
        } else if (st) {
            st->driveL[i] = st->driveR[i] = 0;
        }
        // Low end: mono under 120 Hz, held in check under 150 Hz.
        {
            const float mid = 0.5f * (L + R);
            float side = 0.5f * (L - R);
            side -= s.sideLp.step(side).low;
            const float low = s.lowBand.step(mid).low;
            const float a = std::fabs(low);
            s.lowEnv += (a - s.lowEnv) * (a > s.lowEnv ? 0.004f : 0.0001f);
            constexpr float threshold = 0.22f;
            const float g = s.lowEnv > threshold ? std::pow(threshold / s.lowEnv, 0.5f) : 1.0f;
            const float m2 = mid - (1.0f - g) * low;
            L = m2 + side;
            R = m2 - side;
            if (st)
                st->lowK[i] = 1.0f - g;
        }
        // Glue: a gentle 2:1 bus compressor with a slow release, then make-up.
        {
            const float lvl = std::max(std::fabs(L), std::fabs(R));
            s.glueEnv += (lvl - s.glueEnv) * (lvl > s.glueEnv ? 0.003f : 0.00008f);
            constexpr float thr = 0.3f;
            const float g = s.glueEnv > thr ? std::pow(thr / s.glueEnv, 0.5f) : 1.0f;
            L *= g * 1.8f * mgain;
            R *= g * 1.8f * mgain;
            if (st)
                st->glue[i] = g * 1.8f * mgain;
        }
        // The metronome: a short blip on every beat, higher on the one.
        if (s.metronome) {
            const double beat = b0 + double(i) * tr.beatsPerSample;
            const long whole = long(std::floor(beat));
            // Held by a pause, it keeps count without sounding, so play
            // starts it on the one rather than on a beat it missed.
            if (whole != s.lastBeat) {
                s.lastBeat = whole;
                if (!s.metronomeHeld) {
                    s.clickEnv = 1.0f;
                    s.clickHz = whole % kBeatsPerBar == 0 ? 1760.0f : 1320.0f;
                }
            }
            if (s.clickEnv > 1e-4f) {
                s.clickPhase += s.clickHz / s.rate;
                s.clickPhase -= std::floor(s.clickPhase);
                const float c = std::sin(kTwoPi * s.clickPhase) * s.clickEnv * 0.12f;
                s.clickEnv *= std::exp(-1.0f / (0.012f * s.rate));
                L += c;
                R += c;
            }
        }
        (void)spbSamples;
        L = s.dcL.step(L);
        R = s.dcR.step(R);
        s.limiter.process(L, R);
        if (st) {
            st->lim[i] = s.limiter.gain();
            st->roomDuck[i] = roomDuck;
        }
        // A monitored voice joins here, after the limiter's look-ahead, so
        // it reaches the ears as soon as it arrived: through the master
        // filter and level (a build's sweep takes the voice too), and a
        // soft ceiling in place of the limiter.
        if (anyDirect) {
            float dl = directL[i], dr = directR[i];
            if (mlp) {
                dl = s.directL.step(dl).low;
                dr = s.directR.step(dr).low;
            } else if (mhp) {
                dl = s.directL.step(dl).high;
                dr = s.directR.step(dr).high;
            }
            // Its own limiter first, with no look-ahead: instant down, a
            // tenth of a second back, holding the voice under −3 dBFS.
            dl *= mgain * 1.8f;
            dr *= mgain * 1.8f;
            const float lvl = std::max(std::fabs(dl), std::fabs(dr));
            s.directEnv = lvl > s.directEnv ? lvl : s.directEnv + (lvl - s.directEnv) * 0.0002f;
            if (s.directEnv > 0.7f) {
                const float lg = 0.7f / s.directEnv;
                dl *= lg;
                dr *= lg;
            }
            auto ceiling = [](float x) {
                const float a = std::fabs(x);
                // (fastTanh overshoots 1 a little near its bound: held under it.)
                return a <= 0.85f ? x
                                  : std::copysign(std::min(0.999f, 0.85f + 0.149f * fastTanh((a - 0.85f) / 0.149f)), x);
            };
            L = ceiling(L + dl);
            R = ceiling(R + dr);
        }
        outL[i] = L;
        outR[i] = R;
        peak = std::max(peak, std::max(std::fabs(L), std::fabs(R)));
        sumSq += double(L) * L + double(R) * R;
    }
    if (st) {
        std::copy(M, M + MasterCount, st->master);
        st->wet = wet;
        st->mgain = mgain;
        st->echoSeconds = float(spb * kEchoBeats[std::clamp(int(M[EchoTime] * 5.99f), 0, 5)]);
        renderStems(outL, outR, n);
    }

    uint32_t w = m_scopeWrite.load(std::memory_order_relaxed);
    for (int i = 0; i < n; ++i)
        m_scope[(w + uint32_t(i)) & (kScopeSize - 1)] = 0.5f * (outL[i] + outR[i]);
    m_scopeWrite.store(w + uint32_t(n), std::memory_order_release);
    if (m_recording.load(std::memory_order_relaxed)) {
        size_t head = m_recordHead.load(std::memory_order_relaxed);
        const size_t tail = m_recordTail.load(std::memory_order_acquire);
        for (int i = 0; i < n && head - tail < kRecordFrames; ++i, ++head) {
            m_record[(head % kRecordFrames) * 2] = outL[i];
            m_record[(head % kRecordFrames) * 2 + 1] = outR[i];
        }
        m_recordHead.store(head, std::memory_order_release);
    }
    s.peak = std::max(peak, s.peak * 0.97f);
    s.rms += (float(std::sqrt(sumSq / (2.0 * n))) - s.rms) * 0.1f;

    m_sample += uint64_t(n);
    tr.beat = b1;
}

size_t Studio::drainRecording(float *out, size_t maxFrames) {
    const size_t head = m_recordHead.load(std::memory_order_acquire);
    size_t tail = m_recordTail.load(std::memory_order_relaxed);
    size_t n = 0;
    while (tail < head && n < maxFrames) {
        out[2 * n] = m_record[(tail % kRecordFrames) * 2];
        out[2 * n + 1] = m_record[(tail % kRecordFrames) * 2 + 1];
        ++tail;
        ++n;
    }
    m_recordTail.store(tail, std::memory_order_release);
    return n;
}

void Studio::copyScope(float *out, int n) const {
    const uint32_t w = m_scopeWrite.load(std::memory_order_acquire);
    for (int i = 0; i < n; ++i)
        out[i] = m_scope[(w - uint32_t(n) + uint32_t(i)) & (kScopeSize - 1)];
}

void Studio::publish() {
    Impl &s = *d;
    StudioView &v = m_views.back();
    const Transport &tr = s.transportState;
    v.bpm = tr.bpm;
    v.beat = tr.beat;
    v.sample = m_sample;
    v.time = m_time0 + double(m_sample) / double(m_rate);
    v.metronome = s.metronome;
    v.quantise = s.quantise;
    const Harmony &h = s.harmonyState;
    v.root = h.tuning.root();
    v.family = h.tuning.familyIndex();
    v.brightness = h.tuning.brightnessIndex();
    v.just = h.tuning.just();
    v.chordRoot = h.chordRoot;
    v.chordCount = h.chordCount;
    for (int i = 0; i < 4; ++i)
        v.chordTones[i] = h.chordTones[i];
    v.chordSeq = h.chordSeq;
    v.partCount = int(m_parts.size());
    for (int pi = 0; pi < int(m_parts.size()) && pi < kMaxParts; ++pi) {
        PartState &p = *m_parts[size_t(pi)];
        PartView &o = v.parts[pi];
        for (int c = 0; c < kClipSlots; ++c) {
            const auto &clip = p.clips[c];
            ClipView &cv = o.clips[c];
            cv.lengthBeats = float(clip.length);
            cv.events = int(clip.events.size());
            cv.phase = clip.length > 0 ? float(floorMod(tr.beat - clip.anchor, clip.length) / clip.length) : 0;
            if (p.recording == c)
                cv.state = ClipView::Recording;
            else if (clip.length <= 0)
                cv.state = ClipView::Empty;
            else if (p.playing == c)
                cv.state = p.stopQueued || (p.queued >= 0 && p.queued != c) ? ClipView::Stopping : ClipView::Playing;
            else if (p.queued == c)
                cv.state = ClipView::Queued;
            else
                cv.state = ClipView::Stopped;
        }
        o.playing = p.playing;
        o.queued = p.queued;
        o.overdub = p.overdub;
        o.recording = p.recording;
        o.takes = p.takes;
        o.takeBeats = p.recording >= 0 && p.recEnd >= 0 ? float(p.recEnd - p.recStart) : 0.0f;
        o.takeAt = p.recording >= 0 && p.recEnd >= 0 ? p.recEnd : 0.0;
        for (int c = 0; c < ChannelCount; ++c)
            o.channel.value[c] = p.channelTarget[c];
        o.channel.peak = p.peak;
        o.channel.rms = p.rms;
        o.voices = p.engine->voices();
        p.engine->publish(o.data);
        // The voices of its loops, counted again when the loops have changed
        // (a take, an edit, a step taken back, a pass played into one).
        uint64_t sig = uint64_t(p.takes) * 1000003u + uint64_t(p.undoCount) * 31u + uint64_t(p.redoCount);
        for (const auto &clip : p.clips)
            sig = sig * 1099511628211ull + uint64_t(clip.events.size()) * 8191u + uint64_t(clip.length * 16.0);
        sig = sig * 1099511628211ull + uint64_t(uint32_t(p.engine->voicesEpoch()));
        if (sig != p.voiceSig) {
            p.voiceSig = sig;
            p.countVoices();
        }
        o.voiceRows = p.voiceRows;
        o.voiceLevel = p.engine->voicesTakeLevel();
        for (int r = 0; r < p.voiceRows; ++r) {
            o.voiceRow[r] = p.voiceRow[r];
            p.voiceRow[r].heard *= 0.8f;
        }
    }
    for (int i = 0; i < MasterCount; ++i)
        v.master[i] = s.masterTarget[i];
    v.peak = s.peak;
    v.rms = s.rms;
    v.input = m_inState.load(std::memory_order_relaxed);
    v.inputMs = m_inMs.load(std::memory_order_relaxed);
    v.outputMs = m_outMs.load(std::memory_order_relaxed);
    v.output = m_output.load(std::memory_order_relaxed);
    v.bufferMs = float(m_quantum + m_inReserve.load(std::memory_order_relaxed)) * 1000.0f / m_rate;
    v.cpu = s.cpu;
    v.cpuPeak = s.cpuPeak;
    const uint32_t w = m_scopeWrite.load(std::memory_order_relaxed);
    for (int i = 0; i < 256; ++i)
        v.scope[i] = m_scope[(w - 1024u + uint32_t(i) * 4u) & (kScopeSize - 1)];
    const auto subscription = m_recentDrumSubscription.load(std::memory_order_relaxed);
    if (subscription && !m_parts.empty()) {
        const PartState &p = *m_parts[0];
        auto &recent = m_recentDrums->back();
        recent.count = 0;
        recent.head = p.historyHead;
        recent.revision = p.recentRevision;
        recent.subscription = subscription;
        for (int slot = 0; slot < kClipSlots; ++slot)
            recent.anchors[slot] = p.clips[slot].anchor;
        const auto from = std::max(p.recentConsumed, p.historyHead - std::min(p.historyHead, size_t(kHistory)));
        if (!p.overdub && p.recording < 0) {
            for (size_t i = p.historyHead; i > from && recent.count < recent.hits.size(); --i) {
                const auto &logged = p.history[(i - 1) % size_t(kHistory)];
                if (logged.beat <= tr.beat - RecentDrums::beats)
                    continue;
                const auto &c = logged.c;
                if (logged.recent && logged.beat <= tr.beat && c.type == drums::Hit &&
                    c.i[0] >= 0 && c.i[0] < drums::PadCount)
                    recent.hits[recent.count++] = {i - 1, logged.beat, c};
            }
        }
        m_recentDrums->publish();
    }
    m_views.publish();
}

// --- export -------------------------------------------------------------------

namespace {

std::unique_ptr<Studio::Stems::Tap> makeTap(int part, bool voice, const float *dryL, const float *dryR, float rate) {
    auto t = std::make_unique<Studio::Stems::Tap>();
    t->part = part;
    t->voice = voice;
    t->dryL = dryL;
    t->dryR = dryR;
    t->reverb.init(rate);
    t->echo.init(rate);
    t->sideLp.set(120.0f, 0.7f, rate);
    t->lowBand.set(150.0f, 0.7f, rate);
    return t;
}

}

void Studio::exportStems(StemSink *sink, const StemOptions &options) {
    d->stems = std::make_unique<Stems>();
    Stems &st = *d->stems;
    st.sink = sink;
    st.opt = options;
    for (auto &p : m_parts)
        st.channels.push_back(p->channelTarget);
    for (int i = 0; i < int(m_parts.size()); ++i) {
        PartState &p = *m_parts[size_t(i)];
        p.engine = std::make_unique<FanOut>(std::move(p.engine), d.get(), sink, i, &st);
        st.taps.push_back(makeTap(i, false, p.bufL, p.bufR, m_rate));
        st.tapL.push_back(st.taps.back()->outL);
        st.tapR.push_back(st.taps.back()->outR);
    }
}

int Studio::addVoice(int part, std::function<bool(Command &)> keep) {
    if (!d->stems || part < 0 || part >= int(m_parts.size()))
        return -1;
    // Every part's engine is a FanOut since exportStems.
    auto *fan = static_cast<FanOut *>(m_parts[size_t(part)]->engine.get());
    std::unique_ptr<PartEngine> twin = fan->twin();
    if (!twin)
        return -1;
    FanOut::Voice *v = fan->add(std::move(twin), std::move(keep), m_rate);
    Stems &st = *d->stems;
    st.taps.push_back(makeTap(part, true, v->bufL, v->bufR, m_rate));
    st.tapL.push_back(st.taps.back()->outL);
    st.tapR.push_back(st.taps.back()->outR);
    return int(st.taps.size()) - 1;
}

// Each stem as the mixer and the master made the mix (see renderBlock),
// on its own. Everything there is linear but the room's soft clips, the
// master's drive and its dynamics: the soft clips and the dynamics are
// gains, which each stem takes as the whole mix had them; the drive is a
// curve, and what it added to the mix (its harmonics, its squash) is shared
// out among the part stems by how loud each is at that moment. So the part
// stems add up to the mix, builds and drops included.
void Studio::renderStems(const float *mixL, const float *mixR, int n) {
    Stems &st = *d->stems;
    const float *M = st.master;
    const float mf = M[MasterFilter];
    const bool mlp = mf < 0.49f, mhp = mf > 0.51f;
    const bool linked = st.opt.master;
    const float envFall = std::exp(-1.0f / (0.01f * m_rate));
    // 1. Each stem up to where the drive acts (its channel, its room, the
    // master's filter), and how loud it is there.
    for (auto &tp : st.taps) {
        Stems::Tap &t = *tp;
        const int p = t.part;
        float *L = t.preL, *R = t.preR;
        if (st.opt.preFader) {
            std::copy(t.dryL, t.dryL + n, L);
            std::copy(t.dryR, t.dryR + n, R);
        } else {
            if (!t.voice) {
                std::copy(st.postL[p], st.postL[p] + n, L);
                std::copy(st.postR[p], st.postR[p] + n, R);
            } else {
                // The part's channel, on this voice alone.
                const float filt = st.filt[p];
                const bool lp = filt < 0.49f, hp = filt > 0.51f;
                if (lp || hp)
                    setChannelFilter(t.filtL, t.filtR, filt, t.filtSet, m_rate);
                for (int i = 0; i < n; ++i) {
                    float l = t.dryL[i], r = t.dryR[i];
                    if (lp) {
                        l = t.filtL.step(l).low;
                        r = t.filtR.step(r).low;
                    } else if (hp) {
                        l = t.filtL.step(l).high;
                        r = t.filtR.step(r).high;
                    }
                    L[i] = l * st.gain[p][i] * st.panL[p];
                    R[i] = r * st.gain[p][i] * st.panR[p];
                }
            }
            t.reverb.set(M[RoomSize], M[RoomShimmer]);
            t.echo.set(M[EchoFeedback], st.echoSeconds);
            if (mlp || mhp)
                setChannelFilter(t.masterL, t.masterR, mf, t.masterFiltSet, m_rate);
            for (int i = 0; i < n; ++i) {
                float eL, eR, rL, rR;
                // The room's soft clips (the echo's feedback held from
                // running away, the shimmer's) at the gains the mix's room
                // had: the stems' rooms add up to the mix's even when a
                // build pushes the echo to ring at full feedback.
                t.echo.process(L[i] * st.es[p], R[i] * st.es[p], eL, eR, LinkMode::Follow, st.echoGain[i]);
                t.reverb.process(L[i] * st.rs[p] + 0.5f * eL, R[i] * st.rs[p] + 0.5f * eR, rL, rR, LinkMode::Follow,
                                 &st.shimGain[i]);
                float l = L[i] + (eL + rL * st.wet) * st.roomDuck[i], r = R[i] + (eR + rR * st.wet) * st.roomDuck[i];
                if (mlp) {
                    l = t.masterL.step(l).low;
                    r = t.masterR.step(r).low;
                } else if (mhp) {
                    l = t.masterL.step(l).high;
                    r = t.masterR.step(r).high;
                }
                L[i] = l;
                R[i] = r;
                const float a = std::max(std::fabs(l), std::fabs(r));
                t.env = a > t.env ? a : t.env * envFall + a * (1.0f - envFall);
                t.envAt[i] = t.env;
            }
        }
    }
    // 2. How loud the parts are together, for their shares of the drive.
    float total[kBlock] = {};
    for (auto &tp : st.taps)
        if (!tp->voice)
            for (int i = 0; i < n; ++i)
                total[i] += tp->envAt[i];
    // 3. The drive's share, the master's gains, and its look-ahead.
    for (auto &tp : st.taps) {
        Stems::Tap &t = *tp;
        float *L = t.preL, *R = t.preR;
        if (!st.opt.preFader) {
            for (int i = 0; i < n; ++i) {
                float l = L[i], r = R[i];
                if (linked && total[i] > 1e-12f) {
                    const float share = t.envAt[i] / total[i];
                    l += st.driveL[i] * share;
                    r += st.driveR[i] * share;
                }
                const float mid = 0.5f * (l + r);
                float side = 0.5f * (l - r);
                side -= t.sideLp.step(side).low;
                const float low = t.lowBand.step(mid).low;
                const float m2 = linked ? mid - st.lowK[i] * low : mid;
                const float g = linked ? st.glue[i] : st.mgain;
                L[i] = t.dcL.step((m2 + side) * g);
                R[i] = t.dcR.step((m2 - side) * g);
            }
        }
        // As late as the limiter makes the mix, and (linked) its gain.
        for (int i = 0; i < n; ++i) {
            t.delayL[t.delayPos] = L[i];
            t.delayR[t.delayPos] = R[i];
            t.delayPos = (t.delayPos + 1) % Limiter::W;
            const float g = linked && !st.opt.preFader ? st.lim[i] : 1.0f;
            t.outL[i] = t.delayL[t.delayPos] * g;
            t.outR[i] = t.delayR[t.delayPos] * g;
        }
    }
    st.sink->stems(mixL, mixR, st.tapL.data(), st.tapR.data(), int(st.taps.size()), n);
}

}
