#pragma once

#include <array>
#include <numeric>
#include <utility>

#include "drums.h"
#include "rotation.h"
#include "studio.h"

namespace tf {

// Convert the editable pad rotations to the ordinary drum commands the
// studio already plays, saves and exports.
struct RotationClip {
    struct Lane : Rotation {
        int level = 100;
        bool mute = false;
        bool solo = false;
    };
    Lane lanes[drums::PadCount];

    bool heldSub() const { return subLocked; }

    bool load(const ClipSet::Clip &clip) {
        if (!std::isfinite(clip.anchor) || clip.events.size() > kClipEvents)
            return false;

        RotationClip loaded;
        loaded.anchor = clip.anchor;
        if (clip.length != 0) {
            for (auto &lane : loaded.lanes) {
                if (!lane.resize(clip.length))
                    return false;
                if (!lane.division)
                    lane.preset(8, false);
            }
        }
        // A held 808 is an onset, pitch moves and a release sharing an ID.
        // Show its onset on the ring, but replay that whole lane verbatim.
        loaded.subLocked = std::any_of(clip.events.begin(), clip.events.end(), [](const ClipEvent &event) {
            return event.c.type == Command::On && event.c.i[0] == drums::Sub;
        });
        for (const auto &event : clip.events) {
            if (event.layer < 0 || event.layer >= kClipLayers || !(event.pos >= 0 && event.pos < clip.length))
                return false;
            const auto &c = event.c;
            // The studio can synthesize an Off at the loop boundary with
            // only the voice ID set, so don't rely on its pad number.
            const bool held = loaded.subLocked && (c.type == Command::Off ||
                (c.i[0] == drums::Sub && (c.type == Command::On || c.type == Command::Move || c.type == drums::Hit)));
            if (held || c.type == Command::Param) {
                loaded.fixed.push_back(event);
                loaded.fixedLength = int(clip.length);
                if (c.type != Command::On && c.type != drums::Hit)
                    continue;
            }
            if (!(held && c.type == Command::On && std::isfinite(c.f[0])) && !validHit(c))
                return false;
            loaded.lanes[c.i[0]].hits.push_back({event.pos / clip.length, c, false, event.layer});
        }
        for (auto &lane : loaded.lanes) {
            if (!lane.hits.empty() && std::all_of(lane.hits.begin(), lane.hits.end(),
                                                 [](const auto &hit) { return hit.c.f[0] == 0; })) {
                lane.level = 0;
                // A flattened silent lane can be turned up again. Its
                // previous velocity is no longer in the studio commands.
                for (auto &hit : lane.hits)
                    hit.c.f[0] = 0.8f;
            }
        }
        *this = std::move(loaded);
        return true;
    }

    bool compile(ClipSet::Clip &out) const {
        int period = fixedLength;
        bool soloed = false;
        for (const auto &lane : lanes) {
            soloed |= lane.solo;
            if (lane.hits.empty())
                continue;
            if (!(lane.length >= 1 && lane.length <= 256 && lane.length == std::floor(lane.length))
                || lane.steps < 1 || lane.steps > 96 || lane.swing < 0 || lane.swing > 100
                || !std::isfinite(lane.offset))
                return false;
            period = std::lcm(std::max(1, period), int(lane.length));
            if (period > 256)
                return false;
        }

        ClipSet::Clip result;
        result.length = period;
        result.anchor = anchor;
        if (fixedLength) {
            if (fixed.size() * (period / fixedLength) > kClipEvents)
                return false;
            for (int start = 0; start < period; start += fixedLength) {
                for (auto event : fixed) {
                    event.pos += start;
                    if (soloed && !lanes[drums::Sub].solo &&
                        (event.c.type == Command::On || event.c.type == drums::Hit))
                        event.c.f[0] = 0;
                    result.events.push_back(event);
                }
            }
        }
        for (int pad = 0; pad < drums::PadCount; ++pad) {
            const auto &lane = lanes[pad];
            if (lane.hits.empty() || (subLocked && pad == drums::Sub))
                continue;
            const float gain = lane.mute || (soloed && !lane.solo) ? 0.0f : std::clamp(lane.level, 0, 100) / 100.0f;
            std::vector<ClipEvent> cycle;
            std::array<int, 96> eventByStep;
            eventByStep.fill(-1);
            for (const auto &hit : lane.hits) {
                if (!validHit(hit.c) || hit.c.i[0] != pad || !std::isfinite(hit.phase) ||
                    hit.layer < 0 || hit.layer >= kClipLayers)
                    return false;
                Command c = hit.c;
                c.f[0] *= hit.ghost ? 0.5f : 1.0f;
                const ClipEvent event{lane.time(hit), c, -1e18, hit.layer};
                if (lane.quantise) {
                    int &existing = eventByStep[lane.step(hit)];
                    if (existing >= 0) {
                        if (c.f[0] > cycle[existing].c.f[0])
                            cycle[existing] = event;
                        continue;
                    }
                    existing = int(cycle.size());
                }
                cycle.push_back(event);
                if (cycle.size() > kClipEvents)
                    return false;
            }
            const int repeats = period / int(lane.length);
            if (result.events.size() + cycle.size() * repeats > kClipEvents)
                return false;
            for (auto &event : cycle)
                event.c.f[0] *= gain;
            for (int repeat = 0; repeat < repeats; ++repeat) {
                for (auto event : cycle) {
                    event.pos += repeat * lane.length;
                    result.events.push_back(event);
                }
            }
        }
        std::stable_sort(result.events.begin(), result.events.end(),
                         [](const auto &a, const auto &b) { return a.pos < b.pos; });
        out = std::move(result);
        return true;
    }

private:
    double anchor = 0;
    bool subLocked = false;
    int fixedLength = 0;
    std::vector<ClipEvent> fixed;

    static bool validHit(const Command &c) {
        return c.type == drums::Hit && c.i[0] >= 0 && c.i[0] < drums::PadCount
            && !(c.flags & (Command::Continue | Command::Sampled | Command::NoRecord)) && std::isfinite(c.f[0]);
    }
};

} // namespace tf
