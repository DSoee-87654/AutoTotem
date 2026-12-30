#include "engine/Engine.hpp"

#include <cstring>
#include <elf.h>
#include <link.h>
#include <sys/mman.h>
#include <unistd.h>

namespace livereroll::engine {
namespace {

struct Found {
    std::uintptr_t base{};
    std::string id;
    bool named{};
};

std::string readBuildId(const dl_phdr_info& info) {
    for (int i = 0; i < info.dlpi_phnum; ++i) {
        const auto& ph = info.dlpi_phdr[i];
        if (ph.p_type != PT_NOTE) continue;
        const auto* p = reinterpret_cast<const std::uint8_t*>(info.dlpi_addr + ph.p_vaddr);
        const auto* end = p + ph.p_memsz;
        while (p + 12 <= end) {
            std::uint32_t head[3];
            std::memcpy(head, p, sizeof head);
            const auto* name = p + 12;
            const auto* body = name + ((head[0] + 3) & ~3u);
            if (body + head[1] > end) break;
            if (head[2] == NT_GNU_BUILD_ID && head[0] == 4 && std::memcmp(name, "GNU", 4) == 0) {
                std::string id;
                for (std::uint32_t k = 0; k < head[1]; ++k) {
                    id += "0123456789abcdef"[body[k] >> 4];
                    id += "0123456789abcdef"[body[k] & 15];
                }
                return id;
            }
            p = body + ((head[1] + 3) & ~3u);
        }
    }
    return {};
}

int visitModule(dl_phdr_info* info, std::size_t, void* out) {
    const std::string_view name = info->dlpi_name ? info->dlpi_name : "";
    if (!name.ends_with("libminecraftpe.so")) return 0;
    auto& found = *static_cast<Found*>(out);
    found.base = info->dlpi_addr;
    found.id = readBuildId(*info);
    found.named = true;
    return 1;
}

int hex(char c) noexcept { return c <= '9' ? c - '0' : c - 'A' + 10; }

bool writePointer(std::uintptr_t where, void* value) {
    const auto page = static_cast<std::uintptr_t>(sysconf(_SC_PAGESIZE));
    const auto start = where & ~(page - 1);
    if (mprotect(reinterpret_cast<void*>(start), page, PROT_READ | PROT_WRITE) != 0) return false;
    __atomic_store_n(reinterpret_cast<void**>(where), value, __ATOMIC_RELEASE);
    mprotect(reinterpret_cast<void*>(start), page, PROT_READ);
    return true;
}

} // namespace

ItemSpace::~ItemSpace() { engine().function<void (*)(void*)>(Fn::ItemDtor)(bytes); }

PacketSpace::~PacketSpace() { virtualFunction<void>(this, 0)(this); }

bool matches(const std::uint8_t* code, std::string_view pattern, bool* hooked) noexcept {
    constexpr std::size_t kJump = 20;
    bool start = true, rest = true;
    std::size_t at = 0, checked = 0;
    for (std::size_t i = 0; i < pattern.size(); ++at) {
        if (pattern[i] == ' ') { ++i; --at; continue; }
        if (pattern[i] == '?') { ++i; continue; }
        const int byte = hex(pattern[i]) << 4 | hex(pattern[i + 1]);
        i += 2;
        if (at >= kJump) ++checked;
        if (code[at] != byte) (at < kJump ? start : rest) = false;
    }
    if (hooked) *hooked = !start && rest && checked >= 8;
    return rest && (start || (hooked && checked >= 8));
}

bool Engine::resolve(std::string& error) {
    if (mReady) return true;
    Found found;
    dl_iterate_phdr(visitModule, &found);
    if (!found.named) {
        error = "The game library is not loaded.";
        return false;
    }
    mBuildId = found.id;
    if (found.id != kBuildId) {
        error = "This Minecraft build is not supported yet. LiveReroll knows " + std::string(kGameVersion) +
                " for arm64; this game has build id " + (found.id.empty() ? "unknown" : found.id) + ".";
        return false;
    }
    for (const auto& f : kFunctions) {
        bool hooked = false;
        if (!matches(reinterpret_cast<const std::uint8_t*>(found.base + f.rva), f.pattern, &hooked)) {
            error = "Game code differs at " + std::string(f.name) + ".";
            return false;
        }
    }
    for (const auto& s : kSlots) {
        const auto held = *reinterpret_cast<const std::uintptr_t*>(found.base + s.rva);
        // Another mod may have replaced the entry already; it only has to be there.
        if (held == 0) {
            error = "Game table differs at " + std::string(s.name) + ".";
            return false;
        }
    }
    mBase = found.base;
    mReady = true;
    return true;
}

void* Engine::swapSlot(Slot s, void* replacement) const {
    const auto where = mBase + kSlots[static_cast<int>(s)].rva;
    void* const before = __atomic_load_n(reinterpret_cast<void**>(where), __ATOMIC_ACQUIRE);
    return writePointer(where, replacement) ? before : nullptr;
}

void Engine::restoreSlot(Slot s, void* mine, void* original) const {
    const auto where = mBase + kSlots[static_cast<int>(s)].rva;
    // If a mod loaded later sits on top, taking the entry back would remove that mod too.
    if (*reinterpret_cast<void**>(where) == mine) writePointer(where, original);
}

Engine& engine() {
    static Engine instance;
    return instance;
}

void* findTradeComponent(void* actor) noexcept {
    struct Node {
        std::uint64_t next;
        std::uint32_t id;
        void* storage;
    };
    static_assert(sizeof(Node) == 0x18 || sizeof(Node) == 0x20);
    void* const registry = at<void*>(actor, field::ActorRegistry);
    const auto entity = at<std::uint32_t>(actor, field::ActorEntity);
    if (!registry) return nullptr;
    auto* const buckets = at<std::uint64_t*>(registry, 0x38);
    auto* const bucketsEnd = at<std::uint64_t*>(registry, 0x40);
    auto* const nodes = at<std::byte*>(registry, 0x50);
    auto* const nodesEnd = at<std::byte*>(registry, 0x58);
    if (!buckets || buckets == bucketsEnd) return nullptr;
    const auto mask = static_cast<std::uint32_t>(bucketsEnd - buckets) - 1;
    void* storage = nullptr;
    for (std::uint64_t i = buckets[mask & kTradeComponent]; i != ~std::uint64_t{};) {
        std::byte* const node = nodes + (i << 5);
        if (node >= nodesEnd) return nullptr;
        if (at<std::uint32_t>(node, 8) == kTradeComponent) {
            storage = at<void*>(node, 0x10);
            break;
        }
        i = at<std::uint64_t>(node, 0);
    }
    if (!storage) return nullptr;
    auto** const pages = at<std::uint32_t**>(storage, 8);
    auto** const pagesEnd = at<std::uint32_t**>(storage, 0x10);
    const std::uint32_t page = entity >> 11 & 0x7f;
    if (page >= static_cast<std::size_t>(pagesEnd - pages) || !pages[page]) return nullptr;
    const std::uint32_t packed = pages[page][entity & 0x7ff];
    if ((packed ^ (entity & 0xfffc0000u)) > 0x3fffeu) return nullptr;
    const std::uint32_t index = packed & 0x3ffff;
    std::byte* const chunk = at<std::byte**>(storage, 0x50)[index >> 7];
    return chunk ? chunk + (index & 0x7f) * kTradeComponentSize : nullptr;
}

} // namespace livereroll::engine
