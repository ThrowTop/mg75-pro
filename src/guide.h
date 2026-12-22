#pragma once

#include <cstdint>
#include <span>

namespace mg75::ui {

enum class Topic : std::uint8_t { Keyboard, Actuation, Intent, Socd, Calibration, Global, Lab };

enum class Doc : std::uint8_t {
    KeyboardLive,
    Actuation,
    RapidTrigger,
    Deadzones,
    RtBelowAct,
    IntentTrigger,
    IntentRtFast,
    SocdDepthOverlap,
    SocdBottomMode,
    SocdDeepestKey,
    PressGraph,
    Calibration,
    PollingRate,
    Profiles,
    Lighting,
    RawAdc,
    LabTools,
};

struct Article {
    int id;
    Doc doc;
    const char* title;
    const char* what;
    const char* how = nullptr;
    const char* limits = nullptr;
    const char* tip = nullptr;
};

struct TopicInfo {
    Topic topic;
    const char* name;
    const char* symbol;
    std::span<const Article> articles;
};

struct GuideTarget {
    Doc doc = Doc::KeyboardLive;
    int nonce = 0;
    bool operator==(const GuideTarget&) const = default;
};

std::span<const TopicInfo> topics();
const TopicInfo& topicInfo(Topic topic);
Topic topicOf(Doc doc);

} // namespace mg75::ui
