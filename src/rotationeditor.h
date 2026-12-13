#pragma once

#include <QVariantMap>
#include <random>
#include "rotationfile.h"
#include "session.h"

namespace tf {

// UI thread only. Keep unsnapped hits while the studio has the corresponding
// playable clip. A new take or an external edit invalidates that pairing.
class RotationEditor {
public:
    int slot = -1, pad = drums::Kick, kit = drums::House;
    uint32_t takes = 0, starts = 0;
    float heard[drums::PadCount] = {};
    ClipSet::Clip expected;
    bool preview = false;
    int armedSlot = -1;
    int takeLength = 4;
    double nextRefresh = 0;
    size_t recentHead = 0, recentCount = 0;
    uint64_t recentRevision = 0;
    double recentAnchor = 0;
    uint64_t nextCaptureRevision = 0;
    RotationClip pattern;
    std::vector<RotationClip> undo, redo;

    bool open(Studio &studio, const PartView &part, Session *session = nullptr) {
        ClipSet set;
        if (!studio.readClips(set))
            return false;
        int next = set.playing[0];
        if (next < 0) {
            next = slot >= 0 ? slot : 0;
            if (set.clips[0][next].events.empty())
                for (int i = 0; i < kClipSlots; ++i)
                    if (!set.clips[0][i].events.empty()) {
                        next = i;
                        break;
                    }
        }
        auto &clip = set.clips[0][next];
        if (next != slot || !Studio::sameClip(clip, expected)) {
            RotationClip loaded;
            const auto data = session ? session->drumRotations(next, clip) : QJsonObject{};
            const bool restored = restoreRotations(data, clip, loaded);
            preview = !restored && !loaded.load(clip);
            if (preview) {
                // Unknown commands or layers must stay intact. Show their
                // onsets without allowing a partial rewrite of the clip.
                for (auto &lane : loaded.lanes)
                    lane.resize(clip.length);
                for (const auto &event : clip.events) {
                    const int i = event.c.i[0];
                    if ((event.c.type == drums::Hit || event.c.type == Command::On) &&
                        i >= 0 && i < drums::PadCount && clip.length > 0)
                        loaded.lanes[i].hits.push_back({event.pos / clip.length, event.c});
                }
            } else if (!restored && next == slot && clip.length == expected.length && clip.events.size() > expected.events.size()) {
                // Overdub writes into the common period. Retain the original
                // grids and shorter periods of drums that did not change.
                auto eventsFor = [](const ClipSet::Clip &src, int pad) {
                    ClipSet::Clip result;
                    for (const auto &e : src.events)
                        if (e.c.type == drums::Hit && e.c.i[0] == pad)
                            result.events.push_back(e);
                    return result;
                };
                const bool solo = std::any_of(std::begin(pattern.lanes), std::end(pattern.lanes),
                                              [](const auto &lane) { return lane.solo; });
                for (int i = 0; !solo && i < drums::PadCount; ++i) {
                    if (i == drums::Sub && (loaded.heldSub() || pattern.heldSub()))
                        continue;
                    if (Studio::sameClip(eventsFor(expected, i), eventsFor(clip, i)))
                        loaded.lanes[i] = pattern.lanes[i];
                }
            }
            if (clip.length == 0) {
                for (auto &lane : loaded.lanes) {
                    lane.resize(Studio::RecentDrums::beats);
                    lane.quantise = true;
                }
            }
            pattern = std::move(loaded);
            slot = next;
            expected = std::move(clip);
            undo.clear();
            redo.clear();
        }
        takes = part.takes;
        for (int i = 0; i < drums::PadCount; ++i)
            heard[i] = part.data[drums::kDataHeard + i];
        return true;
    }

    bool rememberable(const Studio::RecentDrums::Hit &hit) const {
        return !preview && !(pattern.heldSub() && hit.c.i[0] == drums::Sub) &&
               !(hit.c.flags & (Command::Continue | Command::Sampled | Command::NoRecord));
    }

    Rotation::Hit remembered(const Studio::RecentDrums::Hit &hit, double anchor) const {
        const auto &lane = pattern.lanes[hit.c.i[0]];
        const auto wrap = [](double beat, double period) { return beat - std::floor(beat / period) * period; };
        return {wrap(hit.beat - anchor, lane.length) / lane.length, hit.c};
    }

