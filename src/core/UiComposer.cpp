#include "core/UiComposer.hpp"

#include <array>
#include <cstddef>
#include <initializer_list>
#include <utility>
#include <vector>

namespace livereroll {
namespace {

// Finds places in JSON text (with // and /* */ comments) without rewriting it.
class Json {
public:
    explicit Json(std::string_view text) : t(text) {}

    static constexpr std::size_t npos = std::string_view::npos;

    std::size_t skipSpace(std::size_t i) const {
        while (i < t.size()) {
            const char c = t[i];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                ++i;
            } else if (c == '/' && i + 1 < t.size() && t[i + 1] == '/') {
                while (i < t.size() && t[i] != '\n') ++i;
            } else if (c == '/' && i + 1 < t.size() && t[i + 1] == '*') {
                const auto end = t.find("*/", i + 2);
                if (end == npos) return t.size();
                i = end + 2;
            } else {
                break;
            }
        }
        return i;
    }

    // i at the opening quote; returns the position after the closing one.
    std::size_t skipString(std::size_t i) const {
        if (i >= t.size() || t[i] != '"') return npos;
        for (++i; i < t.size(); ++i) {
            if (t[i] == '\\') ++i;
            else if (t[i] == '"') return i + 1;
        }
        return npos;
    }

    std::size_t skipValue(std::size_t i, int depth = 0) const {
        i = skipSpace(i);
        if (i >= t.size() || depth > 128) return npos;
        if (t[i] == '"') return skipString(i);
        if (t[i] == '{' || t[i] == '[') {
            const bool object = t[i] == '{';
            const char close = object ? '}' : ']';
            i = skipSpace(i + 1);
            while (i < t.size() && t[i] != close) {
                if (object) {
                    i = skipString(i);
                    if (i == npos) return npos;
                    i = skipSpace(i);
                    if (i >= t.size() || t[i] != ':') return npos;
                    ++i;
                }
                i = skipValue(i, depth + 1);
                if (i == npos) return npos;
                i = skipSpace(i);
                if (i < t.size() && t[i] == ',') i = skipSpace(i + 1);
                else if (i >= t.size() || t[i] != close) return npos;
            }
            return i < t.size() ? i + 1 : npos;
        }
        const auto from = i;
        while (i < t.size() && t[i] != ',' && t[i] != '}' && t[i] != ']' && t[i] != ' ' &&
               t[i] != '\n' && t[i] != '\r' && t[i] != '\t' && t[i] != '/')
            ++i;
        return i == from ? npos : i;
    }

    // object at '{'. Calls visit(key, valuePosition) until it returns true.
    template <typename Visit> bool eachMember(std::size_t object, Visit&& visit) const {
        std::size_t i = skipSpace(object + 1);
        while (i < t.size() && t[i] == '"') {
            const auto keyEnd = skipString(i);
            if (keyEnd == npos) return false;
            const auto key = t.substr(i + 1, keyEnd - i - 2);
            i = skipSpace(keyEnd);
            if (i >= t.size() || t[i] != ':') return false;
            const auto value = skipSpace(i + 1);
            if (visit(key, value)) return true;
            i = skipValue(value);
            if (i == npos) return false;
            i = skipSpace(i);
            if (i >= t.size() || t[i] != ',') return false;
            i = skipSpace(i + 1);
        }
        return false;
    }

    template <typename Visit> bool eachItem(std::size_t array, Visit&& visit) const {
        std::size_t i = skipSpace(array + 1);
        while (i < t.size() && t[i] != ']') {
            if (visit(i)) return true;
            i = skipValue(i);
            if (i == npos) return false;
            i = skipSpace(i);
            if (i < t.size() && t[i] == ',') i = skipSpace(i + 1);
        }
        return false;
    }

    bool is(std::size_t i, char c) const { return i < t.size() && t[i] == c; }

