// Stands in for the parts of a running game that cannot exist in an emulator: a level, players, a
// villager and item types. Everything else in the test is the real game library and the mod's code.
#include <cstdint>
#include <array>
#include <cstring>
#include <link.h>
#include <memory>
#include <string>
#include <vector>

#include "core/Config.hpp"
#include "engine/Engine.hpp"
#include "game/Hooks.hpp"
#include "game/Status.hpp"
#include "mod/Menu.hpp"
#include "mod/Platform.hpp"

#define TEST extern "C" __attribute__((visibility("default")))

extern "C" int test_hook(void* target, void* replacement, void** original);
extern "C" void test_log(const char* text);

using namespace livereroll;
using namespace livereroll::engine;

namespace livereroll::platform {
bool hook(void* t, void* r, void** o) { return test_hook(t, r, o) == 0; }
void unhook(void*, void*) {}
void log(const std::string& text) { test_log(text.c_str()); }
} // namespace livereroll::platform

namespace {

constexpr std::uint32_t kUniqueIdComponent = 0x18f957af;
ConfigStore gConfig;

template <typename T> T game(std::uintptr_t rva) { return reinterpret_cast<T>(engine::engine().base() + rva); }

struct Node { std::uint64_t next; std::uint32_t id, pad; void* storage; std::uint64_t more; };

struct Storage {
    alignas(8) std::byte raw[0x60]{};
    std::vector<std::uint32_t> page = std::vector<std::uint32_t>(2048, 0xffffffffu);
    std::uint32_t* pages[1]{page.data()};
    std::vector<std::byte> chunk;
    std::byte* chunks[1]{};
    explicit Storage(std::size_t stride) : chunk(128 * stride), chunks{chunk.data()} {
        at<void*>(raw, 0x08) = pages;
        at<void*>(raw, 0x10) = pages + 1;
        at<void*>(raw, 0x50) = chunks;
    }
};

struct DataItem {
    void** table;
    std::uint32_t pad{};
    std::int32_t value{};
};
std::uint32_t dataType(void*) { return 2; }
void* gDataTable[8] = {nullptr, nullptr, nullptr, reinterpret_cast<void*>(dataType)};

struct Side; // the server's or the client's copy of the world

struct FakeActor {
    alignas(16) std::byte raw[0x1400]{};
};

struct ControlBlock { // what std::shared_ptr expects behind an object that is never destroyed
    void** table;
    std::int64_t owners{1000}, watchers{1000};
};
void nothing(void*) {}
void* gControlTable[8] = {reinterpret_cast<void*>(nothing), reinterpret_cast<void*>(nothing),
                          reinterpret_cast<void*>(nothing), reinterpret_cast<void*>(nothing),
                          reinterpret_cast<void*>(nothing)};

struct Side {
    bool client;
    void* levelTable[0x240]{};
    void** level{levelTable};
    std::uint64_t buckets[1]{0};
    Storage ids{8}, trades{kTradeComponentSize};
    Node nodes[2];
    alignas(8) std::byte registry[0x60]{};
    FakeActor player, villager;
    std::vector<DataItem*> data = std::vector<DataItem*>(144);
    std::vector<DataItem*>* dataRef{&data};
    void* playerTable[0x240]{};
    alignas(16) std::byte model[0x200]{};
    ControlBlock control{gControlTable};

