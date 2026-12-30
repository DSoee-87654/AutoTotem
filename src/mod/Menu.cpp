#include "mod/Menu.hpp"

#include <utility>

#include "pl/ModMenuConfig.hpp"

namespace livereroll {
namespace {

using namespace pl::modmenu;

class Page {
public:
    explicit Page(const Config& config) : mConfig(config) {}

    void category(std::string id, std::string title) {
        mBuilder.category(id, std::move(title));
        mCategory = std::move(id);
    }
    void toggle(const std::string& key, std::string title, std::string text) {
        add(make(key, std::move(title), std::move(text), ConfigControlTypeV2::Toggle));
    }
    void slider(const std::string& key, std::string title, std::string text, int low, int high, int step,
                std::string unit, const std::string& freeOnly = {}) {
        auto n = make(key, std::move(title), std::move(text), ConfigControlTypeV2::SliderInt);
        if (!freeOnly.empty()) n.visibleWhen.push_back({freeOnly, ConfigConditionOpV2::Equals, "free"});
        n.minValue = std::to_string(low);
        n.maxValue = std::to_string(high);
        n.step = std::to_string(step);
        n.unit = std::move(unit);
        add(std::move(n));
    }
    // Steps of 0.01. The launcher gives a slider at most 1000 steps, so the range is 10 wide.
    void fineSlider(const std::string& prefix, const std::string& name, std::string title, std::string text, int low,
                    int high, const char* place) {
        auto n = make(prefix + name, std::move(title), std::move(text), ConfigControlTypeV2::SliderFloat);
        n.minValue = std::to_string(low);
        n.maxValue = std::to_string(high);
        n.step = "0.01";
        n.visibleWhen.push_back({prefix + "placement", ConfigConditionOpV2::Equals, place});
        add(std::move(n));
    }
    void placement(const std::string& key, const char* usual) {
        auto n = make(key, "Place", "The free place is for a spot of your own and for interface packs that leave no "
                                    "room for the button.",
                      ConfigControlTypeV2::Choice);
        n.choiceStyle = ConfigChoiceStyleV2::Segmented;
        for (auto [value, label] : {std::pair{"inside", usual}, std::pair{"free", "Free place on the screen"}}) {
            ConfigOptionV2 option;
            option.value = value;
            option.label = label;
            n.options.push_back(std::move(option));
        }
        add(std::move(n));
    }
    void keybind(const std::string& key, std::string title, std::string text) {
        add(make(key, std::move(title), std::move(text), ConfigControlTypeV2::Keybind));
    }
    void button(const std::string& key, std::string title, std::string text) {
        auto n = make(key, std::move(title), std::move(text), ConfigControlTypeV2::Button);
        n.hasCurrentValue = false;
        n.defaultValue.clear();
        add(std::move(n));
    }
    void info(std::string id, std::string title, std::string text) {
        ConfigNodeV2 n;
        n.id = std::move(id);
        n.category = mCategory;
        n.title = std::move(title);
        n.description = std::move(text);
        n.type = ConfigControlTypeV2::Info;
        add(std::move(n));
    }
    [[nodiscard]] std::string json(std::string first) {
        return mBuilder.defaultCategory(std::move(first)).toJson();
    }

private:
    ConfigNodeV2 make(const std::string& key, std::string title, std::string text, ConfigControlTypeV2 type) const {
        ConfigNodeV2 n;
        n.id = key;
        n.key = key;
        n.category = mCategory;
        n.title = std::move(title);
        n.description = std::move(text);
        n.type = type;
        n.defaultValue = settingValue(Config{}, key);
        n.currentValue = settingValue(mConfig, key);
        n.hasCurrentValue = true;
        return n;
    }
    void add(ConfigNodeV2 n) { mBuilder.node(std::move(n)); }

    const Config& mConfig;
    ConfigSchemaBuilder mBuilder;
    std::string mCategory;
};

void screenPage(Page& page, Screen screen, const std::string& prefix, const std::string& what) {
    const bool trading = screen == Screen::Trading;
    page.toggle(prefix + "button", "Show the button", "The key below works without it too.");
    page.placement(prefix + "placement", trading ? "In place of the ? button" : "Under the two slots");
    if (!trading) {
        page.fineSlider(prefix, "nudge_x", "Move left or right", "0 is the usual place.", -5, 5, "inside");
        page.fineSlider(prefix, "nudge_y", "Move up or down", "0 is the usual place.", -5, 5, "inside");
    }
    page.fineSlider(prefix, "place_x", "Left to right", "0 is the left edge of the screen's safe area, 10 the right edge.",
                    0, 10, "free");
    page.fineSlider(prefix, "place_y", "Top to bottom", "0 is the top edge of the screen's safe area, 10 the bottom edge.",
                    0, 10, "free");
    page.slider(prefix + "size", "Button size", "", 60, 250, 1, "%", trading ? prefix + "placement" : "");
    page.button(prefix + "reset", "Reset place and size", "");
    page.slider(prefix + "cost", "Price of a reroll", "Experience levels per " + what +
                " reroll. 0 is free. Creative never pays.", 0, 10, 1, "levels");
}

} // namespace

std::string menuSchema(const Config& config, const std::string& statusText) {
    Page page(config);
    page.category("general", "General");
    page.info("status", "Status", statusText);
    page.toggle("enchanting.enabled", "Reroll enchantments", "At the enchanting table, for the item that lies in it.");
    page.toggle("trading.enabled", "Reroll trades", "In the trading window of villagers and wandering traders.");
    page.toggle("wandering_trader", "Include wandering traders", "");
    page.slider("luck", "Lucky trades", "Chance for every new offer to sell something strong or useful, such as enchanted "
                "diamond or netherite gear, for a single item. 0 turns lucky trades off.", 0, 100, 1, "%");
    page.toggle("mix_trades", "Always new trades",
                "On: where a villager's own list has only one choice, the reroll takes a random trade of the same level "
                "from another villager. Traders of add-ons always use their own list.");
    page.toggle("keep_trades", "Keep used trades",
                "Off: a reroll changes every offer from level 1 to 5. On: used offers stay, and once a villager has "
                "traded, the offers of the levels it has reached.");
    page.toggle("tooltip", "Show the tooltip", "For mouse and controller pointer.");
    page.keybind("hotkey", "Reroll key", "Keyboard or controller key. It only works while one of the two windows is open.");
    page.category("enchanting", "Enchanting button");
    screenPage(page, Screen::Enchanting, "enchanting.", "enchantment");
    page.category("trading", "Trading button");
    screenPage(page, Screen::Trading, "trading.", "trade");
    return page.json("general");
}

} // namespace livereroll
