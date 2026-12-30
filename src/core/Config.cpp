#include "core/Config.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <optional>
#include <system_error>
#include <utility>
#include <vector>

namespace livereroll {
namespace {

std::optional<bool> readBool(std::string_view v) {
    if (v == "true" || v == "1") return true;
    if (v == "false" || v == "0") return false;
    return std::nullopt;
}

std::optional<int> readInt(std::string_view v) {
    // Sliders may send "12.0".
    int whole = 0;
    const auto [end, ec] = std::from_chars(v.data(), v.data() + v.size(), whole);
    if (ec != std::errc{}) return std::nullopt;
    const char* p = end;
    const char* last = v.data() + v.size();
    if (p != last) {
        if (*p != '.') return std::nullopt;
        for (++p; p != last; ++p)
            if (*p < '0' || *p > '9') return std::nullopt;
    }
    return whole;
}

bool setBool(bool& field, std::string_view v) {
    const auto b = readBool(v);
    if (b) field = *b;
    return b.has_value();
}

bool setInt(int& field, std::string_view v, int lo, int hi) {
    const auto n = readInt(v);
    if (n) field = std::clamp(*n, lo, hi);
    return n.has_value();
}

// "0.03", "1.0E-2": sliders send decimal numbers the way Java writes them.
bool setHundredths(int& field, std::string_view v, int lo, int hi) {
    const std::string number(v);
    if (number.empty() || number.find_first_not_of("+-.0123456789eE") != std::string::npos) return false;
    char* end = nullptr;
    const double n = std::strtod(number.c_str(), &end);
    if (*end != '\0' || !std::isfinite(n)) return false;
    field = static_cast<int>(std::lround(std::clamp(n * 100.0, static_cast<double>(lo), static_cast<double>(hi))));
    return true;
}

std::string hundredths(int v) {
    const int size = std::abs(v);
    return (v < 0 ? "-" : "") + std::to_string(size / 100) + "." + std::to_string(100 + size % 100).substr(1);
}

std::string text(bool v) { return v ? "true" : "false"; }

// Splits "enchanting.size" into the screen and the rest.
std::optional<std::pair<Screen, std::string_view>> screenKey(std::string_view key) {
    constexpr std::string_view e = "enchanting.", t = "trading.";
    if (key.starts_with(e)) return std::pair{Screen::Enchanting, key.substr(e.size())};
    if (key.starts_with(t)) return std::pair{Screen::Trading, key.substr(t.size())};
    return std::nullopt;
}

constexpr std::string_view kScreenKeys[] = {"enabled", "button", "placement", "nudge_x", "nudge_y",
                                            "place_x", "place_y", "size", "cost"};
// The trading button takes the place of the "?" button and only moves when it is placed freely.
bool hasKey(Screen screen, std::string_view key) {
    return screen == Screen::Enchanting || !key.starts_with("nudge_");
}
constexpr std::string_view kGlobalKeys[] = {"enabled", "wandering_trader", "keep_trades", "mix_trades",
                                            "luck",    "tooltip",          "hotkey"};
// 2: the enchanting button is under the two slots, so older positions and sizes beside the title
// would put it in the wrong place. The free place is not affected.
constexpr std::string_view kLayoutKey = "layout";
constexpr int kLayout = 2;

struct Reader {
    std::string_view s;
    std::size_t i{};

    void space() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
    }
    bool take(char c) {
        space();
        if (i < s.size() && s[i] == c) return ++i, true;
        return false;
    }
    std::optional<std::string> string() {
        space();
        if (i >= s.size() || s[i] != '"') return std::nullopt;
        std::string out;
        for (++i; i < s.size(); ++i) {
            if (s[i] == '"') return ++i, out;
            if (s[i] == '\\') {
                if (++i >= s.size()) return std::nullopt;
            }
            out += s[i];
        }
        return std::nullopt;
    }
    std::optional<std::string> value() {
        space();
        if (i < s.size() && s[i] == '"') return string();
        const std::size_t from = i;
        while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ' ' && s[i] != '\n' &&
               s[i] != '\r' && s[i] != '\t')
            ++i;
        if (i == from) return std::nullopt;
        return std::string(s.substr(from, i - from));
    }
};

} // namespace

bool applySetting(Config& c, std::string_view key, std::string_view v) {
    if (const auto sk = screenKey(key)) {
        ScreenConfig& s = c.at(sk->first);
        const auto k = sk->second;
        if (!hasKey(sk->first, k)) return false;
        if (k == "enabled") return setBool(s.enabled, v);
        if (k == "button") return setBool(s.showButton, v);
        if (k == "placement") {
            if (v != "inside" && v != "free") return false;
            s.placement = v == "free" ? Placement::Free : Placement::Inside;
            return true;
        }
        if (k == "nudge_x") return setHundredths(s.nudgeX, v, -500, 500);
        if (k == "nudge_y") return setHundredths(s.nudgeY, v, -500, 500);
        if (k == "place_x") return setHundredths(s.placeX, v, 0, 1000);
        if (k == "place_y") return setHundredths(s.placeY, v, 0, 1000);
        if (k == "move_x" || k == "move_y") { // files of version 1.0.0: whole percent from the old middle
            int percent = 0;
            if (!setInt(percent, v, -50, 50)) return false;
            const bool x = k == "move_x";
            (x ? s.placeX : s.placeY) = std::clamp((x ? 920 : 500) + percent * 20, 0, 1000);
            if (sk->first == Screen::Enchanting) (x ? s.nudgeX : s.nudgeY) = percent * 10;
            return true;
        }
        if (k == "size") return setInt(s.size, v, 60, 250);
        if (k == "cost") return setInt(s.cost, v, 0, 10);
        return false;
    }
    if (key == "enabled") return setBool(c.enabled, v);
    if (key == "wandering_trader") return setBool(c.wanderingTrader, v);
    if (key == "keep_trades") return setBool(c.keepTrades, v);
    if (key == "mix_trades") return setBool(c.mixTrades, v);
    if (key == "luck") return setInt(c.luck, v, 0, 100);
    if (key == "tooltip") return setBool(c.tooltip, v);
    if (key == "hotkey") return setInt(c.hotkey, v, 0, 1000);
    return false;
}