    explicit Side(bool isClient);
    std::byte* component() { return trades.chunk.data(); }
};
Side* gServer = nullptr;
Side* gClient = nullptr;

int gOpenedNew = -1, gScreenNew = -1; // which window the server and the screen were told to open
int gLevels = 0;      // experience levels of the fake player
bool gCreative = false;
int gPackets = 0, gReopened = 0, gCharged = 0, gOptionPackets = 0;
bool gDeliver = true;
// What the fake trade table answers next.
std::vector<int> gTiers;
int gSell = 100, gFailRefresh = 0, gRefreshes = 0, gRepeat = 0, gAsk = 1;
int gSameTable = 0; // on: the librarian's own table always gives the same offers
int gEnchants[8][2]{}, gEnchantCount = 0; // of the item built last

struct FakeItem { int id; };
struct Counter { FakeItem* item; std::int32_t weak{1}, strong{1}; };

Counter* counterFor(int id) {
    static Counter known[4096]{};
    static FakeItem items[4096]{};
    if (id <= 0 || id >= 4096) return nullptr;
    if (!known[id].item) {
        items[id].id = id;
        known[id] = {&items[id], 1000000, 1000000};
    }
    return &known[id];
}
int idOf(std::byte* stack) {
    auto* const c = at<Counter*>(stack, field::ItemCounter);
    return c && c->item ? c->item->id : 0;
}
void setItem(std::byte* stack, int id) {
    at<Counter*>(stack, field::ItemCounter) = counterFor(id);
    at<std::uint8_t>(stack, 0x22) = 1;
}

void* fetchEntity(void* level, std::int64_t id, bool) {
    Side* const s = level == &gServer->level ? gServer : gClient;
    return id == 555 ? static_cast<void*>(s->villager.raw) : nullptr;
}
void* itself(void* object) { return object; }
bool levelIsClient(void* level) { return level == &gClient->level; }

void sendPacket(void*, void* packet) {
    ++gPackets;
    if (!gDeliver) return;
    // The client's packet handler (0x9ee7d30) does exactly these two things.
    game<void (*)(void*, void*)>(0xf5b4674)(gClient->villager.raw, packet);
    auto* const open = reinterpret_cast<void (*)(void*, void*, bool)>(
        *reinterpret_cast<void**>(engine::engine().base() + kSlots[static_cast<int>(Slot::OpenTrading)].rva));
    open(gClient->player.raw, static_cast<std::byte*>(packet) + 0x58, true);
}

Side::Side(bool isClient) : client(isClient) {
    const auto fill = [](void** table) {
        for (int i = 0; i < 0x240; ++i) table[i] = reinterpret_cast<void*>(nothing);
    };
    fill(levelTable);
    fill(playerTable);
    levelTable[slot::LevelFetchEntity] = reinterpret_cast<void*>(fetchEntity);
    levelTable[0x9f0 / 8 < 0x240 ? 0x9f0 / 8 : 0] = reinterpret_cast<void*>(levelIsClient);
    levelTable[0x158 / 8] = reinterpret_cast<void*>(itself);
    playerTable[slot::PlayerSendPacket] = reinterpret_cast<void*>(sendPacket);
    nodes[0] = {1, kUniqueIdComponent, 0, ids.raw, 0};
    nodes[1] = {~0ull, kTradeComponent, 0, trades.raw, 0};
    at<void*>(registry, 0x38) = buckets;
    at<void*>(registry, 0x40) = buckets + 1;
    at<void*>(registry, 0x50) = nodes;
    at<void*>(registry, 0x58) = nodes + 2;
    // Entity 1 is the player, entity 2 the villager; both of generation 0.
    ids.page[1] = 1;
    ids.page[2] = 2;
    at<std::int64_t>(ids.chunk.data(), 1 * 8) = 777;
    at<std::int64_t>(ids.chunk.data(), 2 * 8) = 555;
    trades.page[2] = 0;
    for (auto [actor, entity] : {std::pair{&player, 1u}, std::pair{&villager, 2u}}) {
        at<void*>(actor->raw, field::ActorRegistry) = registry;
        at<std::uint32_t>(actor->raw, field::ActorEntity) = entity;
        at<void*>(actor->raw, field::ActorLevel) = &level;
        at<void*>(actor->raw, 0x1e0) = &level; // the same as a weak pointer
        at<void*>(actor->raw, 0x1e8) = &control;
        at<void*>(actor->raw, field::ActorSyncedData) = dataRef;
    }
    at<void*>(player.raw, 0) = playerTable;
    for (std::uint16_t id : {kDataTier, std::uint16_t{102}, kDataExperience})
        data[id] = new DataItem{gDataTable};
    data[102]->value = 4;
    at<void*>(component(), field::ComponentOwner) = villager.raw;
    at<std::int64_t>(component(), 0) = 777;
    new (component() + 0x28) std::string("Librarian");
    new (component() + field::ComponentTable) std::string("trading/economy_trades/librarian_trades.json");
    new (component() + 0x80) std::string();
}

void openModel(Side& s, Table table) {
    std::memset(s.model, 0, sizeof s.model);
    at<std::uintptr_t>(s.model, 0) = engine::engine().base() + kTables[static_cast<int>(table)];
    at<void*>(s.model, field::ModelPlayer) = s.player.raw;
    at<std::int8_t>(s.model, field::ModelContainerId) = 5;
    if (table == Table::TradeModelTable) at<std::int64_t>(s.model, field::TradeTrader) = 555;
    at<void*>(s.player.raw, 0x590) = s.model;
    at<void*>(s.player.raw, 0x598) = &s.control;
}

std::int32_t gNetId = 1000;

} // namespace