    // "right_panel" matches "right_panel" and "right_panel@common.root_panel".
    static bool named(std::string_view key, std::string_view name) {
        return key == name || (key.size() > name.size() && key.starts_with(name) && key[name.size()] == '@');
    }

    std::size_t element(std::size_t object, std::string_view name) const {
        std::size_t found = npos;
        eachMember(object, [&](std::string_view key, std::size_t value) {
            if (named(key, name) && is(value, '{')) found = value;
            return found != npos;
        });
        return found;
    }

    std::size_t member(std::size_t object, std::string_view name) const {
        std::size_t found = npos;
        eachMember(object, [&](std::string_view key, std::size_t value) {
            if (key == name) found = value;
            return found != npos;
        });
        return found;
    }

    std::size_t child(std::size_t object, std::string_view name) const {
        const auto controls = member(object, "controls");
        if (controls == npos || !is(controls, '[')) return npos;
        std::size_t found = npos;
        eachItem(controls, [&](std::size_t item) {
            if (is(item, '{')) found = element(item, name);
            return found != npos;
        });
        return found;
    }

    // Visits every object below `value`, itself included. `key` is empty inside arrays.
    template <typename Visit> void eachObject(std::size_t value, std::string_view key, Visit&& visit, int depth = 0) const {
        if (depth > 64) return;
        if (is(value, '{')) {
            visit(key, value);
            eachMember(value, [&](std::string_view name, std::size_t inner) {
                eachObject(inner, name, visit, depth + 1);
                return false;
            });
        } else if (is(value, '[')) {
            eachItem(value, [&](std::size_t inner) {
                eachObject(inner, {}, visit, depth + 1);
                return false;
            });
        }
    }

    // The value of a string member without its quotes, or empty.
    std::string_view text(std::size_t object, std::string_view name) const {
        const auto value = member(object, name);
        if (value == npos || !is(value, '"')) return {};
        const auto end = skipString(value);
        return end == npos ? std::string_view{} : t.substr(value + 1, end - value - 2);
    }

    std::string_view t;
};

struct Layout {
    std::string_view file;
    std::string_view space;             // the namespace of the vanilla file
    std::string_view host;              // the panel with the offers; empty: the "?" button is replaced
    std::string_view anchor;
    int x, y, width, height;            // middle of the button from the anchor, in interface pixels
    std::string_view screen;            // the screen element, for the freely placed button
    std::string_view event;
};

// Positions are explained in docs/UI_PLACEMENT.md and checked by tests/layout_check.py.
constexpr Layout kLayouts[] = {
    {"enchanting_screen.json", "enchanting", "enchanting_panel_top_half", "left_middle",
     32, 29, 38, 10, "enchanting_screen", "button.livereroll_enchant"},
    {"enchanting_screen_pocket.json", "enchanting_pocket", "enchanting_book_panel", "right_middle",
     -14, 0, 24, 24, "", "button.livereroll_enchant"},
    {"trade_2_screen.json", "trade2", "", "", 0, 0, 0, 0, "trade_screen", "button.livereroll_trade"},
    {"trade_2_screen_pocket.json", "trade2_pocket", "", "", 0, 0, 0, 0, "", "button.livereroll_trade"},
};

const Layout* layoutFor(std::string_view path) noexcept {
    for (const auto& l : kLayouts) {
        if (!path.ends_with(l.file)) continue;
        const auto rest = path.substr(0, path.size() - l.file.size());
        if (rest == "ui/" || rest.ends_with("/ui/")) return &l;
    }
    return nullptr;
}

std::string number(int v) { return std::to_string(v); }

// The part both moving buttons share: a box of 40 x 40 pixels whose button takes a bound share of it, so
// the size slider keeps the button square on any layout.
// The binding is named after the size at 100 %, because one screen has several layouts.
std::string buttonIn(std::string_view space, int width, int height) {
    const auto percent = [](int size) { return number(size * 100 / kButtonBox) + "%"; };
    const auto share = [](int size) { return "0." + number(1000 + size * 1000 / kButtonBox).substr(1); };
    std::string s = R"("controls":[{"livereroll_button@)";
    s += space;
    s += R"(.livereroll_button":{"size":[")" + percent(width) + R"(",")" + percent(height) + R"("],)";
    if (width != height) {
        // A flat button: less empty rim, and the picture keeps its shape.
        s += R"("$button_content_size":["100% - 4px","100% - 2px"],"$button_content":")";
        s += space;
        s += R"(.livereroll_icon_flat",)";
    }
    s += R"("property_bag":{"#size_binding_x":)" + share(width) + R"(,"#size_binding_y":)" + share(height) + "},";
    s += R"("bindings":[{"binding_name":"#livereroll_enabled","binding_name_override":"#enabled"},)";
    s += R"({"binding_name":"#livereroll_size_)" + number(width) + R"(","binding_name_override":"#size_binding_x"},)";
    s += R"({"binding_name":"#livereroll_size_)" + number(height) + R"(","binding_name_override":"#size_binding_y"}]}}])";
    return s;
}

