// Host tests for everything that needs no game.
#include <cstdio>
#include <utility>
#include <set>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <vector>

#include "core/Config.hpp"
#include "core/Hash.hpp"
#include "core/Rules.hpp"
#include "core/Session.hpp"
#include "core/Texts.hpp"
#include "core/Treasure.hpp"
#include "engine/Engine.hpp"

using namespace livereroll;

static int gChecks = 0, gFailed = 0;
#define CHECK(x) (++gChecks, (x) ? void() : (++gFailed, void(std::printf("line %d: %s\n", __LINE__, #x))))

static void rules() {
    const RerollRules strict{true}, loose{false};
    const auto offer = [](int tier, int uses = 0, int demand = 0) { return OfferView{tier, uses, demand, 1, 0, 2, 3, false}; };
    // Fresh novice: everything may change.
    CHECK(canReroll(offer(0), {0, 0}, strict));
    CHECK(canReroll(offer(4), {0, 0}, strict));
    // A used offer only changes when nothing is to be kept.
    CHECK(!canReroll(offer(0, 1), {0, 0}, strict));
    CHECK(canReroll(offer(0, 1), {0, 0}, loose));
    CHECK(!canReroll(offer(0, 0, 3), {0, 0}, strict)); // restocked after use: demand remains
    // Villager with experience: reached levels are locked, later ones are not.
    CHECK(!canReroll(offer(0), {1, 12}, strict));
    CHECK(!canReroll(offer(1), {1, 12}, strict));
    CHECK(canReroll(offer(2), {1, 12}, strict));
    CHECK(canReroll(offer(0), {1, 12}, loose));
    // Master villager: nothing is left.
    std::vector<OfferView> all{offer(0), offer(1), offer(2), offer(3), offer(4)};
    CHECK(countRerollable(all, {4, 300}, strict) == 0);
    CHECK(countRerollable(all, {0, 0}, strict) == 5);
    // Wandering trader: one tier, never any experience.
    std::vector<OfferView> trader{offer(0), offer(0, 2), offer(0)};
    CHECK(countRerollable(trader, {0, 0}, strict) == 2);

    CHECK(sameShape(all, all));
    CHECK(!sameShape(all, trader));
    CHECK(!sameShape({}, {}));
    auto shifted = all;
    shifted[1].tier = 0;
    CHECK(!sameShape(all, shifted));

    CHECK(countRerollable(all, {4, 300}, loose) == 5); // level 1 to 5

    // Tables that give another number of offers: kept ones find a row of their level.
    const std::vector<bool> keepTwo{true, false, false, false, true};
    CHECK((placeKept(all, {offer(0), offer(0), offer(4)}, keepTwo) == std::vector<std::ptrdiff_t>{0, -1, 4}));
    CHECK((placeKept(all, {offer(3), offer(4), offer(0)}, keepTwo) == std::vector<std::ptrdiff_t>{-1, 4, 0}));
    CHECK(placeKept(all, {offer(0), offer(1)}, keepTwo).empty());
    CHECK((placeKept(all, {offer(7)}, std::vector<bool>(5)) == std::vector<std::ptrdiff_t>{-1}));

    std::vector<OfferView> before{offer(0, 1), offer(0)}, after{offer(0), offer(0)};
    before[1].sell = 9;
    after[0].sell = 8;
    CHECK(!mergeIsClean(before, after, {true, false})); // row 1 would repeat the kept row 0
    after[1].sell = 7;
    CHECK(mergeIsClean(before, after, {true, false}));
    after[1].sell = 2;
    after[1].sellHasData = true; // an enchanted book is never "the same"
    CHECK(mergeIsClean(before, after, {true, false}));
}