// ------------------------------------------------- functions the emulator puts in place of the game's

// _generateTrades: the real one needs trade tables and item types. This one keeps its contract: a new
// list made with the game's own constructors, network ids from the game's own counter.
TEST bool fake_generateTrades(std::byte* component) {
    if (at<void*>(component, field::ComponentOffers)) return true; // a list that exists stays, as in the game
    ++gRefreshes;
    if (gFailRefresh == 1) return false;
    if (gFailRefresh == 2) throw 1;
    void* const list = ::operator new(0x38);
    game<void (*)(void*)>(0xfcf9a80)(list);
    const auto tiers = gFailRefresh == 3 ? std::vector<int>(gTiers.begin(), gTiers.end() - 1) : gTiers;
    auto* const rows = static_cast<std::byte*>(::operator new(tiers.size() * field::RecipeStride));
    std::memset(rows, 0, tiers.size() * field::RecipeStride);
    for (std::size_t i = 0; i < tiers.size(); ++i) {
        auto* const r = rows + i * field::RecipeStride;
        for (std::size_t part : {std::size_t{0}, field::RecipeBuyB, field::RecipeSell})
            game<void (*)(void*)>(0x100085dc)(r + part);
        setItem(r, gAsk);
        setItem(r + field::RecipeBuyB, 2);
        const bool own = at<std::string>(component, field::ComponentTable).find("librarian") != std::string::npos;
        setItem(r + field::RecipeSell, gRepeat > 0 ? gRepeat : gSameTable && own ? 50 + static_cast<int>(i) : gSell++);
        at<std::int32_t>(r, field::RecipeTier) = tiers[i];
        at<std::int32_t>(r, 0x188) = 12;
        at<std::int32_t>(r, field::RecipeCountA) = 9;
        at<std::int32_t>(r, field::RecipeNetId) = gNetId++;
    }
    at<void*>(list, 0x08) = rows;
    at<void*>(list, 0x10) = at<void*>(list, 0x18) = rows + tiers.size() * field::RecipeStride;
    at<void*>(component, field::ComponentOffers) = list;
    at<std::string>(component, 0x80) = at<std::string>(component, field::ComponentTable);
    return true;
}

