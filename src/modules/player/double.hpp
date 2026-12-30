#pragma once

#include "../Module.hpp"

#include <cstdint>

namespace doubling {

using StartBuildBlockFn = void (*)(void*, const void*, std::uint8_t, std::uint32_t);

// Called after the player's own placement: places one more block beyond it.
void afterBuild(StartBuildBlockFn original, void* gameMode, const void* position,
                std::uint8_t face, std::uint32_t interactionMode);

}

class DoubleBreakModule : public Module {
public:
    DoubleBreakModule();
    void onInit() override;
    void onEnable() override;
    void onDisable() override;
};

class DoubleBuildModule : public Module {
public:
    DoubleBuildModule();
    void onEnable() override;
    void onDisable() override;
};
