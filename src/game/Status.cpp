#include "game/Status.hpp"

#include "engine/Engine.hpp"

namespace livereroll {

void Status::fail(std::string text) {
    std::lock_guard lock(mMutex);
    mFailure = std::move(text);
}

std::string Status::failure() const {
    std::lock_guard lock(mMutex);
    return mFailure;
}

Status& status() {
    static Status instance;
    return instance;
}

const char* explain(Outcome o) {
    switch (o) {
        case Outcome::None: return "Waiting";
        case Outcome::Done: return "Ready";
        case Outcome::NoItem: return "Put an item in the table that can be enchanted";
        case Outcome::AllLocked: return "Every offer is kept. Turn off \"Keep used trades\" to change them";
        case Outcome::NoLevels: return "Not enough experience levels for the cost you set";
        case Outcome::TraderOff: return "Wandering traders are switched off in the settings";
        case Outcome::WrongWindow: return "The window was closed before the reroll";
        case Outcome::OldTrader: return "This trader uses the old trade_table component, which has no reroll";
        case Outcome::NoTable: return "This trader's trade table gave no offers";
        case Outcome::OtherShape: return "The new list has no room for the offers you keep, so the old ones stay";
        case Outcome::GameError: return "The game reported an error; the old offers stay";
        case Outcome::NotLocal: return "Only works in your own offline world while you are alone in it";
    }
    return "";
}

std::string describeStatus(const Config& config) {
    auto& s = status();
    if (const auto failure = s.failure(); !failure.empty()) return "Not working: " + failure;
    std::string text = "Minecraft " + std::string(engine::kGameVersion) + ", all game functions found.";
    if (!config.enabled) return text + "\nSwitched off.";
    if (s.layouts.load() == 0) text += "\nThe game has not loaded its window layouts yet. Restart it if this stays.";
    if (s.newStyleWindow.load()) {
        text += "\nThe game is showing its new-style trading window, which has no room for the button. "
                "Turn the new container screens off in the game's settings.";
    } else if (!s.windowOpen.load()) {
        text += "\nNo enchanting or trading window is open.";
    } else {
        text += s.window.load() == static_cast<int>(Screen::Enchanting) ? "\nEnchanting table: " : "\nTrading: ";
        text += s.allowed.load() ? explain(s.ready.load()) : explain(Outcome::NotLocal);
        text += ".";
        if (!s.allowed.load() && s.window.load() == static_cast<int>(Screen::Trading) && !s.hosted.load())
            text += "\nThis world runs somewhere else: every level is listed, and which offers are open is up to it.";
        if (!s.insideButton.load())
            text += "\nYour interface pack has no known place for the button. Choose \"Free place on the screen\".";
    }
    if (const auto last = s.last.load(); last != Outcome::None) {
        text += "\nLast reroll: ";
        text += last == Outcome::Done ? "done" : explain(last);
        if (last == Outcome::Done && s.latencyMs.load() >= 0)
            text += ", shown after " + std::to_string(s.latencyMs.load()) + " ms";
        text += ". Rerolls so far: " + std::to_string(s.rerolls.load()) + ".";
    }
    return text;
}

} // namespace livereroll