// A panel as large as its parent that bindings shift by shares of the parent's size.
std::string shifted(std::string_view name, std::string_view prefix, std::string_view visible, const std::string& inner) {
    std::string s = "\"";
    s += name;
    s += R"(":{"type":"panel","size":["100%","100%"],"layer":30,"anchor_from":"top_left","anchor_to":"top_left",)";
    s += R"("use_anchored_offset":true,"property_bag":{"#anchored_offset_value_x":0.0,"#anchored_offset_value_y":0.0},)";
    s += R"("bindings":[)";
    const auto binding = [&](std::string_view from, std::string_view suffix, std::string_view to, bool last) {
        s += R"({"binding_name":")";
        s += from;
        s += suffix;
        s += R"(","binding_name_override":")";
        s += to;
        s += last ? R"("}])" : R"("},)";
    };
    if (!visible.empty()) binding(visible, "", "#visible", false);
    binding(prefix, "x", "#anchored_offset_value_x", false);
    binding(prefix, "y", "#anchored_offset_value_y", true);
    s += "," + inner + "}";
    return s;
}

// Middle of the button at a fixed distance from a corner or edge of the panel it moves with.
std::string insideButton(std::string_view space, const Layout& l) {
    std::string place = R"("controls":[{"livereroll_place":{"type":"panel","size":[0,0],"anchor_from":")";
    place += l.anchor;
    place += R"(","anchor_to":")";
    place += l.anchor;
    place += R"(","offset":[)" + number(l.x) + "," + number(l.y) + R"(],"controls":[{"livereroll_box":{)";
    place += R"("type":"panel","size":[40,40],"anchor_from":"center","anchor_to":"center",)" + buttonIn(space, l.width, l.height);
    place += "}}]}}]";
    return shifted("livereroll_inside", "#livereroll_", "#livereroll_visible", place);
}

// Middle of the button at a share of the safe area, and the button inside its box pushed inwards
// near the edges, so it can touch them but never leaves the area.
std::string freeButton(std::string_view space) {
    std::string place = R"("controls":[{"livereroll_place":{"type":"panel","size":[40,40],"anchor_from":"top_left",)";
    place += R"("anchor_to":"center","controls":[{)";
    place += shifted("livereroll_inset", "#livereroll_free_inset_", "", buttonIn(space, kFreeButtonSize, kFreeButtonSize));
    place += "}]}}]";
    return shifted("livereroll_free", "#livereroll_free_", "#livereroll_free_visible", place);
}

// Uses the button and the refresh picture of the active packs, so a restyled interface restyles
// this button too.
std::string sharedElements(const Layout& l, std::string_view space) {
    std::string s;
    s += R"("livereroll_icon":{"type":"image","texture":"textures/ui/refresh","size":["100%","78%"],)";
    s += R"~("alpha":"$content_alpha","controls":[{"livereroll_tip@common.hover_text":{"ignored":"(not $hover_state)",)~";
    s += R"("bindings":[{"binding_name":"#livereroll_tip","binding_name_override":"#hover_text"}]}}]},)";
    if (l.width != l.height) { // the picture is 18 x 14; its width follows its height
        s += R"("livereroll_icon_flat@)";
        s += space;
        s += R"(.livereroll_icon":{"size":["128%y","100%"]},)";
    }
    s += R"("livereroll_button@common_buttons.light_content_button":{"$pressed_button_name":")";
    s += l.event;
    s += R"(","$button_content":")";
    s += space;
    s += R"(.livereroll_icon","$button_content_size":["100% - 4px","100% - 4px"],"$locked_alpha":0.4,)";
    s += R"("$button_tts_name":"Reroll"},)";
    return s;
}

