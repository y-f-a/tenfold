#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "part.h"

namespace tf {

// One drum's loop. Hit positions and rotation are fractions of its length,
// so changing the grid or the length preserves the underlying performance.
struct Rotation {
    int steps = 16;
    int division = 16; // zero for a custom count
    int swing = 0;
    bool triplet = false;
    bool quantise = false;
    double length = 4; // beats
    double offset = 0;

    struct Hit {
        double phase;
        Command c;
        bool ghost = false;
        int layer = 0; // Preserve the session layer assigned by Space.
    };
    std::vector<Hit> hits;

    double time(const Hit &hit) const {
        const double index = straightIndex(hit);
        const double position = quantise ? std::round(index) : index;
        return wrap(gridTime(position), length);
    }

    int step(const Hit &hit) const {
        return int(std::round(straightIndex(hit))) % steps;
    }

    double gridTime(double index) const {
        const double local = wrap(index, steps);
        const double withinPair = std::fmod(local, 2.0);
        // Pairs span the whole rotation, including on a triplet grid.
        // The interpolated delay also applies to unquantised hits.
        const bool paired = local - withinPair + 2 <= steps;
        const double delay = paired ? std::min(withinPair, 2 - withinPair) * swing / 200.0 : 0;
        return (index + delay) * length / steps;
    }

    void place(Hit &hit, int index) const {
        hit.phase = wrap(double(index % steps) / steps - offset, 1);
    }

    void nudge(Hit &hit, double beats) const {
        if (std::isfinite(beats))
            hit.phase = wrap(hit.phase + std::fmod(beats, length) / length, 1);
    }

    bool preset(int noteDivision, bool useTriplets) {
        if (noteDivision == 0) {
            division = 0;
            triplet = false;
            return true;
        }
        if (noteDivision != 4 && noteDivision != 8 && noteDivision != 16 && noteDivision != 32)
            return false;
        const int count = presetCount(length, noteDivision, useTriplets);
        if (!count)
            return false;
        steps = count;
        division = noteDivision;
        triplet = useTriplets;
        return true;
    }

    bool resize(double beats) {
        if (!(beats >= 1 && beats <= 256) || beats != std::floor(beats))
            return false;
        length = beats;
        if (division && !preset(division, triplet))
            preset(0, false);
        return true;
    }

    void rotate(int count) {
        offset = std::fmod(offset + double(count % steps) / steps, 1);
    }

    // Vary one subdivision without replacing the groove. Work on the
    // straight grid so both swing and the player's timing survive a move.
    void mutate(unsigned choice) {
        if (hits.empty())
            return;
        const auto onBeat = [&](int s) { return (s * int(length)) % steps == 0; };
        std::array<bool, 96> occupied{};
        std::vector<size_t> offbeats;
        for (size_t i = 0; i < hits.size(); ++i) {
            const int s = step(hits[i]);
            occupied[s] = true;
            if (!onBeat(s))
                offbeats.push_back(i);
        }
        auto &hit = hits[offbeats.empty() ? (choice / 2) % hits.size()
                                          : offbeats[(choice / 2) % offbeats.size()]];
        const int direction = choice % 2 ? 1 : -1;
        for (int delta : {direction, -direction}) {
            const int to = (step(hit) + steps + delta) % steps;
            if (occupied[to] || onBeat(to))
                continue;
            Hit moved = hit;
            nudge(moved, delta * length / steps);
            if (offbeats.empty()) {
                // Leave a bare pulse intact and add a quiet neighbour.
                moved.ghost = true;
                hits.push_back(moved);
            } else {
                hit = moved;
            }
            return;
        }
        // Dense patterns and beat-only grids can still vary their accents.
        hit.ghost = !hit.ghost;
    }

    void cycle(int index, const Command &newHit) {
        if (index < 0 || index >= steps)
            return;
        auto first = hits.end();
        for (auto it = hits.begin(); it != hits.end(); ++it) {
            if (step(*it) == index && (first == hits.end() || time(*it) < time(*first)))
                first = it;
        }
        if (first == hits.end()) {
            Hit hit{0, newHit};
            place(hit, index);
            hits.push_back(hit);
        } else if (first->ghost) {
            hits.erase(first);
        } else {
            first->ghost = true;
        }
    }

private:
    static double wrap(double value, double period) {
        const double local = value - std::floor(value / period) * period;
        return local < period ? local : 0;
    }

    double straightIndex(const Hit &hit) const {
        const double phase = wrap(hit.phase + offset, 1);
        return phase > 1 - 1e-12 ? 0 : phase * steps;
    }

    static int presetCount(double beats, int noteDivision, bool useTriplets) {
        const double count = beats * noteDivision / 4 * (useTriplets ? 1.5 : 1);
        return count >= 1 && count <= 96 && count == std::floor(count) ? int(count) : 0;
    }
};

} // namespace tf