    QVariantMap state() const {
        const auto &lane = pattern.lanes[pad];
        QStringList names;
        for (int i = 0; i < drums::PadCount; ++i)
            names << QString::fromUtf8(drums::padName(i, kit)).toUpper();
        QVariantList hits;
        for (const auto &h : lane.hits)
            hits << QVariantMap{{"phase", lane.time(h) / lane.length}, {"step", lane.step(h)},
                                {"ghost", h.ghost}, {"index", int(hits.size())}};
        return {{"names", names}, {"pad", pad}, {"name", names[pad]}, {"hits", hits},
                {"steps", lane.steps}, {"division", lane.division}, {"triplet", lane.triplet},
                {"swing", lane.swing}, {"quantise", lane.quantise}, {"length", lane.length},
                {"rotate", std::round(lane.offset * lane.steps)}, {"level", lane.level},
                {"mute", lane.mute}, {"solo", lane.solo}, {"canUndo", !undo.empty()}, {"canRedo", !redo.empty()}};
    }

    Command strike(const PartView &part) const {
        Command c;
        c.type = drums::Hit;
        c.flags = Command::Quantize;
        c.i[0] = pad;
        c.i[2] = kit + 1;
        c.f[0] = 0.8f;
        c.f[1] = c.f[2] = 0.5f;
        const float *edit = part.data + 40 + 3 * pad;
        if (drums::tonal(pad, kit))
            c.i[1] = int(std::round(edit[0]));
        else
            c.f[3] = edit[0];
        c.f[4] = edit[1];
        c.f[5] = pad == drums::Sub ? 0.25f : 0;
        c.f[6] = edit[2];
        return c;
    }

    bool change(RotationClip &next, const PartView &part, const QString &action, int value, double amount) const {
        if (preview || (next.heldSub() && pad == drums::Sub))
            return false;
        auto &lane = next.lanes[pad];
        if (action == "cycle" && value >= 0 && value < lane.steps)
            lane.cycle(value, strike(part));
        else if (action == "move" && value >= 0 && value < int(lane.hits.size()) && amount >= 0 && amount < lane.steps)
            lane.place(lane.hits[value], int(amount));
        else if (action == "nudge" && value >= 0 && value < int(lane.hits.size())) {
            lane.quantise = false;
            lane.nudge(lane.hits[value], amount);
        } else if (action == "grid")
            return lane.preset(value, lane.triplet);
        else if (action == "triplet")
            return lane.division && lane.preset(lane.division, !lane.triplet);
        else if (action == "count" && value >= 1 && value <= 96) {
            lane.preset(0, false);
            lane.steps = value;
        } else if (action == "length")
            return lane.resize(value);
        else if (action == "rotate")
            lane.rotate(value);
        else if (action == "quantise")
            lane.quantise = !lane.quantise;
        else if (action == "swing")
            lane.swing = std::clamp(value, 0, 100);
        else if (action == "level")
            lane.level = std::clamp(value, 0, 100);
        else if (action == "mute")
            lane.mute = !lane.mute;
        else if (action == "solo")
            lane.solo = !lane.solo;
        else if (action == "clear")
            lane.hits.clear();
        else if (action == "mutate") {
            static std::mt19937 random(std::random_device{}());
            lane.mutate(random());
        } else if (action == "copyBar") {
            const int bars = int(lane.length) / 4;
            // A whole-bar shift must preserve the grid and swing pairs.
            if (bars < 2 || value < 0 || value >= bars || lane.length != bars * 4 ||
                lane.steps % bars || (lane.swing && (lane.steps / bars) % 2))
                return false;
            std::vector<Rotation::Hit> copies;
            for (const auto &hit : lane.hits) {
                if (int(lane.time(hit) / 4) != value)
                    continue;
                if (copies.size() + bars > kClipEvents)
                    return false;
                for (int bar = 0; bar < bars; ++bar) {
                    copies.push_back(hit);
                    lane.nudge(copies.back(), (bar - value) * 4);
                }
            }
            if (copies.empty())
                return false;
            lane.hits.swap(copies);
        } else if (action == "fill") {
            for (int i = 0; i < lane.steps; ++i)
                if (std::none_of(lane.hits.begin(), lane.hits.end(), [&](const auto &h) { return lane.step(h) == i; }))
                    lane.cycle(i, strike(part));
        } else
            return false;
        return true;
    }
};

} // namespace tf
