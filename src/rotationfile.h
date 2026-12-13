#pragma once

#include <QJsonArray>
#include "rotationclip.h"
#include "songfile.h"

namespace tf {

// Optional editor data. The normal clip is always the playback source.
// Keep the unscaled commands, including hits hidden by quantisation.
inline QJsonObject rotationData(const RotationClip &pattern) {
    QJsonArray lanes;
    ClipSet::Clip raw;
    raw.length = 1;
    for (int i = 0; i < drums::PadCount; ++i) {
        const auto &lane = pattern.lanes[i];
        if (pattern.heldSub() && i == drums::Sub) {
            lanes.append(QJsonObject{});
            continue;
        }
        QJsonArray hits;
        for (const auto &hit : lane.hits) {
            if (raw.events.size() >= kClipEvents)
                return {};
            // Equal timestamps preserve insertion order through clipFromJson.
            raw.events.push_back({0, hit.c, -1e18, hit.layer});
            hits.append(QJsonArray{hit.phase, hit.ghost});
        }
        lanes.append(QJsonObject{{"beats", lane.length}, {"steps", lane.steps}, {"division", lane.division},
                                 {"triplet", lane.triplet}, {"quantise", lane.quantise}, {"swing", lane.swing},
                                 {"offset", lane.offset}, {"level", lane.level}, {"mute", lane.mute},
                                 {"solo", lane.solo}, {"hits", hits}});
    }
    return {{"version", 1}, {"lanes", lanes}, {"commands", clipToJson(0, raw)["events"]}};
}

inline bool restoreRotations(const QJsonObject &data, const ClipSet::Clip &clip, RotationClip &out) {
    const auto lanes = data["lanes"].toArray();
    if (data["version"].toInt() != 1 || lanes.size() != drums::PadCount ||
        !data["commands"].isArray() || clip.length <= 0)
        return false;
    RotationClip candidate;
    if (!candidate.load(clip))
        return false;
    ClipSet::Clip raw;
    int slot = 0;
    if (!clipFromJson(QJsonObject{{"slot", 0}, {"beats", 1}, {"events", data["commands"]}}, &slot, &raw, nullptr))
        return false;
    size_t index = 0;
    for (int i = 0; i < drums::PadCount; ++i) {
        const auto o = lanes[i].toObject();
        if (candidate.heldSub() && i == drums::Sub)
            continue;
        auto &lane = candidate.lanes[i];
        const int steps = o["steps"].toInt(), division = o["division"].toInt(-1);
        lane.swing = o["swing"].toInt(-1);
        lane.level = o["level"].toInt(-1);
        lane.offset = o["offset"].toDouble(2);
        if (!lane.resize(o["beats"].toDouble()) || !lane.preset(division, o["triplet"].toBool()) ||
            steps < 1 || steps > 96 || (division && lane.steps != steps) ||
            lane.level < 0 || lane.level > 100 || lane.swing < 0 || lane.swing > 100 ||
            !(std::abs(lane.offset) <= 1) || !o["hits"].isArray())
            return false;
        lane.steps = steps;
        lane.quantise = o["quantise"].toBool();
        lane.mute = o["mute"].toBool();
        lane.solo = o["solo"].toBool();
        lane.hits.clear();
        for (const auto &value : o["hits"].toArray()) {
            const auto pair = value.toArray();
            const double phase = pair.at(0).toDouble(-1);
            if (pair.size() != 2 || !pair.at(1).isBool() || !(phase >= 0 && phase < 1) ||
                index >= raw.events.size() || raw.events[index].c.i[0] != i)
                return false;
            const auto &event = raw.events[index++];
            lane.hits.push_back({phase, event.c, pair.at(1).toBool(), event.layer});
        }
    }
    // Song files round positions to a millionth of a beat. Compare in that
    // representation so a stale extension cannot replace changed music.
    ClipSet::Clip rendered;
    if (index != raw.events.size() || !candidate.compile(rendered) || rendered.length != clip.length ||
        clipToJson(0, rendered) != clipToJson(0, clip))
        return false;
    out = std::move(candidate);
    return true;
}

} // namespace tf