static void config() {
    Config c;
    CHECK(fromJson(toJson(c), c) && c == Config{});
    CHECK(applySetting(c, "enchanting.size", "999") && c.at(Screen::Enchanting).size == 250);
    CHECK(applySetting(c, "enchanting.nudge_x", "-0.03") && c.at(Screen::Enchanting).nudgeX == -3);
    CHECK(settingValue(c, "enchanting.nudge_x") == "-0.03" && settingValue(c, "enchanting.place_x") == "9.20");
    CHECK(applySetting(c, "enchanting.nudge_y", "0.069999695") && c.at(Screen::Enchanting).nudgeY == 7);
    CHECK(applySetting(c, "enchanting.nudge_y", "-4.7683716E-7") && c.at(Screen::Enchanting).nudgeY == 0);
    CHECK(applySetting(c, "trading.place_y", "99") && c.at(Screen::Trading).placeY == 1000);
    for (const char* bad : {"", "nan", "inf", "0x1p3", "1,5", "1.5 ", "--1"})
        CHECK(!applySetting(c, "trading.place_y", bad) && c.at(Screen::Trading).placeY == 1000);
    CHECK(!applySetting(c, "trading.nudge_x", "1")); // the trading button stays in the "?" place
    Config old;
    CHECK(fromJson(R"({"enchanting.move_x": 10, "trading.move_x": -20, "trading.move_y": 0, "trading.size": 120})", old));
    CHECK(old.at(Screen::Enchanting).nudgeX == 0 && old.at(Screen::Trading).placeX == 520);
    CHECK(old.at(Screen::Trading).size == 120); // only the enchanting button has a new usual place
    CHECK(fromJson(R"({"enchanting.nudge_y": 1.25, "enchanting.size": 150, "preserve_locked": true})", old));
    CHECK(old.at(Screen::Enchanting).nudgeY == 0 && old.at(Screen::Enchanting).size == 100 && !old.keepTrades);
    CHECK(fromJson(R"({"layout": 2, "enchanting.nudge_y": 1.25, "enchanting.size": 150})", old));
    CHECK(old.at(Screen::Enchanting).nudgeY == 125 && old.at(Screen::Enchanting).size == 150);
    CHECK(fromJson(R"({"enchanting.placement": "free", "enchanting.size": 150, "trading.move_x": -20})", old));
    CHECK(old.at(Screen::Enchanting).size == 150 && !applySetting(old, "layout", "1"));
    CHECK(applySetting(old, "luck", "101") && old.luck == 100);
    CHECK(old.at(Screen::Trading).placeY == 500 && old.at(Screen::Trading).nudgeX == 0);
    CHECK(applySetting(c, "trading.placement", "free") && c.at(Screen::Trading).placement == Placement::Free);
    CHECK(!applySetting(c, "trading.placement", "sideways"));
    CHECK(!applySetting(c, "trading.cost", "two"));
    CHECK(!applySetting(c, "trading.cost", "1x"));
    CHECK(!applySetting(c, "nothing", "true"));
    CHECK(applySetting(c, "keep_trades", "true") && c.keepTrades);
    CHECK(applySetting(c, "hotkey", "46") && c.hotkey == 46);
    Config back;
    CHECK(fromJson(toJson(c), back) && back == c);
    for (const char* bad : {"", "{", "[1]", "{\"enabled\" true}", "{\"enabled\":true", "nonsense", "{\"a\":\"b"}) {
        Config same = c;
        CHECK(!fromJson(bad, same) && same == c);
    }
    CHECK(fromJson("{ \"enabled\": false, \"future\": 3, \"trading.cost\": -5 }", back) && !back.enabled &&
          back.at(Screen::Trading).cost == 0);

    const auto dir = std::filesystem::temp_directory_path() / "livereroll_test";
    std::filesystem::remove_all(dir);
    {
        ConfigStore store;
        store.open(dir / "config" / "config.json");
        CHECK(store.set("trading.size", "140"));
        CHECK(!store.set("trading.size", "140")); // nothing changed, nothing written
        CHECK(!store.set("trading.size", "wide"));
        store.set("trading.place_y", "9.01");
        store.set("trading.cost", "3");
        store.flush();
    }
    {
        ConfigStore store;
        store.open(dir / "config" / "config.json");
        CHECK(store.get().at(Screen::Trading).size == 140 && store.get().at(Screen::Trading).cost == 3);
        store.resetPlacement(Screen::Trading);
        CHECK(store.get().at(Screen::Trading).size == 100 && store.get().at(Screen::Trading).placeY == 500);
        CHECK(store.get().at(Screen::Trading).cost == 3);
    }
    std::ofstream(dir / "config" / "config.json") << "{ damaged";
    ConfigStore store;
    store.open(dir / "config" / "config.json");
    CHECK(store.get() == Config{});
    std::filesystem::remove_all(dir);
}

