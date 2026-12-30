#include "core/Treasure.hpp"

namespace livereroll {
namespace {

// Numbers of the game's enchantments.
enum Id : std::uint8_t {
    Protection = 0, FireProtection = 1, FeatherFalling = 2, Thorns = 5, Respiration = 6, DepthStrider = 7,
    AquaAffinity = 8, Sharpness = 9, Knockback = 12, FireAspect = 13, Looting = 14, Efficiency = 15, SilkTouch = 16,
    Unbreaking = 17, Fortune = 18, Power = 19, Punch = 20, Flame = 21, Infinity = 22, Luck = 23, Lure = 24, Mending = 26,
    Impaling = 29, Loyalty = 31, Channeling = 32, Multishot = 33, Piercing = 34, QuickCharge = 35, SoulSpeed = 36,
    SwiftSneak = 37, WindBurst = 38, Density = 39
};

// Every list holds only enchantments that the item can have together.
constexpr EnchantRange kSword[] = {{Sharpness, 4, 5, true}, {Unbreaking, 2, 3, true}, {Looting, 2, 3, false},
                                   {FireAspect, 1, 2, false}, {Knockback, 1, 2, false}, {Mending, 1, 1, false}};
constexpr EnchantRange kAxe[] = {{Efficiency, 4, 5, true}, {Unbreaking, 2, 3, true}, {Sharpness, 4, 5, false},
                                 {Mending, 1, 1, false}};
constexpr EnchantRange kFortune[] = {{Efficiency, 4, 5, true}, {Fortune, 2, 3, true}, {Unbreaking, 2, 3, true},
                                     {Mending, 1, 1, false}};
constexpr EnchantRange kSilk[] = {{Efficiency, 4, 5, true}, {SilkTouch, 1, 1, true}, {Unbreaking, 2, 3, true},
                                  {Mending, 1, 1, false}};
constexpr EnchantRange kHelmet[] = {{Protection, 3, 4, true}, {Unbreaking, 2, 3, true}, {Respiration, 2, 3, false},
                                    {AquaAffinity, 1, 1, false}, {Mending, 1, 1, false}};
constexpr EnchantRange kChest[] = {{Protection, 3, 4, true}, {Unbreaking, 2, 3, true}, {Thorns, 2, 3, false},
                                   {Mending, 1, 1, false}};
constexpr EnchantRange kLegs[] = {{Protection, 3, 4, true}, {Unbreaking, 2, 3, true}, {SwiftSneak, 2, 3, false},
                                  {Mending, 1, 1, false}};
constexpr EnchantRange kBoots[] = {{Protection, 3, 4, true}, {Unbreaking, 2, 3, true}, {FeatherFalling, 3, 4, false},
                                   {DepthStrider, 2, 3, false}, {SoulSpeed, 2, 3, false}, {Mending, 1, 1, false}};
constexpr EnchantRange kBow[] = {{Power, 4, 5, true}, {Unbreaking, 2, 3, true}, {Infinity, 1, 1, false},
                                 {Flame, 1, 1, false}, {Punch, 1, 2, false}};
constexpr EnchantRange kCrossbow[] = {{QuickCharge, 2, 3, true}, {Unbreaking, 2, 3, true}, {Multishot, 1, 1, false},
                                      {Mending, 1, 1, false}};
constexpr EnchantRange kPiercing[] = {{QuickCharge, 2, 3, true}, {Piercing, 3, 4, true}, {Unbreaking, 2, 3, true},
                                      {Mending, 1, 1, false}};
constexpr EnchantRange kTrident[] = {{Loyalty, 2, 3, true}, {Impaling, 4, 5, true}, {Channeling, 1, 1, false},
                                     {Unbreaking, 2, 3, false}, {Mending, 1, 1, false}};
constexpr EnchantRange kMace[] = {{Density, 4, 5, true}, {Unbreaking, 2, 3, true}, {WindBurst, 1, 3, false},
                                  {FireAspect, 1, 2, false}, {Mending, 1, 1, false}};
constexpr EnchantRange kLasting[] = {{Unbreaking, 3, 3, true}, {Mending, 1, 1, true}};
constexpr EnchantRange kRod[] = {{Luck, 3, 3, true}, {Lure, 2, 3, true}, {Unbreaking, 2, 3, true}, {Mending, 1, 1, false}};
constexpr EnchantRange kMendingBook[] = {{Mending, 1, 1, true}};
constexpr EnchantRange kSharpnessBook[] = {{Sharpness, 5, 5, true}};
constexpr EnchantRange kProtectionBook[] = {{Protection, 4, 4, true}};
constexpr EnchantRange kFortuneBook[] = {{Fortune, 3, 3, true}};

// Items only, no blocks. A name the game does not know is skipped.
constexpr Treasure kTreasures[] = {
    {"minecraft:netherite_sword", 1, 1, 5, 1, kSword},
    {"minecraft:diamond_sword", 1, 1, 9, 1, kSword},
    {"minecraft:netherite_axe", 1, 1, 4, 1, kAxe},
    {"minecraft:diamond_axe", 1, 1, 7, 1, kAxe},
    {"minecraft:bow", 1, 1, 8, 1, kBow},
    {"minecraft:crossbow", 1, 1, 5, 1, kCrossbow},
    {"minecraft:crossbow", 1, 1, 3, 1, kPiercing},
    {"minecraft:trident", 1, 1, 6, 1, kTrident},
    {"minecraft:mace", 1, 1, 4, 1, kMace},
    {"minecraft:netherite_pickaxe", 1, 1, 4, 1, kFortune},
    {"minecraft:netherite_pickaxe", 1, 1, 2, 1, kSilk},
    {"minecraft:diamond_pickaxe", 1, 1, 7, 1, kFortune},
    {"minecraft:diamond_pickaxe", 1, 1, 4, 1, kSilk},
    {"minecraft:netherite_shovel", 1, 1, 3, 1, kSilk},
    {"minecraft:diamond_shovel", 1, 1, 5, 1, kSilk},
    {"minecraft:diamond_hoe", 1, 1, 3, 1, kFortune},
    {"minecraft:fishing_rod", 1, 1, 5, 1, kRod},
    {"minecraft:shears", 1, 1, 2, 1, kLasting},
    {"minecraft:shield", 1, 1, 4, 1, kLasting},
    {"minecraft:netherite_helmet", 1, 1, 4, 1, kHelmet},
    {"minecraft:diamond_helmet", 1, 1, 7, 1, kHelmet},
    {"minecraft:netherite_chestplate", 1, 1, 4, 1, kChest},
    {"minecraft:diamond_chestplate", 1, 1, 7, 1, kChest},
    {"minecraft:netherite_leggings", 1, 1, 4, 1, kLegs},
    {"minecraft:diamond_leggings", 1, 1, 7, 1, kLegs},
    {"minecraft:netherite_boots", 1, 1, 4, 1, kBoots},
    {"minecraft:diamond_boots", 1, 1, 7, 1, kBoots},
    {"minecraft:elytra", 1, 1, 4, 1, kLasting},
    {"minecraft:enchanted_book", 1, 1, 6, 1, kMendingBook},
    {"minecraft:enchanted_book", 1, 1, 4, 1, kSharpnessBook},
    {"minecraft:enchanted_book", 1, 1, 4, 1, kProtectionBook},
    {"minecraft:enchanted_book", 1, 1, 4, 1, kFortuneBook},
    {"minecraft:totem_of_undying", 1, 1, 7, 2, {}},
    {"minecraft:enchanted_golden_apple", 1, 2, 5, 2, {}},
    {"minecraft:golden_apple", 2, 8, 8, 3, {}},
    {"minecraft:netherite_ingot", 1, 3, 5, 2, {}},
    {"minecraft:netherite_upgrade_smithing_template", 1, 2, 4, 2, {}},
    {"minecraft:diamond", 4, 16, 8, 3, {}},
    {"minecraft:nether_star", 1, 1, 2, 1, {}},
    {"minecraft:heart_of_the_sea", 1, 1, 2, 1, {}},
    {"minecraft:echo_shard", 2, 8, 2, 2, {}},
    {"minecraft:ender_pearl", 8, 16, 6, 3, {}},
    {"minecraft:experience_bottle", 16, 48, 7, 3, {}},
    {"minecraft:wind_charge", 16, 32, 3, 3, {}},
    {"minecraft:firework_rocket", 32, 64, 3, 3, {}},
};

} // namespace

std::span<const Treasure> treasures() { return kTreasures; }

Prize drawPrize(Random& random) {
    int all = 0;
    for (const auto& t : kTreasures) all += t.weight;
    int at = between(random, 1, all);
    Prize prize;
    for (const auto& t : kTreasures) {
        prize.treasure = &t;
        if ((at -= t.weight) <= 0) break;
    }
    const Treasure& t = *prize.treasure;
    prize.count = between(random, t.low, t.high);
    for (const auto& e : t.enchants)
        if (e.sure || chance(random, 60))
            prize.enchantments.push_back({e.id, static_cast<std::uint8_t>(between(random, e.low, e.high))});
    return prize;
}

} // namespace livereroll