std::string settingValue(const Config& c, std::string_view key) {
    if (const auto sk = screenKey(key)) {
        const ScreenConfig& s = c.at(sk->first);
        const auto k = sk->second;
        if (k == "enabled") return text(s.enabled);
        if (k == "button") return text(s.showButton);
        if (k == "placement") return s.placement == Placement::Free ? "free" : "inside";
        if (k == "nudge_x") return hundredths(s.nudgeX);
        if (k == "nudge_y") return hundredths(s.nudgeY);
        if (k == "place_x") return hundredths(s.placeX);
        if (k == "place_y") return hundredths(s.placeY);
        if (k == "size") return std::to_string(s.size);
        if (k == "cost") return std::to_string(s.cost);
        return {};
    }
    if (key == "enabled") return text(c.enabled);
    if (key == "wandering_trader") return text(c.wanderingTrader);
    if (key == "keep_trades") return text(c.keepTrades);
    if (key == "mix_trades") return text(c.mixTrades);
    if (key == "luck") return std::to_string(c.luck);
    if (key == "tooltip") return text(c.tooltip);
    if (key == "hotkey") return std::to_string(c.hotkey);
    return {};
}

std::string toJson(const Config& c) {
    std::vector<std::string> keys;
    for (auto k : kGlobalKeys) keys.emplace_back(k);
    for (auto [screen, prefix] : {std::pair{Screen::Enchanting, "enchanting."}, std::pair{Screen::Trading, "trading."}})
        for (auto k : kScreenKeys)
            if (hasKey(screen, k)) keys.push_back(prefix + std::string(k));
    std::string out = "{\n  \"" + std::string(kLayoutKey) + "\": " + std::to_string(kLayout) + ",\n";
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const std::string v = settingValue(c, keys[i]);
        const bool quoted = keys[i].ends_with("placement");
        out += "  \"" + keys[i] + "\": " + (quoted ? "\"" + v + "\"" : v);
        out += i + 1 < keys.size() ? ",\n" : "\n";
    }
    return out + "}\n";
}

bool fromJson(std::string_view source, Config& c) {
    Reader r{source};
    if (!r.take('{')) return false;
    Config next;
    int layout = 1;
    if (!r.take('}')) {
        do {
            const auto key = r.string();
            if (!key || !r.take(':')) return false;
            const auto value = r.value();
            if (!value) return false;
            if (*key == kLayoutKey) setInt(layout, *value, 1, kLayout);
            else applySetting(next, *key, *value); // unknown or invalid: default stays
        } while (r.take(','));
        if (!r.take('}')) return false;
    }
    if (layout < kLayout) {
        ScreenConfig& e = next.at(Screen::Enchanting);
        e.nudgeX = e.nudgeY = 0;
        if (e.placement == Placement::Inside) e.size = 100;
    }
    c = next;
    return true;
}

void ConfigStore::open(std::filesystem::path file) {
    std::lock_guard lock(mMutex);
    mFile = std::move(file);
    std::ifstream in(mFile, std::ios::binary);
    if (in) {
        const std::string body{std::istreambuf_iterator<char>(in), {}};
        if (!fromJson(body, mConfig)) mConfig = {};
    }
    saveLocked();
}

Config ConfigStore::get() const {
    std::lock_guard lock(mMutex);
    return mConfig;
}

bool ConfigStore::set(std::string_view key, std::string_view value) {
    std::lock_guard lock(mMutex);
    Config next = mConfig;
    if (!applySetting(next, key, value) || next == mConfig) return false;
    mConfig = next;
    mUnsaved = true;
    return true;
}

void ConfigStore::flush() {
    std::lock_guard lock(mMutex);
    if (mUnsaved) saveLocked();
    mUnsaved = false;
}

void ConfigStore::resetPlacement(Screen screen) {
    std::lock_guard lock(mMutex);
    ScreenConfig& s = mConfig.at(screen);
    const ScreenConfig defaults;
    s.placement = defaults.placement;
    s.nudgeX = defaults.nudgeX;
    s.nudgeY = defaults.nudgeY;
    s.placeX = defaults.placeX;
    s.placeY = defaults.placeY;
    s.size = defaults.size;
    mUnsaved = true;
}

void ConfigStore::saveLocked() const {
    if (mFile.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(mFile.parent_path(), ec);
    const auto temporary = std::filesystem::path(mFile).concat(".tmp");
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << toJson(mConfig);
        if (!out.flush()) return;
    }
    std::filesystem::rename(temporary, mFile, ec);
}

} // namespace livereroll