static void treasure() {
    std::set<std::string_view> seen;
    const std::pair<int, int> apart[] = {{16, 18}, {22, 26}, {33, 34}, {30, 31}, {39, 40}}; // never together
    for (const auto& t : treasures()) {
        CHECK(t.name.starts_with("minecraft:") && t.weight > 0 && t.maxUses > 0 && t.low > 0 && t.low <= t.high && t.high <= 64);
        CHECK(t.enchants.empty() || t.high == 1);
        std::set<int> ids;
        for (const auto& e : t.enchants) {
            CHECK(ids.insert(e.id).second && e.id < 42 && e.low > 0 && e.low <= e.high && e.high <= 5);
        }
        for (auto [a, b] : apart) CHECK(!(ids.contains(a) && ids.contains(b)));
    }
    Random random(7);
    for (int i = 0; i < 20000; ++i) {
        const auto p = drawPrize(random);
        seen.insert(p.treasure->name);
        std::size_t sure = 0;
        for (const auto& e : p.treasure->enchants) sure += e.sure ? 1 : 0;
        if (p.count < p.treasure->low || p.count > p.treasure->high || p.enchantments.size() < sure) CHECK(false);
    }
    std::set<std::string_view> all;
    for (const auto& t : treasures()) all.insert(t.name);
    CHECK(seen == all);
    int hits = 0;
    for (int i = 0; i < 20000; ++i) hits += chance(random, 10) ? 1 : 0;
    CHECK(hits > 1800 && hits < 2200 && !chance(random, 0) && chance(random, 100));

    NewWindow w;
    CHECK(!w.take(5, 0));
    w.chosen(5, 100);
    CHECK(!w.take(6, 110) && w.take(5, 120) && !w.take(5, 130)); // once, for that trader only
    w.chosen(5, 100);
    CHECK(!w.take(5, 6000));
}

static void session() {
    Authority a;
    int host = 0, guest = 0;
    CHECK(!a.allows(7, 0));      // no server in this process: a remote world
    a.playerTicked(&host, 7, 100);
    CHECK(a.allows(7, 150));
    CHECK(!a.allows(8, 150));    // the screen belongs to somebody else
    CHECK(!a.allows(7, 2101));   // the local world stopped, for example after joining a server
    a.playerTicked(&host, 7, 200);
    a.playerTicked(&guest, 9, 210);
    CHECK(!a.allows(7, 220) && a.playerCount(220) == 2); // hosted for friends
    CHECK(a.hosts(7, 220) && !a.hosts(8, 220) && !a.hosts(7, 9000));
    a.playerTicked(&host, 7, 2300);
    CHECK(a.allows(7, 2310));    // the guest left
    const auto world = a.world();
    a.playerTicked(&host, 7, 2350);
    CHECK(a.world() == world);
    a.playerTicked(&guest, 7, 9000);
    CHECK(a.world() == world + 1);

    RequestQueue q;
    const auto request = [](std::uint64_t window, std::int64_t at) {
        return Request{Screen::Trading, window, 1, 7, 55, at};
    };
    for (int i = 0; i < 8; ++i) CHECK(q.push(request(1, i)));
    CHECK(!q.push(request(1, 9)));                 // bounded
    CHECK(q.pop(7, 1, 10)->at == 0 && q.size() == 7); // one per call, oldest first
    q.cancelWindow(1);
    CHECK(q.size() == 0);
    q.push(request(2, 0));
    CHECK(!q.pop(7, 2, 10));                       // another world
    q.push(request(2, 0));
    CHECK(!q.pop(7, 1, 3001));                     // too old
    q.push(request(2, 0));
    CHECK(!q.pop(8, 1, 5));                        // another player
    CHECK(q.pop(7, 1, 6).has_value());             // whose turn did not drop the host's request

    ReopenGuard g;
    CHECK(!g.consume(55, 0));                      // a normal opening passes
    g.expect(55, 0);
    CHECK(!g.consume(56, 1));
    CHECK(g.consume(55, 1) && !g.consume(55, 2));  // once per list
    g.expect(55, 0);
    CHECK(!g.consume(55, 3001));                   // never swallows a later opening

    // Taps and ticks arrive on different threads.
    RequestQueue shared;
    Authority both;
    std::atomic<int> served{};
    std::atomic<bool> stop{};
    std::thread server([&] {
        while (!stop.load() || shared.size() != 0) {
            both.playerTicked(&host, 7, 1);
            if (shared.pop(7, 1, 2)) served.fetch_add(1);
        }
    });
    int sent = 0;
    for (int i = 0; i < 20000; ++i)
        if (both.allows(7, 1) && shared.push(request(3, 1))) ++sent;
    stop.store(true);
    server.join();
    CHECK(served.load() == sent && sent > 0);
}

