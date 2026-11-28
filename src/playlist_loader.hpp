#pragma once

#include <atomic>
#include <exception>
#include <functional>
#include <utility>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace cryget {

// UI-thread start/cancel/take; the worker publishes one complete batch.
// Destruction cancels and joins before any UI-owned state can disappear.
class PlaylistLoader {
public:
    struct Result {
        std::vector<std::string> urls;
        std::string error;
        bool canceled = false;
    };
    using Expand = std::function<std::vector<std::string>(const std::string&, const std::atomic<bool>*)>;
    ~PlaylistLoader() { stop(); }
    bool start(std::string input, Expand expand) {
        if (active_) return false;
        canceled_ = false;
        active_ = true;
        try {
            worker_ = std::thread([this, input = std::move(input), expand = std::move(expand)] {
                Result result;
                try { result.urls = expand(input, &canceled_); }
                catch (const std::exception& error) { result.error = error.what(); }
                catch (...) { result.error = "Playlist parsing failed"; }
                std::lock_guard lock(mutex_);
                result_ = std::move(result);
            });
        } catch (const std::exception& error) {
            std::lock_guard lock(mutex_);
            result_ = Result{{}, error.what(), false};
        }
        return true;
    }
    void cancel() { canceled_ = true; }
    bool canceling() const { return canceled_.load(); }
    bool ready() {
        std::lock_guard lock(mutex_);
        return result_.has_value();
    }
    std::optional<Result> take() {
        std::optional<Result> result;
        {
            std::lock_guard lock(mutex_);
            if (!result_) return {};
            result = std::move(result_);
            result_.reset();
        }
        if (worker_.joinable()) worker_.join();
        active_ = false;
        result->canceled = canceled_.load();
        if (result->canceled) { result->urls.clear(); result->error.clear(); }
        return result;
    }
    void stop() {
        cancel();
        if (worker_.joinable()) worker_.join();
        std::lock_guard lock(mutex_);
        result_.reset();
        active_ = false;
    }
private:
    std::thread worker_;
    std::mutex mutex_;
    std::optional<Result> result_;
    std::atomic<bool> canceled_{false};
    bool active_ = false;
};
} // namespace cryget