// recalculateOptions: options that follow from the seed, then the packet to the client.
TEST void fake_recalculate(std::byte* model) {
    auto* const player = at<std::byte*>(model, field::ModelPlayer);
    const auto seed = game<std::int32_t (*)(void*)>(0xfc3c298)(player);
    for (Side* s : {gServer, gClient}) {
        if (auto* const old = at<std::byte*>(s->model, field::EnchantOptions))
            for (int i = 0; i < 3; ++i) {
                ::operator delete(at<void*>(old, i * field::EnchantOptionStride + 0x08 + 8));
                at<std::string>(old, i * field::EnchantOptionStride + 0x58).~basic_string();
            }
        ::operator delete(at<void*>(s->model, field::EnchantOptions));
        auto* const rows = static_cast<std::byte*>(::operator new(3 * field::EnchantOptionStride));
        std::memset(rows, 0, 3 * field::EnchantOptionStride);
        for (int i = 0; i < 3; ++i) {
            at<std::int32_t>(rows, i * field::EnchantOptionStride) = gFailRefresh ? -1 : 5 + i;
            at<std::uint32_t>(rows, i * field::EnchantOptionStride + field::EnchantOptionNetId) =
                static_cast<std::uint32_t>(seed) * 31u + static_cast<std::uint32_t>(i);
        }
        for (int i = 0; i < 3; ++i) { // row 0 has one enchantment, row 1 two, row 2 none
            auto* const row = rows + i * field::EnchantOptionStride;
            new (row + 0x58) std::string("ancient berate " + std::to_string(i));
            if (i == 2) continue;
            auto* const list = static_cast<std::int32_t*>(::operator new(static_cast<std::size_t>(i + 1) * 8));
            for (int k = 0; k <= i; ++k) {
                list[k * 2] = 9 + k * 8; // sharpness, unbreaking
                list[k * 2 + 1] = 1 + (seed + i) % 3;
            }
            at<void*>(row, 0x08 + 8) = list; // first of the three lists behind the slot number
            at<void*>(row, 0x08 + 16) = list + (i + 1) * 2;
            at<void*>(row, 0x08 + 24) = list + (i + 1) * 2;
        }
        at<void*>(s->model, field::EnchantOptions) = rows;
        at<void*>(s->model, field::EnchantOptions + 8) = rows + 3 * field::EnchantOptionStride;
    }
    ++gOptionPackets;
}

struct TagRef {
    void* tag;
    TagRef(void* t) : tag(t) {}
    ~TagRef() { if (tag) virtualFunction<void>(tag, 1)(tag); }
};
// Item stacks are written as their number only; the tag itself is the game's.
TEST TagRef fake_saveItem(std::byte* stack, void*) {
    void* const tag = ::operator new(0x20);
    game<void (*)(void*)>(0x11b51f54)(tag);
    const std::string key = "id";
    game<void* (*)(void*, const std::string&, int)>(0x11b537a4)(tag, key, idOf(stack));
    return tag;
}
int nameNumber(const std::string& name) {
    static std::vector<std::string> names;
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return 3000 + static_cast<int>(i);
    names.push_back(name);
    return 2999 + static_cast<int>(names.size());
}
struct FakeStack {
    FakeStack(void* tag) {
        std::memset(raw, 0, sizeof raw);
        game<void (*)(void*)>(0x100085dc)(raw);
        const auto& name = game<const std::string& (*)(void*, const char*, std::size_t)>(0x11b54b18)(tag, "Name", 4);
        if (name.empty()) {
            setItem(raw, game<int (*)(void*, const char*, std::size_t)>(0x11b54824)(tag, "id", 2));
            return;
        }
        // An item described by the mod, read back with the game's own functions.
        const auto get = game<void* (*)(void*, const char*, std::size_t)>(0x11b542d8);
        const auto number = game<std::int16_t (*)(void*, const char*, std::size_t)>(0x11b546a4);
        setItem(raw, nameNumber(name));
        gEnchantCount = 0;
        void* const data = get(tag, "tag", 3);
        void* const list = data ? get(data, "ench", 4) : nullptr;
        if (!list) return;
        const auto entries = at<std::array<void**, 2>>(list, 0x08);
        for (void** e = entries[0]; e != entries[1]; ++e, ++gEnchantCount) {
            gEnchants[gEnchantCount][0] = number(*e, "id", 2);
            gEnchants[gEnchantCount][1] = number(*e, "lvl", 3);
        }
    }
    ~FakeStack() {}
    alignas(16) std::byte raw[0x80];
};
TEST FakeStack fake_loadItem(void* tag) { return FakeStack(tag); }
TEST void fake_setCount(std::byte* stack, int count) { at<std::uint8_t>(stack, 0x22) = static_cast<std::uint8_t>(count); }
TEST std::string fake_itemName(FakeItem* item) { return item->id == 900 ? "gems:ruby" : "minecraft:stick"; }
TEST void fake_serverOpen(void*, void*, bool newWindow) { gOpenedNew = newWindow ? 1 : 0; }
TEST void fake_assignItem(std::byte* to, std::byte* from) {
    at<Counter*>(to, field::ItemCounter) = at<Counter*>(from, field::ItemCounter);
    at<std::uint8_t>(to, 0x22) = at<std::uint8_t>(from, 0x22);
}
TEST void fake_copyItem(std::byte* to, std::byte* from) {
    game<void (*)(void*)>(0x100085dc)(to);
    fake_assignItem(to, from);
}
TEST void fake_destroyItem(std::byte*) {}
TEST bool fake_isNull(std::byte* stack) { return idOf(stack) == 0; }
TEST int fake_playerLevel(void*) { return gLevels; }
TEST void fake_charge(void*, int levels) { gLevels -= gCreative ? 0 : levels; gCharged += levels; }
TEST bool fake_isFree(void*) { return gCreative; }
TEST bool fake_yes(void*) { return true; }
TEST std::uint32_t fake_tick(void*) { return 0; }
TEST void fake_nothing(void*) {}
TEST void fake_openTrading(void*, void*, bool newWindow) { ++gReopened; gScreenNew = newWindow ? 1 : 0; }
// ItemEnchants::getEnchantNames without the game's translations.
TEST std::vector<std::string> fake_enchantNames(std::byte* enchants) {
    std::vector<std::string> out;
    for (int slot = 0; slot < 3; ++slot) {
        auto* const list = at<std::int32_t*>(enchants, 8 + slot * 0x18);
        auto* const end = at<std::int32_t*>(enchants, 16 + slot * 0x18);
        for (auto* p = list; p != end; p += 2)
            out.push_back((p[0] == 9 ? "Sharpness " : "Unbreaking ") + std::string(static_cast<std::size_t>(p[1]), 'I'));
    }
    return out;
}
// The title asks the game for the level, as the real one does (0x9bc6d38).
TEST std::string fake_title(Callable* c) {
    void* const manager = at<void*>(reinterpret_cast<void*>(c->capture[0]), field::ScreenManager);
    return "Librarian - " + std::to_string(game<int (*)(void*)>(0xfa960f8)(manager));
}
TEST void fake_setTier(std::byte* component, unsigned tier) {
    auto* const actor = at<std::byte*>(component, field::ComponentOwner);
    (*at<std::vector<DataItem*>*>(actor, field::ActorSyncedData))[kDataTier]->value = static_cast<int>(tier);
}