static void texts() {
    CHECK(tooltipText(Screen::Enchanting, "en") == "Reroll Enchantments");
    CHECK(tooltipText(Screen::Trading, "xx") == "Reroll Trades");
    CHECK(tooltipText(Screen::Trading, "") == "Reroll Trades");
    CHECK(tooltipText(Screen::Trading, "ms") == "Rawak semula dagangan");
    CHECK(tooltipText(Screen::Trading, "zh-TW") != tooltipText(Screen::Trading, "zh"));
    CHECK(tooltipText(Screen::Trading, "pt-BR") == tooltipText(Screen::Trading, "pt"));
}

static void code() {
    using engine::matches;
    std::uint8_t bytes[32];
    for (int i = 0; i < 32; ++i) bytes[i] = static_cast<std::uint8_t>(i);
    std::string pattern;
    for (int i = 0; i < 32; ++i) {
        char t[4];
        std::snprintf(t, sizeof t, i ? " %02X" : "%02X", static_cast<unsigned>(i));
        pattern += i % 5 == 3 ? (i ? " ?" : "?") : t;
    }
    bool hooked = true;
    CHECK(matches(bytes, pattern, &hooked) && !hooked);
    bytes[3] = 99; // under a wildcard
    CHECK(matches(bytes, pattern));
    bytes[1] = 99; // another mod's jump
    CHECK(!matches(bytes, pattern));
    CHECK(matches(bytes, pattern, &hooked) && hooked);
    bytes[25] = 99; // other code
    CHECK(!matches(bytes, pattern, &hooked) && !hooked);

    // Component walk on a registry built by hand: 4 buckets, two nodes in one chain.
    using engine::kTradeComponent;
    std::uint64_t buckets[4] = {~0ull, ~0ull, ~0ull, ~0ull};
    struct alignas(8) Node { std::uint64_t next; std::uint32_t id, pad; void* storage; std::uint64_t more; };
    static_assert(sizeof(Node) == 32);
    std::vector<std::uint32_t> page(2048, 0xffffffffu);
    std::vector<std::byte> chunk(128 * engine::kTradeComponentSize);
    std::uint32_t* pages[2] = {nullptr, page.data()};
    std::byte* chunks[2] = {nullptr, chunk.data()};
    alignas(8) std::byte storage[0x60]{};
    engine::at<void*>(storage, 0x08) = pages;
    engine::at<void*>(storage, 0x10) = pages + 2;
    engine::at<void*>(storage, 0x50) = chunks;
    Node nodes[2] = {{1, kTradeComponent + 4, 0, nullptr, 0}, {~0ull, kTradeComponent, 0, storage, 0}};
    buckets[kTradeComponent & 3] = 0;
    alignas(8) std::byte registry[0x60]{};
    engine::at<void*>(registry, 0x38) = buckets;
    engine::at<void*>(registry, 0x40) = buckets + 4;
    engine::at<void*>(registry, 0x50) = nodes;
    engine::at<void*>(registry, 0x58) = nodes + 2;
    alignas(8) std::byte actor[0x20]{};
    engine::at<void*>(actor, 0x10) = registry;
    const std::uint32_t entity = 5u << 18 | (1u << 11) | 77u;
    engine::at<std::uint32_t>(actor, 0x18) = entity;
    CHECK(engine::findTradeComponent(actor) == nullptr);
    page[77] = 5u << 18 | 131u; // chunk 1, place 3
    CHECK(engine::findTradeComponent(actor) == chunk.data() + 3 * engine::kTradeComponentSize);
    page[77] = 6u << 18 | 131u; // an older entity with the same number
    CHECK(engine::findTradeComponent(actor) == nullptr);
    engine::at<std::uint32_t>(actor, 0x18) = 5u << 18 | (9u << 11);
    CHECK(engine::findTradeComponent(actor) == nullptr);
    buckets[kTradeComponent & 3] = ~0ull;
    CHECK(engine::findTradeComponent(actor) == nullptr);
}

// The file in the package holds exactly the defaults, in the form the mod writes itself.
void shippedConfig(const char* path) {
    std::ifstream in(path, std::ios::binary);
    const std::string body{std::istreambuf_iterator<char>(in), {}};
    CHECK(body == toJson(Config{}));
}

int main(int argc, char** argv) {
    if (argc > 1) shippedConfig(argv[1]);
    rules();
    config();
    treasure();
    session();
    texts();
    code();
    std::printf("unit: %d checks, %d failed\n", gChecks, gFailed);
    return gFailed != 0;
}
