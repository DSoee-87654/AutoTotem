#pragma once
#include <array>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>

namespace livereroll {

enum class Screen : int { Enchanting = 0, Trading = 1 };
inline constexpr int kScreens = 2;

enum class Placement : int { Inside = 0, Free = 1 };

struct ScreenConfig {
    bool enabled{true};
    bool showButton{true};
    Placement placement{Placement::Inside};
    // Hundredths, so a value is exactly what the slider shows.
    int nudgeX{0};   // -500..500: beside its usual place, 100 = a tenth of the panel (enchanting only)
    int nudgeY{0};
    int placeX{920}; // 0..1000: free place, from the left edge of the safe area to the right one
    int placeY{500}; // 0..1000: from top to bottom
    int size{100};   // 60..250 percent of the usual size
    int cost{0};     // 0..10 experience levels per reroll

    bool operator==(const ScreenConfig&) const = default;
};

struct Config {
    bool enabled{true};
    std::array<ScreenConfig, kScreens> screens{};
    bool wanderingTrader{true};
    bool keepTrades{};      // used offers and reached levels stay
    bool mixTrades{true};   // offers a villager's own table cannot change come from other villagers
    int luck{10};           // 0..100 percent for every new offer to become a lucky one
    bool tooltip{true};
    int hotkey{0}; // Android key code, 0 = none

    [[nodiscard]] ScreenConfig& at(Screen s) { return screens[static_cast<int>(s)]; }
    [[nodiscard]] const ScreenConfig& at(Screen s) const { return screens[static_cast<int>(s)]; }
    bool operator==(const Config&) const = default;
};

// Applies one "key = value" pair as the Mod Menu sends it. Unknown keys and unreadable numbers are
// refused, numbers out of range are clamped.
bool applySetting(Config& config, std::string_view key, std::string_view value);
[[nodiscard]] std::string settingValue(const Config& config, std::string_view key);

[[nodiscard]] std::string toJson(const Config& config);
// Reads a flat JSON object. Anything missing or invalid keeps its default. False if not JSON.
bool fromJson(std::string_view text, Config& config);

class ConfigStore {
public:
    void open(std::filesystem::path file);
    [[nodiscard]] Config get() const;
    bool set(std::string_view key, std::string_view value); // true when something changed
    void flush(); // writes the file when needed; sliders send too many values to write each one
    void resetPlacement(Screen screen);

private:
    void saveLocked() const;
    mutable std::mutex mMutex;
    bool mUnsaved{};
    Config mConfig;
    std::filesystem::path mFile;
};

} // namespace livereroll