struct Edit {
    std::size_t at;
    std::size_t remove;
    std::string insert;
};

void addMember(const Json& json, std::size_t object, const std::string& member, std::vector<Edit>& edits) {
    const bool empty = json.is(json.skipSpace(object + 1), '}');
    edits.push_back({object + 1, 0, member + (empty ? "" : ",")});
}

void replaceString(const Json& json, std::size_t value, std::string_view with, std::vector<Edit>& edits) {
    edits.push_back({value + 1, json.skipString(value) - value - 2, std::string(with)});
}

// The "?" button keeps its name, size and place in the pack's layout and becomes the reroll button.
bool replaceHelpButton(const Json& json, std::size_t root, std::string_view space, std::string_view event,
                       std::vector<Edit>& edits) {
    bool found = false;
    json.eachObject(root, {}, [&](std::string_view key, std::size_t object) {
        const auto at = key.find('@');
        if (at == std::string_view::npos || json.text(object, "$pressed_button_name") != "button.help") return;
        found = true;
        const auto base = static_cast<std::size_t>(key.data() - json.t.data()) + at + 1;
        edits.push_back({base, key.size() - at - 1, std::string(space) + ".livereroll_button"});
        replaceString(json, json.member(object, "$pressed_button_name"), event, edits);
        if (const auto content = json.member(object, "$button_content"); json.is(content, '"'))
            replaceString(json, content, std::string(space) + ".livereroll_icon", edits);
        const std::string mine = R"({"binding_name":"#livereroll_visible","binding_name_override":"#visible"},)"
                                 R"({"binding_name":"#livereroll_enabled","binding_name_override":"#enabled"})";
        if (const auto bindings = json.member(object, "bindings"); json.is(bindings, '[')) {
            const bool empty = json.is(json.skipSpace(bindings + 1), ']');
            edits.push_back({bindings + 1, 0, mine + (empty ? "" : ",")});
        } else {
            addMember(json, object, "\"bindings\":[" + mine + "]", edits);
        }
    });
    return found;
}

// The strange letters are a font. The text itself comes from the game (Hooks.cpp, enchantText).
bool makeReadable(const Json& json, std::size_t root, std::vector<Edit>& edits) {
    bool found = false;
    json.eachObject(root, {}, [&](std::string_view, std::size_t object) {
        if (json.text(object, "font_type") != "rune") return;
        found = true;
        replaceString(json, json.member(object, "font_type"), "default", edits);
        if (json.text(object, "text") != "#runes") return;
        // Room for two lines with several enchantments; a pack's own scale stays.
        if (json.member(object, "font_scale_factor") == Json::npos)
            addMember(json, object, R"("font_scale_factor":0.6)", edits);
        if (const auto offset = json.member(object, "offset"); json.is(offset, '[')) {
            const auto end = json.skipValue(offset);
            std::string plain;
            for (const char c : json.t.substr(offset, end - offset))
                if (c != ' ') plain += c;
            if (plain == "[18,4]") edits.push_back({offset, end - offset, "[18,2]"}); // Mojang's, a little higher
        }
    });
    return found;
}

} // namespace

