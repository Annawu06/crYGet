#include "playlist_loader.hpp"
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
using namespace std::chrono_literals;
void require(bool ok) { if (!ok) throw std::runtime_error("Playlist loader invariant failed"); }
cryget::PlaylistLoader::Result wait(cryget::PlaylistLoader& loader) {
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto result = loader.take()) return *result;
        std::this_thread::sleep_for(1ms);
    }
    throw std::runtime_error("Playlist worker timed out");
}
int main() {
    cryget::PlaylistLoader loader;
    std::promise<void> entered, release;
    auto gate = release.get_future().share();
    std::string input = "video playlist";
    require(loader.start(input, [&](const auto& snapshot, auto*) {
        entered.set_value(); gate.wait();
        require(snapshot == "video playlist");
        return std::vector<std::string>{"video", "page1", "page2"};
    }));
    entered.get_future().wait();
    input = "edited";
    require(!loader.take()); // Slow pagination must never block the UI.
    require(!loader.start(input, {}));
    release.set_value();
    require(wait(loader).urls.size() == 3);
    require(!loader.take()); // Deliver exactly once.
    require(loader.start("", [](auto&, auto*) { return std::vector<std::string>{"late"}; }));
    const auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!loader.ready() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(1ms);
    require(loader.ready()); // Completion is already queued when Cancel arrives.
    loader.cancel();
    const auto canceled = wait(loader);
    require(canceled.canceled && canceled.urls.empty() && canceled.error.empty());
    require(loader.start("", [](auto&, auto*) -> std::vector<std::string> { throw std::runtime_error("network failure"); }));
    require(wait(loader).error == "network failure");
    require(loader.start("", [](auto&, auto*) { return std::vector<std::string>{}; }));
    require(wait(loader).urls.empty());
    require(loader.start("", [](auto&, const auto* cancel) {
        while (!cancel->load()) std::this_thread::yield();
        return std::vector<std::string>{"partial page"};
    }));
    loader.cancel();
    require(wait(loader).urls.empty());
    std::atomic<bool> exited{false};
    {
        cryget::PlaylistLoader closing;
        closing.start("", [&](auto&, const auto* cancel) {
            while (!cancel->load()) std::this_thread::yield();
            exited = true;
            return std::vector<std::string>{"must not be delivered"};
        });
    }
    require(exited); // Close waits for worker before releasing state.
    std::cout << "Playlist lifecycle tests passed\n";
}
