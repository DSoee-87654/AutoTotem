#pragma once
// Who may reroll, what is waiting, and which reopened window must be ignored. No engine types.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <optional>
#include <vector>

#include "core/Config.hpp"

namespace livereroll {

using Milliseconds = std::int64_t;

// A world is "local and alone" while exactly one server-side player of this very process ticks and
// it is the player in front of the screen. On a server or Realm the process has no such player at
// all, so nothing about addresses, names or menus is ever consulted.
class Authority {
public:
    static constexpr Milliseconds kFresh = 2000;

    // Server thread, once per tick and player.
    void playerTicked(const void* player, std::int64_t id, Milliseconds now) {
        std::lock_guard lock(mMutex);
        std::erase_if(mPlayers, [&](const Seen& s) { return now - s.at > kFresh || s.player == player; });
        if (mPlayers.empty() && (now - mLastTick > kFresh || id != mId)) ++mWorld;
        mPlayers.push_back({player, id, now});
        mLastTick = now;
        mId = id;
    }
    [[nodiscard]] bool allows(std::int64_t id, Milliseconds now) const {
        std::lock_guard lock(mMutex);
        int alive = 0;
        bool mine = false;
        for (const auto& s : mPlayers) {
            if (now - s.at > kFresh) continue;
            ++alive;
            mine = mine || s.id == id;
        }
        return alive == 1 && mine;
    }
    // The world runs in this process and `id` is in it, alone or with guests.
    [[nodiscard]] bool hosts(std::int64_t id, Milliseconds now) const {
        std::lock_guard lock(mMutex);
        return std::any_of(mPlayers.begin(), mPlayers.end(),
                           [&](const Seen& s) { return s.id == id && now - s.at <= kFresh; });
    }
    [[nodiscard]] int playerCount(Milliseconds now) const {
        std::lock_guard lock(mMutex);
        return static_cast<int>(std::count_if(mPlayers.begin(), mPlayers.end(),
                                              [&](const Seen& s) { return now - s.at <= kFresh; }));
    }
    // Changes whenever another world was entered.
    [[nodiscard]] std::uint64_t world() const {
        std::lock_guard lock(mMutex);
        return mWorld;
    }

private:
    struct Seen {
        const void* player;
        std::int64_t id;
        Milliseconds at;
    };
    mutable std::mutex mMutex;
    std::vector<Seen> mPlayers;
    std::uint64_t mWorld{};
    std::int64_t mId{};
    Milliseconds mLastTick{-1'000'000};
};

// A trader whose definition asks for the old trading window is shown in the new one, which has the
// levels and the button. The server decides; the screen follows the same decision.
class NewWindow {
public:
    void chosen(std::int64_t trader, Milliseconds now) {
        std::lock_guard lock(mMutex);
        mTrader = trader;
        mUntil = now + 5000;
    }
    [[nodiscard]] bool take(std::int64_t trader, Milliseconds now) {
        std::lock_guard lock(mMutex);
        const bool yes = trader == mTrader && now <= mUntil;
        if (yes) mUntil = -1;
        return yes;
    }

private:
    std::mutex mMutex;
    std::int64_t mTrader{};
    Milliseconds mUntil{-1};
};

struct Request {
    Screen screen{};
    std::uint64_t window{}; // the open screen this belongs to
    std::uint64_t world{};
    std::int64_t player{};
    std::int64_t trader{};  // trading only
    Milliseconds at{};
};

// Taps wait here for the next server tick. One tap is one entry, one entry is handled per tick.
class RequestQueue {
public:
    static constexpr std::size_t kMax = 8;
    static constexpr Milliseconds kMaxAge = 3000;

    bool push(const Request& r) {
        std::lock_guard lock(mMutex);
        if (mWaiting.size() >= kMax) return false;
        mWaiting.push_back(r);
        return true;
    }
    [[nodiscard]] std::optional<Request> pop(std::int64_t player, std::uint64_t world, Milliseconds now) {
        std::lock_guard lock(mMutex);
        // Modified: every player of the world asks here once per tick, so another player's turn
        // must leave this player's request waiting.
        std::erase_if(mWaiting, [&](const Request& r) { return r.world != world || now - r.at > kMaxAge; });
        const auto it = std::find_if(mWaiting.begin(), mWaiting.end(),
                                     [&](const Request& r) { return r.player == player; });
        if (it == mWaiting.end()) return std::nullopt;
        const Request found = *it;
        mWaiting.erase(it);
        return found;
    }
    void cancelWindow(std::uint64_t window) {
        std::lock_guard lock(mMutex);
        std::erase_if(mWaiting, [&](const Request& r) { return r.window == window; });
    }
    void clear() {
        std::lock_guard lock(mMutex);
        mWaiting.clear();
    }
    [[nodiscard]] std::size_t size() const {
        std::lock_guard lock(mMutex);
        return mWaiting.size();
    }

private:
    mutable std::mutex mMutex;
    std::deque<Request> mWaiting;
};

// The game sends trades with the packet that also opens the window. The window is already open, so
// that part is skipped, once per list the mod sent. If the player closed it meanwhile, it stays shut.
class ReopenGuard {
public:
    static constexpr Milliseconds kMaxAge = 3000;

    void expect(std::int64_t trader, Milliseconds now) {
        std::lock_guard lock(mMutex);
        mExpected.push_back({trader, now});
    }
    [[nodiscard]] bool consume(std::int64_t trader, Milliseconds now) {
        std::lock_guard lock(mMutex);
        std::erase_if(mExpected, [&](const auto& e) { return now - e.at > kMaxAge; });
        const auto it = std::find_if(mExpected.begin(), mExpected.end(),
                                     [&](const auto& e) { return e.trader == trader; });
        if (it == mExpected.end()) return false;
        mExpected.erase(it);
        return true;
    }

private:
    struct Entry {
        std::int64_t trader;
        Milliseconds at;
    };
    std::mutex mMutex;
    std::vector<Entry> mExpected;
};

} // namespace livereroll
