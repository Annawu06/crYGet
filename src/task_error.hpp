#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace cryget {

enum class TaskError {
    Network, InvalidUrl, Unavailable, Parse, Storage, Merge, Canceled, Unknown
};

inline TaskError classify_task_error(std::string_view message) {
    std::string value(message);
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const auto has = [&](std::string_view word) { return value.find(word) != std::string::npos; };
    if (has("cancel") || has("interrupt")) return TaskError::Canceled;
    if (has("disk") || has("space") || has("permission") || has("writing") ||
        has("save finished") || has("output file") || has("download folder")) return TaskError::Storage;
    if (has("merge") || has("mux") || has("audio/video")) return TaskError::Merge;
    if (has("timeout") || has("timed out") || has("connection") || has("network") ||
        has("http ") || has("curl") || has("winhttp")) return TaskError::Network;
    if (has("invalid url") || has("invalid link") || has("unsupported url")) return TaskError::InvalidUrl;
    if (has("unavailable") || has("private video") || has("not accessible")) return TaskError::Unavailable;
    if (has("parse") || has("format") || has("stream") || has("player script") ||
        has("mp4")) return TaskError::Parse;
    return TaskError::Unknown;
}

inline const char* task_error_code(TaskError error) {
    switch (error) {
        case TaskError::Network: return "NETWORK";
        case TaskError::InvalidUrl: return "INVALID_URL";
        case TaskError::Unavailable: return "UNAVAILABLE";
        case TaskError::Parse: return "PARSE";
        case TaskError::Storage: return "STORAGE";
        case TaskError::Merge: return "MERGE";
        case TaskError::Canceled: return "CANCELED";
        default: return "UNKNOWN";
    }
}

} // namespace cryget
