#pragma once

#include "../Module.hpp"

#include <atomic>
#include <string>
#include <string_view>

namespace bedrocktools::sdk { class Player; class Actor; }

class PvpBotModule : public Module {
public:
    PvpBotModule();
    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void onMenuRegistered() override;
    bool onMenuConfigChanged(std::string_view key, std::string_view value) override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

private:
    void showButton();
    void preTick(bedrocktools::sdk::Player* player);
    void tick(bedrocktools::sdk::Player* player);
    void apply(std::string_view key, std::string_view value);

    // Written by the menu thread, read by the game thread.
    std::atomic<int> m_type{0};
    std::atomic<int> m_difficulty{1};
    std::atomic<int> m_players{1};
    std::atomic_bool m_mobs{true};
    std::atomic_bool m_follow{true};
    std::atomic_bool m_running{false};
    bool m_menuReady = false;
};