bool isLayoutPath(std::string_view path) noexcept { return layoutFor(path) != nullptr; }

std::optional<std::string> composeLayout(std::string_view path, std::string_view text,
                                         ComposeReport* report) {
    const Layout* const l = layoutFor(path);
    if (!l || text.find("livereroll_") != std::string_view::npos) return std::nullopt;

    const Json json(text);
    std::size_t start = text.starts_with("\xEF\xBB\xBF") ? 3 : 0;
    const auto root = json.skipSpace(start);
    if (!json.is(root, '{')) return std::nullopt;

    std::string_view space = l->space;
    if (const auto ns = json.member(root, "namespace"); ns != Json::npos) {
        const auto end = json.skipString(ns);
        if (end == Json::npos) return std::nullopt;
        space = text.substr(ns + 1, end - ns - 2);
    }
    if (space != l->space) return std::nullopt; // the screen would never look here

    std::vector<Edit> edits;
    ComposeReport done;

    if (json.skipValue(root) == Json::npos) return std::nullopt; // damaged
    if (!l->host.empty()) {
        if (const auto host = json.element(root, l->host); host != Json::npos) {
            const auto controls = json.member(host, "controls");
            // Rows and grids hand out space to every child; an extra one would push the pack's own parts aside.
            const auto kind = json.text(host, "type");
            const bool arranges = kind == "stack_panel" || kind == "grid" || kind.starts_with("collection_");
            if (!arranges && json.is(controls, '[')) {
                const bool empty = json.is(json.skipSpace(controls + 1), ']');
                edits.push_back({controls + 1, 0, "{" + insideButton(space, *l) + (empty ? "}" : "},")});
                done.insideButton = true;
            }
        }
        done.readable = makeReadable(json, root, edits);
    } else {
        done.insideButton = replaceHelpButton(json, root, space, l->event, edits);
    }

    std::string overlay;
    if (!l->screen.empty()) {
        const auto screen = json.element(root, l->screen);
        if (screen != Json::npos) {
            const std::string mine = "\"" + std::string(space) + ".livereroll_overlay\"";
            std::string before = "common.stack_splitting_overlay";
            const auto extra = json.member(screen, "$additional_screen_content");
            if (extra != Json::npos) {
                const auto end = json.skipString(extra);
                if (end != Json::npos) {
                    before = std::string(text.substr(extra + 1, end - extra - 2));
                    edits.push_back({extra, end - extra, mine});
                    done.freeButton = true;
                }
            } else {
                const bool empty = json.is(json.skipSpace(screen + 1), '}');
                edits.push_back({screen + 1, 0, "\"$additional_screen_content\":" + mine + (empty ? "" : ",")});
                done.freeButton = true;
            }
            if (done.freeButton) {
                overlay = R"("livereroll_overlay":{"type":"panel","controls":[{"livereroll_before@)" + before +
                          R"(":{}},{)" +
                          freeButton(space) +
                          "}]},";
            }
        }
    }
    if (done.insideButton || done.freeButton) edits.push_back({root + 1, 0, sharedElements(*l, space) + overlay});
    else if (!done.readable) return std::nullopt;

    std::string out(text);
    // Apply from the end so earlier positions stay valid.
    for (std::size_t n = edits.size(); n > 0; --n) {
        std::size_t last = 0;
        for (std::size_t k = 1; k < edits.size(); ++k)
            if (edits[k].at > edits[last].at) last = k;
        out.replace(edits[last].at, edits[last].remove, edits[last].insert);
        edits.erase(edits.begin() + static_cast<std::ptrdiff_t>(last));
    }
    if (json.is(json.skipSpace(root + 1), '}')) return std::nullopt; // cannot happen: a host was found
    if (report) *report = done;
    return out;
}

} // namespace livereroll