// ------------------------------------------------- called by the test

TEST std::byte* t_offer(int client, int row);

TEST const char* t_install() {
    static std::string error;
    if (engine::engine().resolve(error)) {
        gServer = new Side(false);
        gClient = new Side(true);
        installHooks(gConfig, "ms", error);
    }
    setHooksActive(error.empty());
    return error.c_str();
}
TEST void t_set(const char* key, const char* value) { gConfig.set(key, value); }
TEST void t_same(int on, int ask) { gSameTable = on; gAsk = ask; }
TEST int t_field(int client, int row, int offset) { return at<int>(t_offer(client, row), static_cast<std::size_t>(offset)); }
TEST int t_part(int client, int row, int offset) { return idOf(t_offer(client, row) + offset); }
TEST int t_amount(int client, int row, int offset) { return at<std::uint8_t>(t_offer(client, row) + offset, 0x22); }
TEST int t_rows(int client) {
    auto* const list = at<std::byte*>((client ? gClient : gServer)->component(), field::ComponentOffers);
    return static_cast<int>((at<std::byte*>(list, 16) - at<std::byte*>(list, 8)) / static_cast<std::ptrdiff_t>(field::RecipeStride));
}
TEST void t_tiers(int count0, int count1, int count2) {
    gTiers.assign(static_cast<std::size_t>(count0), 0);
    gTiers.insert(gTiers.end(), static_cast<std::size_t>(count1), 1);
    gTiers.insert(gTiers.end(), static_cast<std::size_t>(count2), 2);
}
TEST int t_enchant(int i, int part) { return i < gEnchantCount ? gEnchants[i][part] : -1; }
TEST const char* t_tables() {
    static std::string text;
    text = at<std::string>(gServer->component(), field::ComponentTable) + "|" + at<std::string>(gServer->component(), 0x80);
    return text.c_str();
}
// Opens a trader whose definition asks for the old window: 10 * server + screen, each 1 for the new one.
TEST int t_openOld(int trader) {
    const std::int64_t id = trader;
    const auto open = [&](Slot s, void* player) {
        reinterpret_cast<void (*)(void*, const std::int64_t*, bool)>(
            *reinterpret_cast<void**>(engine::engine().base() + kSlots[static_cast<int>(s)].rva))(player, &id, false);
    };
    open(Slot::ServerOpenA, gServer->player.raw);
    open(Slot::OpenTrading, gClient->player.raw);
    return gOpenedNew * 10 + gScreenNew;
}
TEST int t_level(void* manager) { return game<int (*)(void*)>(0xfa960f8)(manager); }
TEST const char* t_title(void* screen) {
    static std::string text;
    Callable c;
    c.capture[0] = reinterpret_cast<std::uint64_t>(screen);
    text = reinterpret_cast<std::string (*)(Callable*)>(
        *reinterpret_cast<void**>(engine::engine().base() + kSlots[static_cast<int>(Slot::TradeTitle)].rva))(&c);
    return text.c_str();
}
TEST int t_tierShown(void* screen, int tier) {
    Callable c;
    c.capture[0] = reinterpret_cast<std::uint64_t>(screen);
    return reinterpret_cast<bool (*)(Callable*, const std::int32_t*)>(
        *reinterpret_cast<void**>(engine::engine().base() + kSlots[static_cast<int>(Slot::TierShown)].rva))(&c, &tier);
}
// The game's own getter of #is_tier_unlocked.
TEST int t_tierOpen(void* screen, int tier) {
    Callable c;
    c.capture[0] = reinterpret_cast<std::uint64_t>(screen);
    return game<bool (*)(Callable*, const std::int32_t*)>(0x9bc7bc0)(&c, &tier);
}
TEST const char* t_enchantText(void* screen, int row) {
    static std::string text;
    Callable c;
    c.capture[0] = reinterpret_cast<std::uint64_t>(screen);
    text = reinterpret_cast<std::string (*)(Callable*, const std::int32_t*)>(
        *reinterpret_cast<void**>(engine::engine().base() + kSlots[static_cast<int>(Slot::EnchantText)].rva))(&c, &row);
    return text.c_str();
}
TEST void t_active(int on) { setHooksActive(on != 0); }
TEST const char* t_status() {
    static std::string text;
    text = describeStatus(gConfig.get());
    return text.c_str();
}
TEST const char* t_menu() {
    static std::string text;
    text = menuSchema(gConfig.get(), describeStatus(gConfig.get()));
    return text.c_str();
}
TEST void t_openTrading(int count0, int count1, int count2) {
    openModel(*gServer, Table::TradeModelTable);
    openModel(*gClient, Table::TradeModelTable);
    gTiers.clear();
    for (int i = 0; i < count0; ++i) gTiers.push_back(0);
    for (int i = 0; i < count1; ++i) gTiers.push_back(1);
    for (int i = 0; i < count2; ++i) gTiers.push_back(2);
    if (void* old = at<void*>(gServer->component(), field::ComponentOffers)) virtualFunction<void>(old, 1)(old);
    at<void*>(gServer->component(), field::ComponentOffers) = nullptr;
    fake_generateTrades(gServer->component());
    gRefreshes = 0;
    // First opening: the client gets the list the normal way.
    const auto packet = game<PacketSpace (*)(void*, std::int8_t)>(0xf5b49c4)(gServer->villager.raw, 5);
    game<void (*)(void*, const void*)>(0xf5b4674)(gClient->villager.raw, &packet);
}
TEST void t_openEnchanting(int seed) {
    openModel(*gServer, Table::EnchantModelTable);
    openModel(*gClient, Table::EnchantModelTable);
    game<void (*)(void*, int)>(0xfc3c2a0)(gServer->player.raw, seed);
    fake_recalculate(gServer->model);
    gOptionPackets = 0;
}
TEST int t_seed() { return game<int (*)(void*)>(0xfc3c298)(gServer->player.raw); }
TEST void t_closeServer() { at<void*>(gServer->player.raw, 0x590) = nullptr; at<void*>(gServer->player.raw, 0x598) = nullptr; }
TEST std::byte* t_offer(int client, int row) {
    auto* const list = at<std::byte*>((client ? gClient : gServer)->component(), field::ComponentOffers);
    auto* const begin = at<std::byte*>(list, 8);
    auto* const end = at<std::byte*>(list, 16);
    auto* const r = begin + row * static_cast<std::ptrdiff_t>(field::RecipeStride);
    return r < end ? r : nullptr;
}
TEST int t_sells(int client, int row) { auto* r = t_offer(client, row); return r ? idOf(r + field::RecipeSell) : -1; }
TEST int t_netId(int client, int row) { return at<int>(t_offer(client, row), field::RecipeNetId); }
TEST void t_use(int row, int uses, int demand) {
    at<int>(t_offer(0, row), field::RecipeUses) = uses;
    at<int>(t_offer(0, row), field::RecipeDemand) = demand;
    at<int>(t_offer(1, row), field::RecipeUses) = uses;
    at<int>(t_offer(1, row), field::RecipeDemand) = demand;
}
TEST int t_uses(int client, int row) { return at<int>(t_offer(client, row), field::RecipeUses); }
TEST void t_villager(int tier, int experience, int wandering) {
    for (Side* s : {gServer, gClient}) {
        s->data[kDataTier]->value = tier;
        s->data[kDataExperience]->value = experience;
        at<std::string>(s->component(), field::ComponentTable) =
            wandering ? "trading/economy_trades/wandering_trader_trades.json"
                      : "trading/economy_trades/librarian_trades.json";
    }
}
TEST int t_tier(int client) { return (client ? gClient : gServer)->data[kDataTier]->value; }
TEST int t_experience() { return gServer->data[kDataExperience]->value; }
TEST void t_table(int failure, int repeat) { gFailRefresh = failure; gRepeat = repeat; }
TEST void t_player(int levels, int creative) { gLevels = levels; gCreative = creative != 0; gCharged = 0; }
TEST void t_deliver(int on) { gDeliver = on != 0; }
TEST int t_count(int what) {
    const int all[] = {gPackets, gReopened, gCharged, gOptionPackets, gRefreshes, gLevels};
    return all[what];
}
TEST void* t_serverPlayer() { return gServer->player.raw; }
TEST void* t_client(int what) {
    void* const all[] = {gClient->model, &gClient->control, gClient->player.raw};
    return all[what];
}
TEST int t_selected() { return at<int>(gClient->model, field::TradeSelected); }
TEST void t_select(int row) { at<int>(gClient->model, field::TradeSelected) = row; }
// The game's table entries, called as the game would.
TEST std::uint32_t t_callSlot(int slotIndex, void* object) {
    return (*reinterpret_cast<std::uint32_t (**)(void*)>(engine::engine().base() + kSlots[slotIndex].rva))(object);
}

// The emulator has no dynamic linker to ask; run.py fills this table with the loaded libraries.
TEST dl_phdr_info test_modules[4] = {};
TEST int dl_iterate_phdr(int (*visit)(dl_phdr_info*, std::size_t, void*), void* data) {
    for (auto& m : test_modules)
        if (m.dlpi_phdr)
            if (const int r = visit(&m, sizeof m, data)) return r;
    return 0;
}

TEST void t_openAgain() {
    const std::int64_t trader = 555;
    reinterpret_cast<void (*)(void*, const std::int64_t*, bool)>(*reinterpret_cast<void**>(
        engine::engine().base() + kSlots[static_cast<int>(Slot::OpenTrading)].rva))(gClient->player.raw, &trader, true);
}
