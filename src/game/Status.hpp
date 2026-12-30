#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#include "core/Config.hpp"
#include "game/Result.hpp"

namespace livereroll {

// What the settings menu shows. Written by the game threads, read by the menu.
struct Status {
    std::atomic<bool> windowOpen{};
    std::atomic<int> window{};            // Screen
    std::atomic<bool> insideButton{};     // the open layout contains the button
    std::atomic<bool> allowed{};          // own offline world, alone
    std::atomic<bool> hosted{};           // own world, perhaps with guests
    std::atomic<Outcome> ready{Outcome::None};
    std::atomic<Outcome> last{Outcome::None};
    std::atomic<std::int64_t> latencyMs{-1};
    std::atomic<std::uint32_t> rerolls{};
    std::atomic<bool> newStyleWindow{};   // the server has a window open that no known screen shows
    std::atomic<std::uint32_t> layouts{}; // layout files that received the button

    void fail(std::string text);          // start-up error, kept for good
    [[nodiscard]] std::string failure() const;

private:
    mutable std::mutex mMutex;
    std::string mFailure;
};

[[nodiscard]] Status& status();
[[nodiscard]] const char* explain(Outcome outcome);
[[nodiscard]] std::string describeStatus(const Config& config);

} // namespace livereroll
