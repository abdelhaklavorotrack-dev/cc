#include "nova/renderer/web_ui.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace nova::renderer {
namespace {

// ---- Tiny self-contained JSON value/parser (zero external dependencies) ----
struct JVal {
    enum class Type : u8 { Null, Bool, Number, String, Array, Object };
    Type type = Type::Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<JVal> arr;
    std::unordered_map<std::string, JVal> obj;

    const JVal* get(std::string_view k) const {
        if (type != Type::Object) return nullptr;
        auto it = obj.find(std::string(k));
        return it == obj.end() ? nullptr : &it->second;
    }
    std::string as_str(std::string_view def = {}) const { return type == Type::String ? str : std::string(def); }
    f32 as_f32(f32 def = 0.0f) const { return type == Type::Number ? static_cast<f32>(num) : def; }
    bool as_bool(bool def = false) const { return type == Type::Bool ? b : def; }
};

class JParser {
public:
    explicit JParser(std::string_view s) : s_(s) {}
    bool parse(JVal& out) {
        skip_ws();
        if (!parse_val(out)) return false;
        skip_ws();
        return true;
    }

private:
    std::string_view s_;
    usize i_ = 0;

    void skip_ws() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\t' || s_[i_] == '\r' || s_[i_] == '\n')) ++i_;
    }
    bool match(char c) {
        skip_ws();
        if (i_ < s_.size() && s_[i_] == c) { ++i_; return true; }
        return false;
    }
    bool parse_str(std::string& out) {
        skip_ws();
        if (i_ >= s_.size() || s_[i_] != '"') return false;
        ++i_;
        out.clear();
        while (i_ < s_.size()) {
            const char c = s_[i_++];
            if (c == '"') return true;
            if (c == '\\' && i_ < s_.size()) {
                const char e = s_[i_++];
                switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u':
                    if (i_ + 4 <= s_.size()) i_ += 4;
                    out.push_back('?');
                    break;
                default: out.push_back(e); break;
                }
            } else {
                out.push_back(c);
            }
        }
        return false;
    }
    bool parse_val(JVal& out) {
        skip_ws();
        if (i_ >= s_.size()) return false;
        const char c = s_[i_];
        if (c == '{') {
            ++i_;
            out = JVal{};
            out.type = JVal::Type::Object;
            if (match('}')) return true;
            while (true) {
                std::string k;
                if (!parse_str(k)) return false;
                if (!match(':')) return false;
                JVal v;
                if (!parse_val(v)) return false;
                out.obj.emplace(std::move(k), std::move(v));
                if (match('}')) return true;
                if (!match(',')) return false;
            }
        }
        if (c == '[') {
            ++i_;
            out = JVal{};
            out.type = JVal::Type::Array;
            if (match(']')) return true;
            while (true) {
                JVal v;
                if (!parse_val(v)) return false;
                out.arr.push_back(std::move(v));
                if (match(']')) return true;
                if (!match(',')) return false;
            }
        }
        if (c == '"') {
            out = JVal{};
            out.type = JVal::Type::String;
            return parse_str(out.str);
        }
        if (c == 't' && s_.substr(i_, 4) == "true") {
            i_ += 4;
            out = JVal{};
            out.type = JVal::Type::Bool;
            out.b = true;
            return true;
        }
        if (c == 'f' && s_.substr(i_, 5) == "false") {
            i_ += 5;
            out = JVal{};
            out.type = JVal::Type::Bool;
            out.b = false;
            return true;
        }
        if (c == 'n' && s_.substr(i_, 4) == "null") {
            i_ += 4;
            out = JVal{};
            out.type = JVal::Type::Null;
            return true;
        }
        const usize start = i_;
        if (s_[i_] == '-') ++i_;
        while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || s_[i_] == '.' ||
                                  s_[i_] == 'e' || s_[i_] == 'E' || s_[i_] == '+' || s_[i_] == '-')) {
            ++i_;
        }
        if (i_ == start) return false;
        const std::string tok(s_.substr(start, i_ - start));
        char* ep = nullptr;
        const double v = std::strtod(tok.c_str(), &ep);
        if (ep == tok.c_str()) return false;
        out = JVal{};
        out.type = JVal::Type::Number;
        out.num = v;
        return true;
    }
};

std::string json_escape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        if (c == '"' || c == '\\') out.push_back('\\');
        if (c == '\n') { out += "\\n"; continue; }
        if (c == '\r') { out += "\\r"; continue; }
        out.push_back(c);
    }
    return out;
}

WebUiRuntime::UvRect parse_uv(const JVal* v) {
    WebUiRuntime::UvRect r{};
    if (!v || v->type != JVal::Type::Array || v->arr.size() < 4) return r;
    r.u0 = v->arr[0].as_f32(0.0f);
    r.v0 = v->arr[1].as_f32(0.0f);
    r.u1 = v->arr[2].as_f32(0.0f);
    r.v1 = v->arr[3].as_f32(0.0f);
    return r;
}

math::Vec4 parse_vec4(const JVal* v, math::Vec4 def) {
    if (!v || v->type != JVal::Type::Array || v->arr.size() < 3) return def;
    return {v->arr[0].as_f32(def.x), v->arr[1].as_f32(def.y), v->arr[2].as_f32(def.z),
            v->arr.size() >= 4 ? v->arr[3].as_f32(def.w) : def.w};
}

WebUiRuntime::WidgetKind parse_kind(std::string_view s) {
    if (s == "button") return WebUiRuntime::WidgetKind::Button;
    if (s == "toggle") return WebUiRuntime::WidgetKind::Toggle;
    if (s == "slider") return WebUiRuntime::WidgetKind::Slider;
    if (s == "choice") return WebUiRuntime::WidgetKind::Choice;
    if (s == "keybind") return WebUiRuntime::WidgetKind::Keybind;
    if (s == "text") return WebUiRuntime::WidgetKind::Text;
    if (s == "bar") return WebUiRuntime::WidgetKind::Bar;
    if (s == "image" || s == "img") return WebUiRuntime::WidgetKind::Image;
    if (s == "notify" || s == "notify_feed" || s == "notifications") return WebUiRuntime::WidgetKind::NotifyFeed;
    if (s == "world" || s == "world_marker" || s == "marker") return WebUiRuntime::WidgetKind::WorldMarker;
    if (s == "input" || s == "text_input" || s == "textinput") return WebUiRuntime::WidgetKind::TextInput;
    if (s == "radial" || s == "radial_bar" || s == "radialbar") return WebUiRuntime::WidgetKind::RadialBar;
    if (s == "grid" || s == "list" || s == "scroll_list" || s == "inventory") return WebUiRuntime::WidgetKind::Grid;
    if (s == "viewport" || s == "minimap" || s == "render_target" || s == "viewport_tex") return WebUiRuntime::WidgetKind::ViewportTex;
    return WebUiRuntime::WidgetKind::Static;
}

WebUiRuntime::EnterAnim parse_enter_anim(std::string_view s) {
    if (s == "slide_left" || s == "slide-left") return WebUiRuntime::EnterAnim::SlideLeft;
    if (s == "slide_right" || s == "slide-right") return WebUiRuntime::EnterAnim::SlideRight;
    if (s == "slide_up" || s == "slide-up") return WebUiRuntime::EnterAnim::SlideUp;
    if (s == "pop" || s == "scale" || s == "zoom") return WebUiRuntime::EnterAnim::Pop;
    return WebUiRuntime::EnterAnim::Fade;
}

const char* enter_anim_name(WebUiRuntime::EnterAnim a) noexcept {
    switch (a) {
    case WebUiRuntime::EnterAnim::Fade: return "fade";
    case WebUiRuntime::EnterAnim::SlideLeft: return "slide_left";
    case WebUiRuntime::EnterAnim::SlideRight: return "slide_right";
    case WebUiRuntime::EnterAnim::SlideUp: return "slide_up";
    case WebUiRuntime::EnterAnim::Pop: return "pop";
    }
    return "fade";
}

struct KeyEntry {
    platform::Key key;
    const char* name;
};

constexpr KeyEntry kKeyTable[] = {
    {platform::Key::A, "A"}, {platform::Key::B, "B"}, {platform::Key::C, "C"}, {platform::Key::D, "D"},
    {platform::Key::E, "E"}, {platform::Key::F, "F"}, {platform::Key::G, "G"}, {platform::Key::H, "H"},
    {platform::Key::I, "I"}, {platform::Key::J, "J"}, {platform::Key::K, "K"}, {platform::Key::L, "L"},
    {platform::Key::M, "M"}, {platform::Key::N, "N"}, {platform::Key::O, "O"}, {platform::Key::P, "P"},
    {platform::Key::Q, "Q"}, {platform::Key::R, "R"}, {platform::Key::S, "S"}, {platform::Key::T, "T"},
    {platform::Key::U, "U"}, {platform::Key::V, "V"}, {platform::Key::W, "W"}, {platform::Key::X, "X"},
    {platform::Key::Y, "Y"}, {platform::Key::Z, "Z"},
    {platform::Key::Num0, "0"}, {platform::Key::Num1, "1"}, {platform::Key::Num2, "2"}, {platform::Key::Num3, "3"},
    {platform::Key::Num4, "4"}, {platform::Key::Num5, "5"}, {platform::Key::Num6, "6"}, {platform::Key::Num7, "7"},
    {platform::Key::Num8, "8"}, {platform::Key::Num9, "9"},
    {platform::Key::Space, "SPACE"}, {platform::Key::Enter, "ENTER"}, {platform::Key::Tab, "TAB"},
    {platform::Key::Backspace, "BACKSPACE"}, {platform::Key::Delete, "DEL"}, {platform::Key::Escape, "ESC"},
    {platform::Key::Left, "LEFT"}, {platform::Key::Right, "RIGHT"}, {platform::Key::Up, "UP"}, {platform::Key::Down, "DOWN"},
    {platform::Key::LeftShift, "LSHIFT"}, {platform::Key::RightShift, "RSHIFT"},
    {platform::Key::LeftCtrl, "LCTRL"}, {platform::Key::RightCtrl, "RCTRL"},
    {platform::Key::LeftAlt, "LALT"}, {platform::Key::RightAlt, "RALT"},
    {platform::Key::F1, "F1"}, {platform::Key::F2, "F2"}, {platform::Key::F3, "F3"}, {platform::Key::F4, "F4"},
    {platform::Key::F5, "F5"}, {platform::Key::F6, "F6"}, {platform::Key::F7, "F7"}, {platform::Key::F8, "F8"},
    {platform::Key::F9, "F9"}, {platform::Key::F10, "F10"}, {platform::Key::F11, "F11"}, {platform::Key::F12, "F12"},
};

} // namespace

std::string web_ui_key_name(platform::Key key) {
    for (const auto& e : kKeyTable) {
        if (e.key == key) return e.name;
    }
    return "NONE";
}

platform::Key web_ui_key_from_name(std::string_view name) noexcept {
    std::string up(name);
    for (char& c : up) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    for (const auto& e : kKeyTable) {
        if (up == e.name) return e.key;
    }
    return platform::Key::Unknown;
}

// ============================================================================
// WebUiBindings
// ============================================================================
void WebUiBindings::bind_bool(std::string id, std::function<bool()> get, std::function<void(bool)> set) {
    bools_[std::move(id)] = BoolBinding{std::move(get), std::move(set)};
}
void WebUiBindings::bind_float(std::string id, f32 min_val, f32 max_val, f32 step, std::string fmt,
                               std::function<f32()> get, std::function<void(f32)> set) {
    floats_[std::move(id)] = FloatBinding{std::move(get), std::move(set), min_val, max_val, step, std::move(fmt)};
}
void WebUiBindings::bind_choice(std::string id, std::vector<std::string> options,
                                std::function<int()> get, std::function<void(int)> set) {
    choices_[std::move(id)] = ChoiceBinding{std::move(options), std::move(get), std::move(set)};
}
void WebUiBindings::bind_key(std::string id, std::function<platform::Key()> get,
                             std::function<void(platform::Key)> set) {
    keys_[std::move(id)] = KeyBinding{std::move(get), std::move(set)};
}
void WebUiBindings::bind_string(std::string id, std::function<std::string()> get,
                                std::function<void(std::string_view)> set) {
    strings_[std::move(id)] = StringBinding{std::move(get), std::move(set)};
}
void WebUiBindings::bind_list(std::string id, std::function<std::vector<ListItem>()> get,
                              std::function<void(int, const ListItem&)> on_click,
                              std::function<void(int, int)> on_swap) {
    lists_[std::move(id)] = ListBinding{std::move(get), std::move(on_click), std::move(on_swap)};
}
void WebUiBindings::bind_texture(std::string id, std::function<rhi::TextureHandle()> get) {
    textures_[std::move(id)] = std::move(get);
}
void WebUiBindings::bind_text(std::string id, std::function<std::string()> get) {
    texts_[std::move(id)] = std::move(get);
}
void WebUiBindings::bind_image(std::string id, std::function<std::string()> get) {
    images_[std::move(id)] = std::move(get);
}
void WebUiBindings::bind_cmd(std::string id, std::function<void(std::string_view)> fn) {
    cmds_[std::move(id)] = std::move(fn);
}

const WebUiBindings::BoolBinding* WebUiBindings::find_bool(std::string_view id) const {
    auto it = bools_.find(std::string(id));
    return it == bools_.end() ? nullptr : &it->second;
}
const WebUiBindings::FloatBinding* WebUiBindings::find_float(std::string_view id) const {
    auto it = floats_.find(std::string(id));
    return it == floats_.end() ? nullptr : &it->second;
}
const WebUiBindings::ChoiceBinding* WebUiBindings::find_choice(std::string_view id) const {
    auto it = choices_.find(std::string(id));
    return it == choices_.end() ? nullptr : &it->second;
}
const WebUiBindings::KeyBinding* WebUiBindings::find_key(std::string_view id) const {
    auto it = keys_.find(std::string(id));
    return it == keys_.end() ? nullptr : &it->second;
}
const WebUiBindings::StringBinding* WebUiBindings::find_string(std::string_view id) const {
    auto it = strings_.find(std::string(id));
    return it == strings_.end() ? nullptr : &it->second;
}
const WebUiBindings::ListBinding* WebUiBindings::find_list(std::string_view id) const {
    auto it = lists_.find(std::string(id));
    return it == lists_.end() ? nullptr : &it->second;
}
rhi::TextureHandle WebUiBindings::eval_texture(std::string_view id) const {
    if (auto it = textures_.find(std::string(id)); it != textures_.end() && it->second) {
        return it->second();
    }
    if (texture_resolver) return texture_resolver(id);
    return {};
}
std::string WebUiBindings::eval_text(std::string_view id) const {
    auto it = texts_.find(std::string(id));
    if (it != texts_.end() && it->second) return it->second();
    if (const StringBinding* sb = find_string(id); sb && sb->get) return sb->get();
    std::string dyn;
    if (text_resolver && text_resolver(id, dyn)) return dyn;
    return {};
}
bool WebUiBindings::eval_string(std::string_view id, std::string& out) const {
    if (const StringBinding* sb = find_string(id); sb && sb->get) {
        out = sb->get();
        return true;
    }
    if (text_resolver && text_resolver(id, out)) return true;
    return false;
}
bool WebUiBindings::set_string(std::string_view id, std::string_view val) const {
    if (const StringBinding* sb = find_string(id); sb && sb->set) {
        sb->set(val);
        return true;
    }
    return string_setter && string_setter(id, val);
}
std::string WebUiBindings::eval_image(std::string_view id) const {
    auto it = images_.find(std::string(id));
    if (it != images_.end() && it->second) return it->second();
    std::string dyn;
    if (image_resolver && image_resolver(id, dyn)) return dyn;
    return {};
}
bool WebUiBindings::eval_value(std::string_view id, f32& out) const {
    if (const FloatBinding* fl = find_float(id); fl && fl->get) {
        out = fl->get();
        return true;
    }
    return value_resolver && value_resolver(id, out);
}
bool WebUiBindings::invoke_cmd(std::string_view full_cmd) const {
    if (full_cmd.empty()) return false;
    const usize sep = full_cmd.find(':');
    const std::string_view name = (sep == std::string_view::npos) ? full_cmd : full_cmd.substr(0, sep);
    const std::string_view arg = (sep == std::string_view::npos) ? std::string_view{} : full_cmd.substr(sep + 1);
    auto it = cmds_.find(std::string(name));
    if (it == cmds_.end() || !it->second) return false;
    it->second(arg);
    return true;
}

bool WebUiBindings::save_json(const std::string& path) const {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << "{\n  \"bools\": {";
    bool first = true;
    for (const auto& [k, b] : bools_) {
        if (!b.get) continue;
        f << (first ? "\n" : ",\n") << "    \"" << json_escape(k) << "\": " << (b.get() ? "true" : "false");
        first = false;
    }
    f << "\n  },\n  \"floats\": {";
    first = true;
    for (const auto& [k, fl] : floats_) {
        if (!fl.get) continue;
        f << (first ? "\n" : ",\n") << "    \"" << json_escape(k) << "\": " << fl.get();
        first = false;
    }
    f << "\n  },\n  \"choices\": {";
    first = true;
    for (const auto& [k, ch] : choices_) {
        if (!ch.get) continue;
        f << (first ? "\n" : ",\n") << "    \"" << json_escape(k) << "\": " << ch.get();
        first = false;
    }
    f << "\n  },\n  \"keys\": {";
    first = true;
    for (const auto& [k, kb] : keys_) {
        if (!kb.get) continue;
        f << (first ? "\n" : ",\n") << "    \"" << json_escape(k) << "\": \"" << web_ui_key_name(kb.get()) << "\"";
        first = false;
    }
    f << "\n  }\n}\n";
    return true;
}

bool WebUiBindings::load_json(const std::string& path) const {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string json_text = ss.str();
    JVal root;
    JParser p(json_text);
    if (!p.parse(root) || root.type != JVal::Type::Object) return false;

    if (const JVal* bo = root.get("bools"); bo && bo->type == JVal::Type::Object) {
        for (const auto& [k, v] : bo->obj) {
            if (auto* b = find_bool(k); b && b->set && v.type == JVal::Type::Bool) b->set(v.b);
        }
    }
    if (const JVal* fo = root.get("floats"); fo && fo->type == JVal::Type::Object) {
        for (const auto& [k, v] : fo->obj) {
            if (auto* fl = find_float(k); fl && fl->set && v.type == JVal::Type::Number) {
                fl->set(std::clamp(static_cast<f32>(v.num), fl->min_val, fl->max_val));
            }
        }
    }
    if (const JVal* co = root.get("choices"); co && co->type == JVal::Type::Object) {
        for (const auto& [k, v] : co->obj) {
            if (auto* ch = find_choice(k); ch && ch->set && v.type == JVal::Type::Number && !ch->options.empty()) {
                const int idx = std::clamp(static_cast<int>(std::lround(v.num)), 0, static_cast<int>(ch->options.size()) - 1);
                ch->set(idx);
            }
        }
    }
    if (const JVal* ko = root.get("keys"); ko && ko->type == JVal::Type::Object) {
        for (const auto& [k, v] : ko->obj) {
            if (auto* kb = find_key(k); kb && kb->set && v.type == JVal::Type::String) {
                const platform::Key key = web_ui_key_from_name(v.str);
                if (key != platform::Key::Unknown) kb->set(key);
            }
        }
    }
    return true;
}

// ============================================================================
// WebUiRuntime
// ============================================================================
void WebUiRuntime::shutdown(rhi::Device& device) {
    if (atlas_tex_.valid()) {
        device.destroy(atlas_tex_);
        atlas_tex_ = {};
    }
    for (auto& [k, ci] : image_cache_) {
        if (ci.tex.valid()) device.destroy(ci.tex);
    }
    image_cache_.clear();
    notifications_.clear();
    world_markers_.clear();
    device_ = nullptr;
    atlas_w_ = 0;
    atlas_h_ = 0;
    loaded_ = false;
    widgets_.clear();
}

void WebUiRuntime::set_visible(bool v) noexcept {
    visible_ = v;
    if (!v) {
        dragging_slider_idx_ = -1;
        rebind_widget_idx_ = -1;
        editing_input_idx_ = -1;
        drag_list_widget_idx_ = -1;
        drag_list_item_idx_ = -1;
        drag_list_moved_ = false;
    }
}

const char* WebUiRuntime::widget_kind_name(WidgetKind k) noexcept {
    switch (k) {
    case WidgetKind::Static: return "static";
    case WidgetKind::Button: return "button";
    case WidgetKind::Toggle: return "toggle";
    case WidgetKind::Slider: return "slider";
    case WidgetKind::Choice: return "choice";
    case WidgetKind::Keybind: return "keybind";
    case WidgetKind::Text: return "text";
    case WidgetKind::Bar: return "bar";
    case WidgetKind::Image: return "image";
    case WidgetKind::NotifyFeed: return "notify";
    case WidgetKind::WorldMarker: return "world";
    case WidgetKind::TextInput: return "input";
    case WidgetKind::RadialBar: return "radial";
    case WidgetKind::Grid: return "grid";
    case WidgetKind::ViewportTex: return "viewport";
    }
    return "static";
}

void WebUiRuntime::open_panel(std::string_view panel_name) {
    const std::string key(panel_name);
    // Exclusive secondary overlay panels (settings / controls / modal) close siblings automatically for clean UX!
    // (A HUD may show several panels at once, e.g. an interact hint and a mission banner.)
    if (key != "main" && !hud_mode) {
        for (auto& [pk, open] : panel_open_) {
            if (pk != "main" && pk != key) open = false;
        }
    }
    panel_open_[key] = true;
}

void WebUiRuntime::close_panel(std::string_view panel_name) {
    panel_open_[std::string(panel_name)] = false;
}

void WebUiRuntime::toggle_panel(std::string_view panel_name) {
    if (is_panel_open(panel_name)) close_panel(panel_name);
    else open_panel(panel_name);
}

void WebUiRuntime::reset_panels() {
    for (auto& [pk, open] : panel_open_) open = (pk == "main");
    for (auto& [pk, a] : panel_alpha_) a = (pk == "main") ? 1.0f : 0.0f;
}

void WebUiRuntime::push_notification(WorldNotification notif) {
    if (notif.channel.empty()) notif.channel = "toast";
    if (notif.duration_s < 0.25f) notif.duration_s = 0.25f;
    notif.age_s = 0.0f;
    notifications_.insert(notifications_.begin(), std::move(notif));
    if (notifications_.size() > 24u) {
        notifications_.resize(24u);
    }
}

void WebUiRuntime::push_notification(std::string title, std::string subtitle, std::string channel,
                                     f32 duration_s, std::string icon_path, math::Vec4 accent) {
    WorldNotification n{};
    n.channel = channel.empty() ? std::string("toast") : std::move(channel);
    n.title = std::move(title);
    n.subtitle = std::move(subtitle);
    n.icon_path = std::move(icon_path);
    n.accent = accent;
    n.duration_s = duration_s;
    push_notification(std::move(n));
}

void WebUiRuntime::clear_notifications(std::string_view channel) {
    if (channel.empty()) {
        notifications_.clear();
        return;
    }
    notifications_.erase(
        std::remove_if(notifications_.begin(), notifications_.end(),
                       [&](const WorldNotification& n) { return n.channel == channel; }),
        notifications_.end());
}

void WebUiRuntime::set_world_camera(const math::Mat4& view_proj, const math::Vec3& cam_pos) noexcept {
    world_view_proj_ = view_proj;
    world_cam_pos_ = cam_pos;
    has_world_camera_ = true;
}

void WebUiRuntime::set_minimap_state(const math::Vec3& player_pos, f32 player_yaw_rad,
                                     std::vector<WebUiBindings::MinimapBlip> blips) {
    minimap_player_pos_ = player_pos;
    minimap_player_yaw_ = player_yaw_rad;
    minimap_blips_ = std::move(blips);
}

void WebUiRuntime::submit_world_marker(WorldMarkerInstance marker) {
    if (marker.template_name.empty()) marker.template_name = "interact";
    if (!marker.id.empty()) {
        for (auto& existing : world_markers_) {
            if (existing.id == marker.id) {
                existing = std::move(marker);
                return;
            }
        }
    }
    world_markers_.push_back(std::move(marker));
}

bool WebUiRuntime::project_world_point(const math::Vec3& world_pos, f32 ox, f32 oy, f32 sw, f32 sh,
                                       math::Vec2& out_screen, bool clamp_to_edge) const noexcept {
    if (!has_world_camera_ || sw <= 1.0f || sh <= 1.0f) return false;
    const math::Vec4 clip = world_view_proj_ * math::Vec4{world_pos.x, world_pos.y, world_pos.z, 1.0f};
    const bool behind = (clip.w <= 0.001f);
    if (behind && !clamp_to_edge) return false;

    const f32 inv_w = 1.0f / std::max(std::abs(clip.w), 0.001f);
    f32 ndc_x = clip.x * inv_w;
    f32 ndc_y = clip.y * inv_w;
    if (behind) {
        ndc_x = -ndc_x;
        ndc_y = -ndc_y;
        const f32 m = std::max(std::abs(ndc_x), std::abs(ndc_y));
        if (m > 1e-4f) {
            ndc_x /= m;
            ndc_y /= m;
        } else {
            ndc_x = 0.0f;
            ndc_y = -1.0f;
        }
    }
    if (!clamp_to_edge && (ndc_x < -1.15f || ndc_x > 1.15f || ndc_y < -1.15f || ndc_y > 1.15f)) {
        return false;
    }
    if (clamp_to_edge) {
        ndc_x = std::clamp(ndc_x, -0.94f, 0.94f);
        ndc_y = std::clamp(ndc_y, -0.92f, 0.92f);
    }
    // Vulkan clip space: ndc_x [-1..1] left->right, ndc_y [-1..1] top->bottom (math::perspective flips Y)
    out_screen.x = ox + (ndc_x * 0.5f + 0.5f) * sw;
    out_screen.y = oy + (ndc_y * 0.5f + 0.5f) * sh;
    return true;
}

const WebUiRuntime::CachedImage* WebUiRuntime::resolve_dynamic_image(std::string_view raw_path) {
    if (raw_path.empty() || !device_) return nullptr;
    const std::string key(raw_path);
    if (auto it = image_cache_.find(key); it != image_cache_.end()) {
        return it->second.failed ? nullptr : &it->second;
    }
    std::filesystem::path p(key);
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) {
        if (!manifest_path.empty()) {
            const auto rel_m = std::filesystem::path(manifest_path).parent_path() / p;
            if (std::filesystem::exists(rel_m, ec)) p = rel_m;
        }
    }
    if (!std::filesystem::exists(p, ec) && !source_html_path.empty()) {
        const auto rel_h = std::filesystem::path(source_html_path).parent_path() / p;
        if (std::filesystem::exists(rel_h, ec)) p = rel_h;
    }

    CachedImage ci{};
    ImageData img{};
    if (!load_image_file(p.string(), img) || img.width == 0 || img.height == 0) {
        ci.failed = true;
        image_cache_.emplace(key, ci);
        return nullptr;
    }
    rhi::TextureDesc td{};
    td.width = img.width;
    td.height = img.height;
    td.format = rhi::Format::RGBA8_sRGB;
    td.render_target = false;
    td.initial_data = img.rgba.data();
    td.mipmaps = true;
    td.compression = rhi::TextureCompression::None;
    ci.tex = device_->create_texture(td);
    if (!ci.tex.valid()) {
        ci.failed = true;
        image_cache_.emplace(key, ci);
        return nullptr;
    }
    ci.width = img.width;
    ci.height = img.height;
    auto [ins_it, _] = image_cache_.emplace(key, ci);
    return &ins_it->second;
}

void WebUiRuntime::draw_fitted_image(UiOverlay& ui, const CachedImage& img, f32 x, f32 y, f32 w, f32 h,
                                     u8 fit_mode, f32 alpha) const {
    if (!img.tex.valid() || w <= 1.0f || h <= 1.0f || img.width == 0 || img.height == 0) return;
    const f32 iw = static_cast<f32>(img.width);
    const f32 ih = static_cast<f32>(img.height);
    const f32 iasp = iw / ih;
    const f32 rasp = w / h;
    const math::Vec4 tint{1.0f, 1.0f, 1.0f, alpha};
    if (fit_mode == 2u) {
        // Fill (stretch)
        ui.textured_rect(x, y, w, h, img.tex, tint);
    } else if (fit_mode == 1u) {
        // Cover (crop UVs cleanly to fill box without distortion)
        f32 u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;
        if (iasp > rasp) {
            const f32 keep = rasp / iasp;
            u0 = (1.0f - keep) * 0.5f;
            u1 = 1.0f - u0;
        } else {
            const f32 keep = iasp / rasp;
            v0 = (1.0f - keep) * 0.5f;
            v1 = 1.0f - v0;
        }
        ui.textured_rect_uv(x, y, w, h, img.tex, u0, v0, u1, v1, tint);
    } else {
        // Contain (letterbox cleanly centered inside box)
        f32 dw = w, dh = h;
        if (iasp > rasp) dh = w / iasp;
        else dw = h * iasp;
        ui.textured_rect(x + (w - dw) * 0.5f, y + (h - dh) * 0.5f, dw, dh, img.tex, tint);
    }
}

bool WebUiRuntime::is_panel_open(std::string_view panel_name) const {
    auto it = panel_open_.find(std::string(panel_name));
    return it != panel_open_.end() && it->second;
}

bool WebUiRuntime::has_panel(std::string_view panel_name) const {
    for (const Widget& w : widgets_) {
        if (w.panel == panel_name) return true;
    }
    return false;
}

bool WebUiRuntime::has_overlay_panel_open() const noexcept {
    for (const auto& [pk, open] : panel_open_) {
        if (pk != "main" && open) return true;
    }
    return false;
}

bool WebUiRuntime::load(rhi::Device& device, const std::string& manifest_json_path) {
    std::ifstream f(manifest_json_path, std::ios::binary);
    if (!f) {
        status_message = "Manifest not found: " + manifest_json_path;
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    const std::string json_text = ss.str();
    JVal root;
    JParser parser(json_text);
    if (!parser.parse(root) || root.type != JVal::Type::Object) {
        status_message = "Invalid .nui.json manifest";
        return false;
    }

    const std::filesystem::path mpath(manifest_json_path);
    const std::string atlas_rel = root.get("atlas") ? root.get("atlas")->as_str() : std::string{};
    const std::filesystem::path atlas_path =
        atlas_rel.empty() ? mpath.parent_path() / (mpath.stem().string() + ".png")
                          : (std::filesystem::path(atlas_rel).is_absolute() ? std::filesystem::path(atlas_rel)
                                                                            : (mpath.parent_path() / atlas_rel));

    ImageData img{};
    if (!load_image_file(atlas_path.string(), img) || img.width == 0 || img.height == 0) {
        status_message = "Failed to load UI atlas: " + atlas_path.string();
        return false;
    }

    rhi::TextureDesc td{};
    td.width = img.width;
    td.height = img.height;
    // Hardware sRGB decode before mipmap generation & trilinear filtering -> 100% accurate colors, ZERO washed-out text halos!
    td.format = rhi::Format::RGBA8_sRGB;
    td.render_target = false;
    td.initial_data = img.rgba.data();
    td.mipmaps = true;
    td.compression = rhi::TextureCompression::None;
    rhi::TextureHandle new_tex = device.create_texture(td);
    if (!new_tex.valid()) {
        status_message = "GPU texture upload failed for UI atlas";
        return false;
    }

    if (atlas_tex_.valid()) device.destroy(atlas_tex_);
    device_ = &device;
    atlas_tex_ = new_tex;
    atlas_w_ = img.width;
    atlas_h_ = img.height;
    atlas_rel_path_ = atlas_rel.empty() ? atlas_path.filename().string() : atlas_rel;
    manifest_path = manifest_json_path;
    if (const JVal* sh = root.get("source_html"); sh && sh->type == JVal::Type::String && !sh->str.empty()) {
        source_html_path = sh->str;
    }
    design_w_ = root.get("design_w") ? std::max(root.get("design_w")->as_f32(1920.0f), 320.0f) : 1920.0f;
    design_h_ = root.get("design_h") ? std::max(root.get("design_h")->as_f32(1080.0f), 200.0f) : 1080.0f;

    widgets_.clear();
    panel_open_.clear();
    panel_alpha_.clear();
    panel_open_["main"] = true;
    panel_alpha_["main"] = 1.0f;
    active_nav_id_.clear();
    focused_idx_ = -1;
    dragging_slider_idx_ = -1;
    rebind_widget_idx_ = -1;
    editing_input_idx_ = -1;
    edit_selected_idx_ = -1;
    edit_drag_mode_ = 0;
    edit_drag_undo_committed_ = false;
    edit_drag_pre_snap_.clear();
    layout_dirty_ = false;
    layout_undo_.clear();
    layout_redo_.clear();

    if (const JVal* warr = root.get("widgets"); warr && warr->type == JVal::Type::Array) {
        widgets_.reserve(warr->arr.size());
        for (const JVal& jw : warr->arr) {
            if (jw.type != JVal::Type::Object) continue;
            Widget w{};
            w.id = jw.get("id") ? jw.get("id")->as_str() : std::string{};
            w.panel = jw.get("panel") ? jw.get("panel")->as_str("main") : std::string("main");
            w.kind = jw.get("kind") ? parse_kind(jw.get("kind")->as_str("static")) : WidgetKind::Static;
            w.x = jw.get("x") ? jw.get("x")->as_f32(0.0f) : 0.0f;
            w.y = jw.get("y") ? jw.get("y")->as_f32(0.0f) : 0.0f;
            w.w = jw.get("w") ? jw.get("w")->as_f32(0.0f) : 0.0f;
            w.h = jw.get("h") ? jw.get("h")->as_f32(0.0f) : 0.0f;
            w.uv_normal = parse_uv(jw.get("uv_normal"));
            w.uv_hover = parse_uv(jw.get("uv_hover"));
            w.uv_active = parse_uv(jw.get("uv_active"));
            w.hover_dx = jw.get("hover_dx") ? jw.get("hover_dx")->as_f32(0.0f) : 0.0f;
            w.transition_s = jw.get("transition") ? std::clamp(jw.get("transition")->as_f32(0.22f), 0.04f, 1.5f) : 0.22f;
            w.font_size = jw.get("font_size") ? std::clamp(jw.get("font_size")->as_f32(15.0f), 8.0f, 96.0f) : 15.0f;
            w.color = parse_vec4(jw.get("color"), w.color);
            w.accent = parse_vec4(jw.get("accent"), w.accent);
            w.label = jw.get("label") ? jw.get("label")->as_str() : std::string{};
            w.cmd = jw.get("cmd") ? jw.get("cmd")->as_str() : std::string{};
            w.bind = jw.get("bind") ? jw.get("bind")->as_str() : std::string{};
            w.open_panel = jw.get("open") ? jw.get("open")->as_str() : std::string{};
            w.close_panel = jw.get("close") ? jw.get("close")->as_str() : std::string{};
            w.toggle_panel = jw.get("toggle") ? jw.get("toggle")->as_str() : std::string{};
            w.modal_title = jw.get("modal_title") ? jw.get("modal_title")->as_str() : std::string{};
            w.modal_text = jw.get("modal_text") ? jw.get("modal_text")->as_str() : std::string{};
            if (const JVal* mn = jw.get("min"); mn && mn->type == JVal::Type::Number) {
                w.min_val = mn->as_f32();
                w.has_range = true;
            }
            if (const JVal* mx = jw.get("max"); mx && mx->type == JVal::Type::Number) {
                w.max_val = mx->as_f32();
                w.has_range = true;
            }
            if (const JVal* st = jw.get("step"); st && st->type == JVal::Type::Number) {
                w.step = st->as_f32();
            }
            w.start_active = jw.get("active") ? jw.get("active")->as_bool(false) : false;
            w.is_backdrop = jw.get("backdrop") ? jw.get("backdrop")->as_bool(false) : false;
            w.align_center = jw.get("align_center") ? jw.get("align_center")->as_bool(false) : false;
            w.live_label = jw.get("live_label") ? jw.get("live_label")->as_bool(false) : false;
            w.label_x = jw.get("label_x") ? jw.get("label_x")->as_f32(0.0f) : 0.0f;
            w.hover_color = parse_vec4(jw.get("hover_color"), w.hover_color);
            w.anchor_x = jw.get("anchor_x") ? std::clamp(jw.get("anchor_x")->as_f32(0.5f), 0.0f, 1.0f) : 0.5f;
            w.anchor_y = jw.get("anchor_y") ? std::clamp(jw.get("anchor_y")->as_f32(0.5f), 0.0f, 1.0f) : 0.5f;
            w.fallback_path = jw.get("fallback") ? jw.get("fallback")->as_str() : std::string{};
            if (const JVal* ft = jw.get("fit"); ft && ft->type == JVal::Type::String) {
                if (ft->str == "cover") w.image_fit = 1u;
                else if (ft->str == "fill") w.image_fit = 2u;
                else w.image_fit = 0u;
            }
            if (const JVal* mi = jw.get("max_items"); mi && mi->type == JVal::Type::Number) {
                w.max_items = static_cast<u8>(std::clamp(static_cast<int>(std::lround(mi->num)), 1, 12));
            }
            if (const JVal* sk = jw.get("stack"); sk && sk->type == JVal::Type::String) {
                w.stack_up = (sk->str == "up");
            }
            if (const JVal* gp = jw.get("gap"); gp && gp->type == JVal::Type::Number) {
                w.item_gap = std::clamp(gp->as_f32(10.0f), 0.0f, 64.0f);
            }
            if (const JVal* ph = jw.get("placeholder"); ph && ph->type == JVal::Type::String) {
                w.placeholder = ph->str;
            }
            if (const JVal* ml = jw.get("max_length"); ml && ml->type == JVal::Type::Number) {
                w.max_length = static_cast<u16>(std::clamp(static_cast<int>(std::lround(ml->num)), 1, 512));
            }
            if (const JVal* rt = jw.get("thickness"); rt && rt->type == JVal::Type::Number) {
                w.ring_thickness = std::clamp(rt->as_f32(8.0f), 2.0f, 48.0f);
            }
            if (const JVal* sa = jw.get("start_deg"); sa && sa->type == JVal::Type::Number) {
                w.start_angle_deg = sa->as_f32(-90.0f);
            }
            if (const JVal* sv = jw.get("show_value"); sv && sv->type == JVal::Type::Bool) {
                w.show_value = sv->b;
            }
            if (const JVal* gc = jw.get("cols"); gc && gc->type == JVal::Type::Number) {
                w.grid_cols = static_cast<u8>(std::clamp(static_cast<int>(std::lround(gc->num)), 1, 12));
            }
            if (const JVal* ch = jw.get("cell_h"); ch && ch->type == JVal::Type::Number) {
                w.cell_h = std::clamp(ch->as_f32(68.0f), 24.0f, 240.0f);
            }
            if (const JVal* ds = jw.get("drag_swap"); ds && ds->type == JVal::Type::Bool) {
                w.allow_drag_swap = ds->b;
            }
            if (const JVal* mr = jw.get("range_m"); mr && mr->type == JVal::Type::Number) {
                w.minimap_range_m = std::clamp(mr->as_f32(45.0f), 5.0f, 500.0f);
            }
            if (const JVal* mc = jw.get("circular"); mc && mc->type == JVal::Type::Bool) {
                w.minimap_circular = mc->b;
            }
            if (const JVal* an = jw.get("anim"); an && an->type == JVal::Type::String) {
                w.enter_anim = parse_enter_anim(an->str);
            }
            if (w.start_active && active_nav_id_.empty()) {
                active_nav_id_ = w.id;
                w.active_t = 1.0f;
            }
            if (panel_open_.find(w.panel) == panel_open_.end()) {
                panel_open_[w.panel] = (w.panel == "main");
                panel_alpha_[w.panel] = (w.panel == "main") ? 1.0f : 0.0f;
            }
            widgets_.push_back(std::move(w));
        }
    }

    loaded_ = true;
    status_message = "Loaded HTML UI (" + std::to_string(widgets_.size()) + " widgets, " +
                     std::to_string(atlas_w_) + "x" + std::to_string(atlas_h_) + " atlas)";
    return true;
}

bool WebUiRuntime::save_manifest(const std::string& out_path) const {
    const std::string dst = out_path.empty() ? manifest_path : out_path;
    if (dst.empty()) return false;
    std::ofstream f(dst, std::ios::binary);
    if (!f) return false;

    auto write_uv = [&](const char* key, const UvRect& uv) {
        if (!uv.valid()) return;
        f << ",\n      \"" << key << "\": [" << uv.u0 << ", " << uv.v0 << ", " << uv.u1 << ", " << uv.v1 << "]";
    };
    auto write_v4 = [&](const char* key, const math::Vec4& c) {
        f << ",\n      \"" << key << "\": [" << c.x << ", " << c.y << ", " << c.z << ", " << c.w << "]";
    };
    auto write_str = [&](const char* key, const std::string& v) {
        if (v.empty()) return;
        f << ",\n      \"" << key << "\": \"" << json_escape(v) << "\"";
    };

    f << "{\n"
      << "  \"version\": 1,\n"
      << "  \"source_html\": \"" << json_escape(source_html_path) << "\",\n"
      << "  \"atlas\": \"" << json_escape(atlas_rel_path_) << "\",\n"
      << "  \"design_w\": " << design_w_ << ",\n"
      << "  \"design_h\": " << design_h_ << ",\n"
      << "  \"atlas_w\": " << atlas_w_ << ",\n"
      << "  \"atlas_h\": " << atlas_h_ << ",\n"
      << "  \"widgets\": [";

    for (usize i = 0; i < widgets_.size(); ++i) {
        const Widget& w = widgets_[i];
        f << (i == 0 ? "\n    {\n" : ",\n    {\n");
        f << "      \"id\": \"" << json_escape(w.id) << "\",\n"
          << "      \"panel\": \"" << json_escape(w.panel) << "\",\n"
          << "      \"kind\": \"" << widget_kind_name(w.kind) << "\",\n"
          << "      \"x\": " << std::round(w.x * 10.0f) / 10.0f << ",\n"
          << "      \"y\": " << std::round(w.y * 10.0f) / 10.0f << ",\n"
          << "      \"w\": " << std::round(w.w * 10.0f) / 10.0f << ",\n"
          << "      \"h\": " << std::round(w.h * 10.0f) / 10.0f << ",\n"
          << "      \"anchor_x\": " << w.anchor_x << ",\n"
          << "      \"anchor_y\": " << w.anchor_y;
        write_uv("uv_normal", w.uv_normal);
        write_uv("uv_hover", w.uv_hover);
        write_uv("uv_active", w.uv_active);
        if (std::abs(w.hover_dx) > 1e-4f) f << ",\n      \"hover_dx\": " << w.hover_dx;
        if (std::abs(w.transition_s - 0.22f) > 1e-4f) f << ",\n      \"transition\": " << w.transition_s;
        f << ",\n      \"font_size\": " << w.font_size;
        write_v4("color", w.color);
        write_v4("accent", w.accent);
        write_str("label", w.label);
        write_str("cmd", w.cmd);
        write_str("bind", w.bind);
        write_str("open", w.open_panel);
        write_str("close", w.close_panel);
        write_str("toggle", w.toggle_panel);
        write_str("modal_title", w.modal_title);
        write_str("modal_text", w.modal_text);
        if (w.has_range) {
            f << ",\n      \"min\": " << w.min_val << ",\n      \"max\": " << w.max_val;
        }
        if (w.step > 0.0f) f << ",\n      \"step\": " << w.step;
        if (w.start_active) f << ",\n      \"active\": true";
        if (w.is_backdrop) f << ",\n      \"backdrop\": true";
        if (w.align_center) f << ",\n      \"align_center\": true";
        if (w.live_label) {
            f << ",\n      \"live_label\": true,\n      \"label_x\": " << w.label_x;
            write_v4("hover_color", w.hover_color);
        }
        write_str("fallback", w.fallback_path);
        if (w.kind == WidgetKind::Image) {
            const char* ft = (w.image_fit == 1u) ? "cover" : ((w.image_fit == 2u) ? "fill" : "contain");
            f << ",\n      \"fit\": \"" << ft << "\"";
        }
        if (w.kind == WidgetKind::NotifyFeed) {
            f << ",\n      \"max_items\": " << static_cast<int>(w.max_items)
              << ",\n      \"stack\": \"" << (w.stack_up ? "up" : "down") << "\""
              << ",\n      \"gap\": " << w.item_gap;
        }
        if (w.kind == WidgetKind::TextInput) {
            write_str("placeholder", w.placeholder);
            f << ",\n      \"max_length\": " << static_cast<int>(w.max_length);
        }
        if (w.kind == WidgetKind::RadialBar) {
            f << ",\n      \"thickness\": " << w.ring_thickness
              << ",\n      \"start_deg\": " << w.start_angle_deg
              << ",\n      \"show_value\": " << (w.show_value ? "true" : "false");
        }
        if (w.kind == WidgetKind::Grid) {
            f << ",\n      \"cols\": " << static_cast<int>(w.grid_cols)
              << ",\n      \"cell_h\": " << w.cell_h
              << ",\n      \"gap\": " << w.item_gap
              << ",\n      \"drag_swap\": " << (w.allow_drag_swap ? "true" : "false");
        }
        if (w.kind == WidgetKind::ViewportTex) {
            f << ",\n      \"range_m\": " << w.minimap_range_m
              << ",\n      \"circular\": " << (w.minimap_circular ? "true" : "false");
        }
        if (w.enter_anim != EnterAnim::Fade) {
            f << ",\n      \"anim\": \"" << enter_anim_name(w.enter_anim) << "\"";
        }
        f << "\n    }";
    }
    f << "\n  ]\n}\n";
    if (!f.good()) return false;
    return true;
}

int WebUiRuntime::add_widget(Widget w) {
    push_layout_undo();
    if (w.panel.empty()) w.panel = "main";
    if (panel_open_.find(w.panel) == panel_open_.end()) {
        panel_open_[w.panel] = (w.panel == "main");
        panel_alpha_[w.panel] = (w.panel == "main") ? 1.0f : 0.0f;
    }
    const int idx = static_cast<int>(widgets_.size());
    widgets_.push_back(std::move(w));
    edit_selected_idx_ = idx;
    layout_dirty_ = true;
    return idx;
}

bool WebUiRuntime::remove_widget(int idx) {
    if (idx < 0 || idx >= static_cast<int>(widgets_.size())) return false;
    push_layout_undo();
    widgets_.erase(widgets_.begin() + idx);
    if (edit_selected_idx_ == idx) edit_selected_idx_ = -1;
    else if (edit_selected_idx_ > idx) --edit_selected_idx_;
    if (editing_input_idx_ == idx) editing_input_idx_ = -1;
    else if (editing_input_idx_ > idx) --editing_input_idx_;
    layout_dirty_ = true;
    return true;
}

void WebUiRuntime::push_layout_undo() {
    layout_undo_.push_back(widgets_);
    layout_redo_.clear();
    if (layout_undo_.size() > 64u) {
        layout_undo_.erase(layout_undo_.begin());
    }
}

bool WebUiRuntime::undo_layout_edit() {
    if (layout_undo_.empty()) return false;
    layout_redo_.push_back(widgets_);
    if (layout_redo_.size() > 64u) {
        layout_redo_.erase(layout_redo_.begin());
    }
    widgets_ = std::move(layout_undo_.back());
    layout_undo_.pop_back();
    if (edit_selected_idx_ >= static_cast<int>(widgets_.size())) {
        edit_selected_idx_ = -1;
    }
    edit_drag_mode_ = 0;
    edit_drag_undo_committed_ = false;
    layout_dirty_ = true;
    return true;
}

bool WebUiRuntime::redo_layout_edit() {
    if (layout_redo_.empty()) return false;
    layout_undo_.push_back(widgets_);
    if (layout_undo_.size() > 64u) {
        layout_undo_.erase(layout_undo_.begin());
    }
    widgets_ = std::move(layout_redo_.back());
    layout_redo_.pop_back();
    if (edit_selected_idx_ >= static_cast<int>(widgets_.size())) {
        edit_selected_idx_ = -1;
    }
    edit_drag_mode_ = 0;
    edit_drag_undo_committed_ = false;
    layout_dirty_ = true;
    return true;
}

void WebUiRuntime::trigger_pulse(std::string_view id_or_bind, f32 strength) {
    const f32 s = std::clamp(strength, 0.1f, 2.0f);
    for (Widget& w : widgets_) {
        if (id_or_bind == "*" || (!w.id.empty() && w.id == id_or_bind) || (!w.bind.empty() && w.bind == id_or_bind)) {
            w.pulse_t = std::max(w.pulse_t, s);
        }
    }
}

void WebUiRuntime::trigger_shake(std::string_view id_or_bind, f32 strength) {
    const f32 s = std::clamp(strength, 0.1f, 2.0f);
    for (Widget& w : widgets_) {
        if (id_or_bind == "*" || (!w.id.empty() && w.id == id_or_bind) || (!w.bind.empty() && w.bind == id_or_bind)) {
            w.shake_t = std::max(w.shake_t, s);
        }
    }
}

void WebUiRuntime::trigger_damage_flash(f32 strength) noexcept {
    damage_flash_ = std::max(damage_flash_, std::clamp(strength, 0.0f, 1.5f));
}

int WebUiRuntime::find_spatial_focus_neighbor(int current_idx, f32 dir_x, f32 dir_y,
                                              const std::vector<int>& candidates,
                                              u32 screen_w, u32 screen_h) const {
    if (candidates.empty()) return -1;
    const f32 len = std::sqrt(dir_x * dir_x + dir_y * dir_y);
    if (len < 1e-4f) return candidates.front();
    const f32 dx = dir_x / len;
    const f32 dy = dir_y / len;

    const bool has_region = region.z > 1.0f && region.w > 1.0f;
    const f32 ox = has_region ? region.x : 0.0f;
    const f32 oy = has_region ? region.y : 0.0f;
    const f32 sw = has_region ? region.z : static_cast<f32>(std::max(screen_w, 1u));
    const f32 sh = has_region ? region.w : static_cast<f32>(std::max(screen_h, 1u));
    const f32 sc = std::min(sw / design_w_, sh / design_h_);
    const f32 extra_w = sw - design_w_ * sc;
    const f32 extra_h = sh - design_h_ * sc;

    auto center_of = [&](int idx) -> math::Vec2 {
        const Widget& w = widgets_[static_cast<usize>(idx)];
        const f32 ax = ox + extra_w * w.anchor_x;
        const f32 ay = oy + extra_h * w.anchor_y;
        return {ax + (w.x + w.w * 0.5f) * sc, ay + (w.y + w.h * 0.5f) * sc};
    };

    const bool cur_valid = (current_idx >= 0 && current_idx < static_cast<int>(widgets_.size()) &&
                            std::find(candidates.begin(), candidates.end(), current_idx) != candidates.end());
    if (!cur_valid) {
        return candidates.front();
    }

    const math::Vec2 cur_c = center_of(current_idx);
    int best_cone = -1;
    f32 best_cone_score = 1.0e30f;
    int best_any = -1;
    f32 best_any_score = 1.0e30f;
    int wrap_best = current_idx;
    f32 wrap_min_proj = 1.0e30f;

    for (int ci : candidates) {
        if (ci < 0 || ci >= static_cast<int>(widgets_.size())) continue;
        const math::Vec2 cc = center_of(ci);
        const f32 proj = cc.x * dx + cc.y * dy;
        if (proj < wrap_min_proj) {
            wrap_min_proj = proj;
            wrap_best = ci;
        }
        if (ci == current_idx) continue;
        const f32 vx = cc.x - cur_c.x;
        const f32 vy = cc.y - cur_c.y;
        const f32 along = vx * dx + vy * dy;
        if (along <= 4.0f) continue;
        const f32 perp = std::abs(vx * (-dy) + vy * dx);
        const f32 score = along + 2.5f * perp;
        if (perp <= along * 1.65f + 120.0f && score < best_cone_score) {
            best_cone_score = score;
            best_cone = ci;
        }
        const f32 any_score = along + 3.0f * perp;
        if (any_score < best_any_score) {
            best_any_score = any_score;
            best_any = ci;
        }
    }

    if (best_cone >= 0) return best_cone;
    if (best_any >= 0) return best_any;
    return wrap_best;
}

bool WebUiRuntime::bake_and_load_html(rhi::Device& device, const std::string& html_path,
                                      const std::string& baker_script_path, bool transparent_bg) {
    if (html_path.empty() || baker_script_path.empty()) return false;
    const std::filesystem::path hp(html_path);
    const std::filesystem::path out_manifest = hp.parent_path() / (hp.stem().string() + ".nui.json");
    const std::string cmd = "python \"" + baker_script_path + "\" \"" + html_path + "\" -o \"" +
                            out_manifest.string() + "\"" + (transparent_bg ? " --transparent" : "");
    const int rc = std::system(cmd.c_str());
    if (rc != 0) {
        status_message = "HTML bake failed (exit " + std::to_string(rc) + ")";
        return false;
    }
    source_html_path = html_path;
    return load(device, out_manifest.string());
}

void WebUiRuntime::update_and_draw(UiOverlay& ui, const platform::Input& input, const WebUiBindings& bindings,
                                   u32 screen_w, u32 screen_h, f32 dt) {
    if (!loaded_) return;
    const f32 safe_dt = std::clamp(dt, 1.0f / 300.0f, 0.05f);
    caret_time_ += safe_dt;
    damage_flash_ = std::max(0.0f, damage_flash_ - safe_dt * 2.4f);
    pad_nav_cd_ = std::max(0.0f, pad_nav_cd_ - safe_dt);
    // Decay per-widget micro-juice (pulse / hit-shake)
    const f32 pulse_decay = std::exp(-safe_dt * 7.5f);
    const f32 shake_decay = std::exp(-safe_dt * 11.0f);
    for (Widget& w : widgets_) {
        if (w.pulse_t > 0.0f) {
            w.pulse_t *= pulse_decay;
            if (w.pulse_t < 0.005f) w.pulse_t = 0.0f;
        }
        if (w.shake_t > 0.0f) {
            w.shake_t *= shake_decay;
            if (w.shake_t < 0.005f) w.shake_t = 0.0f;
        }
    }
    if (std::abs(input.mouse_dx()) > 1.5f || std::abs(input.mouse_dy()) > 1.5f) {
        pad_focus_ring_ = false;
    }
    // Advance & prune World Notifications queue even while fading
    for (auto& n : notifications_) n.age_s += safe_dt;
    notifications_.erase(
        std::remove_if(notifications_.begin(), notifications_.end(),
                       [](const WorldNotification& n) { return n.age_s >= n.duration_s + 0.35f; }),
        notifications_.end());
    const f32 target_vis = visible_ ? 1.0f : 0.0f;
    open_anim_ += (target_vis - open_anim_) * (1.0f - std::exp(-safe_dt * 14.0f));
    if (hud_mode) open_anim_ = target_vis; // a HUD is simply on or off
    if (open_anim_ < 0.005f && !visible_) return;
    // Only menus take input; a HUD never steals the mouse or keys from gameplay.
    const bool interactive = visible_ && (!hud_mode || hud_interactive);

    const bool has_region = region.z > 1.0f && region.w > 1.0f;
    const bool has_clip = clip_region.z > 1.0f && clip_region.w > 1.0f;
    const f32 ox = has_region ? region.x : 0.0f;
    const f32 oy = has_region ? region.y : 0.0f;
    const f32 sw = has_region ? region.z : static_cast<f32>(std::max(screen_w, 1u));
    const f32 sh = has_region ? region.w : static_cast<f32>(std::max(screen_h, 1u));
    const bool pushed_clip = has_region || has_clip;
    if (has_clip) {
        ui.push_clip(clip_region.x, clip_region.y, clip_region.z, clip_region.w);
    } else if (has_region) {
        ui.push_clip(ox, oy, sw, sh);
    }
    // Anchor-locked responsive mapping: preserves crisp uniform scale while pinning left/right/top/bottom widgets
    // cleanly to their exact screen edges across 16:9, 16:10, 21:9 Ultrawide, and resized windows!
    const f32 sc = std::min(sw / design_w_, sh / design_h_);
    const f32 extra_w = sw - design_w_ * sc;
    const f32 extra_h = sh - design_h_ * sc;

    auto map_rect = [&](const Widget& w, f32 extra_dx) -> math::Vec4 {
        if (w.is_backdrop) {
            return {ox, oy, sw, sh};
        }
        const f32 ax = ox + extra_w * w.anchor_x;
        const f32 ay = oy + extra_h * w.anchor_y;
        return {std::floor(ax + (w.x + extra_dx) * sc + 0.5f),
                std::floor(ay + w.y * sc + 0.5f),
                std::max(1.0f, std::floor(w.w * sc + 0.5f)),
                std::max(1.0f, std::floor(w.h * sc + 0.5f))};
    };

    // Animate panel alphas smoothly
    bool any_modal_open = false;
    for (auto& [pk, open] : panel_open_) {
        if (pk != "main" && open) any_modal_open = true;
        f32& pa = panel_alpha_[pk];
        const f32 tgt = open ? 1.0f : 0.0f;
        pa += (tgt - pa) * (1.0f - std::exp(-safe_dt * 16.0f));
    }

    const f32 mx = input.mouse_x();
    const f32 my = input.mouse_y();
    const bool lmb_press = interactive && input.was_pressed(platform::MouseButton::Left);
    const bool lmb_down = interactive && input.is_down(platform::MouseButton::Left);
    if (!lmb_down) dragging_slider_idx_ = -1;

    const int prev_focus = focused_idx_;
    auto play_sfx = [&](SfxEvent ev) {
        if (on_sfx) on_sfx(ev);
    };

    // 1.5 Active TextInput typing mode (consumes text_input, Backspace, Enter to submit cmd, ESC to unfocus)
    auto read_input_str = [&](const Widget& w) -> std::string {
        std::string cur;
        if (!w.bind.empty() && bindings.eval_string(w.bind, cur)) return cur;
        const std::string key = !w.bind.empty() ? w.bind : w.id;
        if (auto it = input_fallback_values_.find(key); it != input_fallback_values_.end()) return it->second;
        return w.label;
    };
    auto write_input_str = [&](const Widget& w, const std::string& v) {
        const std::string key = !w.bind.empty() ? w.bind : w.id;
        input_fallback_values_[key] = v;
        if (!w.bind.empty()) (void)bindings.set_string(w.bind, v);
    };

    if (interactive && editing_input_idx_ >= 0 && editing_input_idx_ < static_cast<int>(widgets_.size())) {
        const Widget& ew = widgets_[static_cast<usize>(editing_input_idx_)];
        if (ew.kind != WidgetKind::TextInput || !is_panel_open(ew.panel)) {
            editing_input_idx_ = -1;
        } else {
            if (lmb_press) {
                const math::Vec4 er = map_rect(ew, 0.0f);
                if (mx < er.x || mx > er.x + er.z || my < er.y || my > er.y + er.w) {
                    editing_input_idx_ = -1;
                }
            }
            if (editing_input_idx_ >= 0) {
                std::string cur = read_input_str(ew);
                bool changed = false;
                for (unsigned char ch : input.text_input()) {
                    if (ch >= 32u && ch != 127u && cur.size() < ew.max_length) {
                        cur.push_back(static_cast<char>(ch));
                        changed = true;
                    }
                }
                if (input.was_pressed_or_repeat(platform::Key::Backspace) && !cur.empty()) {
                    cur.pop_back();
                    changed = true;
                }
                if (changed) write_input_str(ew, cur);
                if (input.was_pressed(platform::Key::Enter)) {
                    if (!ew.cmd.empty()) {
                        const std::string full = (ew.cmd.find(':') == std::string::npos) ? (ew.cmd + ":" + cur) : ew.cmd;
                        (void)bindings.invoke_cmd(full);
                    }
                    editing_input_idx_ = -1;
                    play_sfx(SfxEvent::Click);
                } else if (input.was_pressed(platform::Key::Escape)) {
                    editing_input_idx_ = -1;
                    play_sfx(SfxEvent::Back);
                }
            }
        }
    }

    // 1. Key-Rebinding capture mode (press any key to bind, ESC cancels!)
    if (interactive && rebind_widget_idx_ >= 0 && rebind_widget_idx_ < static_cast<int>(widgets_.size())) {
        if (input.was_pressed(platform::Key::Escape)) {
            rebind_widget_idx_ = -1;
            play_sfx(SfxEvent::Back);
        } else {
            for (const auto& ke : kKeyTable) {
                if (ke.key == platform::Key::Escape) continue;
                if (input.was_pressed(ke.key)) {
                    const Widget& rw = widgets_[static_cast<usize>(rebind_widget_idx_)];
                    if (const auto* kb = bindings.find_key(rw.bind); kb && kb->set) {
                        kb->set(ke.key);
                    }
                    rebind_widget_idx_ = -1;
                    play_sfx(SfxEvent::Click);
                    break;
                }
            }
        }
    } else if (interactive && editing_input_idx_ < 0) {
        // ESC or Gamepad B (East) closes active sub-panel (settings/controls/modal) first, otherwise closes menu
        const bool back_pressed = input.was_pressed(platform::Key::Escape) || input.was_pressed(platform::PadButton::East);
        if (!hud_mode && back_pressed) {
            play_sfx(SfxEvent::Back);
            if (any_modal_open) {
                for (auto& [pk, open] : panel_open_) {
                    if (pk != "main") open = false;
                }
            } else {
                set_visible(false);
                if (pushed_clip) ui.pop_clip();
                return;
            }
        } else if (hud_mode && any_modal_open && input.was_pressed(platform::PadButton::East)) {
            play_sfx(SfxEvent::Back);
            for (auto& [pk, open] : panel_open_) {
                if (pk != "main") open = false;
            }
        }

        // Collect currently active panel's interactive widgets for Keyboard + Gamepad 2D Spatial Focus Navigation
        std::vector<int> nav_list;
        for (int i = 0; i < static_cast<int>(widgets_.size()); ++i) {
            const Widget& w = widgets_[static_cast<usize>(i)];
            if (w.kind == WidgetKind::Static || w.kind == WidgetKind::Text || w.kind == WidgetKind::Bar ||
                w.kind == WidgetKind::RadialBar || w.kind == WidgetKind::Image || w.kind == WidgetKind::ViewportTex ||
                w.kind == WidgetKind::NotifyFeed || w.kind == WidgetKind::WorldMarker) continue;
            const bool active_layer = any_modal_open ? (w.panel != "main" && is_panel_open(w.panel))
                                                     : (w.panel == "main");
            if (active_layer) nav_list.push_back(i);
        }
        if (!nav_list.empty()) {
            f32 nav_dx = 0.0f, nav_dy = 0.0f;
            bool pad_nav_used = false;
            const bool focused_is_horiz_ctrl =
                (focused_idx_ >= 0 && focused_idx_ < static_cast<int>(widgets_.size()) &&
                 (widgets_[static_cast<usize>(focused_idx_)].kind == WidgetKind::Slider ||
                  widgets_[static_cast<usize>(focused_idx_)].kind == WidgetKind::Choice));

            if (input.was_pressed(platform::Key::Down)) nav_dy += 1.0f;
            if (input.was_pressed(platform::Key::Up)) nav_dy -= 1.0f;
            if (!focused_is_horiz_ctrl) {
                if (input.was_pressed(platform::Key::Right)) nav_dx += 1.0f;
                if (input.was_pressed(platform::Key::Left)) nav_dx -= 1.0f;
            }

            if (input.was_pressed(platform::PadButton::DpadDown)) { nav_dy += 1.0f; pad_nav_used = true; }
            if (input.was_pressed(platform::PadButton::DpadUp)) { nav_dy -= 1.0f; pad_nav_used = true; }
            if (input.was_pressed(platform::PadButton::DpadRight)) { nav_dx += 1.0f; pad_nav_used = true; }
            if (input.was_pressed(platform::PadButton::DpadLeft)) { nav_dx -= 1.0f; pad_nav_used = true; }

            if (nav_dx == 0.0f && nav_dy == 0.0f && pad_nav_cd_ <= 0.0f) {
                f32 sx = 0.0f, sy = 0.0f;
                input.pad_stick(false, 0.45f, sx, sy); // +Y = up
                if (std::abs(sx) > 0.01f || std::abs(sy) > 0.01f) {
                    if (std::abs(sx) >= std::abs(sy)) nav_dx = (sx > 0.0f) ? 1.0f : -1.0f;
                    else nav_dy = (sy > 0.0f) ? -1.0f : 1.0f;
                    pad_nav_cd_ = 0.18f;
                    pad_nav_used = true;
                }
            }

            if (nav_dx != 0.0f || nav_dy != 0.0f) {
                if (!(pad_nav_used && focused_is_horiz_ctrl && std::abs(nav_dx) > std::abs(nav_dy))) {
                    focused_idx_ = find_spatial_focus_neighbor(focused_idx_, nav_dx, nav_dy, nav_list, screen_w, screen_h);
                    pad_focus_ring_ = true;
                }
            } else if (input.was_pressed(platform::PadButton::RightShoulder) && !focused_is_horiz_ctrl) {
                auto it = std::find(nav_list.begin(), nav_list.end(), focused_idx_);
                focused_idx_ = (it == nav_list.end() || std::next(it) == nav_list.end()) ? nav_list.front() : *std::next(it);
                pad_focus_ring_ = true;
            } else if (input.was_pressed(platform::PadButton::LeftShoulder) && !focused_is_horiz_ctrl) {
                auto it = std::find(nav_list.begin(), nav_list.end(), focused_idx_);
                focused_idx_ = (it == nav_list.end() || it == nav_list.begin()) ? nav_list.back() : *std::prev(it);
                pad_focus_ring_ = true;
            }
        }
    }

    auto trigger_widget = [&](int idx, int dir_delta) {
        Widget& w = widgets_[static_cast<usize>(idx)];
        if (w.kind == WidgetKind::Button) {
            if (w.panel == "main" && !w.id.empty()) active_nav_id_ = w.id;
            if (!w.modal_title.empty()) modal_title = w.modal_title;
            if (!w.modal_text.empty()) modal_body = w.modal_text;
            play_sfx(!w.close_panel.empty() ? SfxEvent::Back : SfxEvent::Click);
            if (!w.open_panel.empty()) open_panel(w.open_panel);
            if (!w.close_panel.empty()) close_panel(w.close_panel);
            if (!w.toggle_panel.empty()) toggle_panel(w.toggle_panel);
            if (!w.cmd.empty()) (void)bindings.invoke_cmd(w.cmd);
        } else if (w.kind == WidgetKind::Toggle) {
            if (const auto* bb = bindings.find_bool(w.bind); bb && bb->get && bb->set) {
                bb->set(!bb->get());
                play_sfx(SfxEvent::Toggle);
            }
        } else if (w.kind == WidgetKind::Choice) {
            if (const auto* ch = bindings.find_choice(w.bind); ch && ch->get && ch->set && !ch->options.empty()) {
                const int n = static_cast<int>(ch->options.size());
                const int cur = ch->get();
                const int nxt = ((cur + (dir_delta != 0 ? dir_delta : 1)) % n + n) % n;
                ch->set(nxt);
                play_sfx(SfxEvent::Toggle);
            }
        } else if (w.kind == WidgetKind::Slider && dir_delta != 0) {
            if (const auto* fl = bindings.find_float(w.bind); fl && fl->get && fl->set) {
                const f32 lo = w.has_range ? w.min_val : fl->min_val;
                const f32 hi = w.has_range ? w.max_val : fl->max_val;
                const f32 st = w.step > 0.0f ? w.step : fl->step;
                fl->set(std::clamp(fl->get() + st * static_cast<f32>(dir_delta), lo, hi));
                play_sfx(SfxEvent::Hover);
            }
        } else if (w.kind == WidgetKind::Keybind) {
            rebind_widget_idx_ = idx;
            play_sfx(SfxEvent::Click);
        } else if (w.kind == WidgetKind::TextInput) {
            editing_input_idx_ = idx;
            caret_time_ = 0.0f;
            play_sfx(SfxEvent::Click);
        }
    };

    // Keyboard + Gamepad (A/South, D-Pad/Stick/LB/RB on Slider/Choice) activation on focused widget
    if (interactive && rebind_widget_idx_ < 0 && editing_input_idx_ < 0 &&
        focused_idx_ >= 0 && focused_idx_ < static_cast<int>(widgets_.size())) {
        const WidgetKind fk = widgets_[static_cast<usize>(focused_idx_)].kind;
        const bool is_hctrl = (fk == WidgetKind::Slider || fk == WidgetKind::Choice);
        f32 sx = 0.0f, sy = 0.0f;
        input.pad_stick(false, 0.45f, sx, sy);
        const bool pad_left = input.was_pressed(platform::PadButton::DpadLeft) ||
                              input.was_pressed(platform::PadButton::LeftShoulder) ||
                              (is_hctrl && pad_nav_cd_ <= 0.0f && sx < -0.45f);
        const bool pad_right = input.was_pressed(platform::PadButton::DpadRight) ||
                               input.was_pressed(platform::PadButton::RightShoulder) ||
                               (is_hctrl && pad_nav_cd_ <= 0.0f && sx > 0.45f);
        if (input.was_pressed(platform::Key::Enter) || input.was_pressed(platform::Key::Space) ||
            input.was_pressed(platform::PadButton::South)) {
            trigger_widget(focused_idx_, 0);
        } else if (is_hctrl && (input.was_pressed(platform::Key::Left) || pad_left)) {
            trigger_widget(focused_idx_, -1);
            if (pad_left) pad_nav_cd_ = 0.14f;
        } else if (is_hctrl && (input.was_pressed(platform::Key::Right) || pad_right)) {
            trigger_widget(focused_idx_, +1);
            if (pad_right) pad_nav_cd_ = 0.14f;
        }
    }

    // AAA Directional Cinematic Scrim (Left-weighted readability wall + soft bottom footer strip -> 3D world breathes on the right!)
    if (transparent_3d_bg && !hud_mode) {
        const f32 split_x = sw * 0.44f;
        ui.rect_gradient_h(0.0f, 0.0f, split_x, sh,
                           {0.018f, 0.024f, 0.031f, 0.86f * open_anim_},
                           {0.018f, 0.024f, 0.031f, 0.42f * open_anim_});
        ui.rect_gradient_h(split_x, 0.0f, sw - split_x, sh,
                           {0.018f, 0.024f, 0.031f, 0.42f * open_anim_},
                           {0.012f, 0.016f, 0.022f, 0.08f * open_anim_});
        // Subtle bottom footer anchor scrim so status/FPS/build line always pops with >10:1 contrast
        ui.rect_gradient(0.0f, sh - 120.0f * sc, sw, 120.0f * sc,
                         {0.012f, 0.016f, 0.022f, 0.0f},
                         {0.012f, 0.016f, 0.022f, 0.68f * open_anim_});
    }

    // Draw panels in two passes: "main" first, then overlay panels ("settings", "controls", "modal", ...)
    for (int pass = 0; pass < 2; ++pass) {
        if (pass == 1 && any_modal_open && (!hud_mode || hud_interactive)) {
            // Soft scrim behind active modal/settings panel
            f32 max_mod_a = 0.0f;
            for (const auto& [pk, pa] : panel_alpha_) {
                if (pk != "main") max_mod_a = std::max(max_mod_a, pa);
            }
            if (max_mod_a > 0.01f) {
                ui.rect(ox, oy, sw, sh, {0.01f, 0.015f, 0.02f, 0.52f * max_mod_a * open_anim_});
            }
        }

        for (int i = 0; i < static_cast<int>(widgets_.size()); ++i) {
            Widget& w = widgets_[static_cast<usize>(i)];
            const bool is_main = (w.panel == "main");
            if ((pass == 0) != is_main) continue;
            if (w.is_backdrop && transparent_3d_bg) continue;

            const f32 p_alpha = (panel_alpha_.count(w.panel) ? panel_alpha_[w.panel] : 0.0f) * open_anim_;
            if (p_alpha <= 0.005f) continue;

            const bool interactable = interactive && rebind_widget_idx_ < 0 &&
                                      (w.kind != WidgetKind::Static && w.kind != WidgetKind::Text &&
                                       w.kind != WidgetKind::Bar && w.kind != WidgetKind::RadialBar &&
                                       w.kind != WidgetKind::Image && w.kind != WidgetKind::ViewportTex &&
                                       w.kind != WidgetKind::NotifyFeed && w.kind != WidgetKind::WorldMarker) &&
                                      (pass == 1 ? is_panel_open(w.panel) : !any_modal_open);

            const math::Vec4 hit_r = map_rect(w, 0.0f);
            const bool mouse_hov = interactable && mx >= hit_r.x && mx <= hit_r.x + hit_r.z &&
                                   my >= hit_r.y && my <= hit_r.y + hit_r.w;
            if (mouse_hov && (std::abs(input.mouse_dx()) > 0.25f || std::abs(input.mouse_dy()) > 0.25f || lmb_press)) {
                focused_idx_ = i;
            }
            const bool is_hov = mouse_hov || (interactable && focused_idx_ == i);
            const bool is_act = (w.kind == WidgetKind::Button && !w.id.empty() && w.id == active_nav_id_);

            // Smooth CSS-like transition interpolation (exp decay matched to transition_s!)
            const f32 rate = 3.6f / std::max(w.transition_s, 0.05f);
            const f32 k = 1.0f - std::exp(-safe_dt * rate);
            w.hover_t += ((is_hov ? 1.0f : 0.0f) - w.hover_t) * k;
            w.active_t += ((is_act ? 1.0f : 0.0f) - w.active_t) * k;

            const f32 slide = w.hover_dx * std::max(w.hover_t, w.active_t);
            // Entrance animation + micro-juice (pulse scale + damped impact shake)
            f32 anim_dx = 0.0f;
            f32 anim_dy = 0.0f;
            f32 anim_scale = 1.0f;
            if (!w.is_backdrop) {
                const f32 inv_e = (1.0f - p_alpha) * (1.0f - p_alpha);
                if (inv_e > 0.001f) {
                    switch (w.enter_anim) {
                    case EnterAnim::SlideLeft: anim_dx -= 44.0f * inv_e; break;
                    case EnterAnim::SlideRight: anim_dx += 44.0f * inv_e; break;
                    case EnterAnim::SlideUp: anim_dy += 34.0f * inv_e; break;
                    case EnterAnim::Pop: anim_scale *= (0.86f + 0.14f * p_alpha); break;
                    case EnterAnim::Fade: break;
                    }
                }
                if (w.shake_t > 0.001f) {
                    anim_dx += std::sin(caret_time_ * 56.0f) * w.shake_t * 10.0f;
                }
                if (w.pulse_t > 0.001f) {
                    anim_scale *= (1.0f + w.pulse_t * 0.12f);
                }
            }
            math::Vec4 r = map_rect(w, slide + anim_dx);
            r.y += anim_dy * sc;
            if (std::abs(anim_scale - 1.0f) > 0.001f) {
                const f32 cx_s = r.x + r.z * 0.5f;
                const f32 cy_s = r.y + r.w * 0.5f;
                r.z *= anim_scale;
                r.w *= anim_scale;
                r.x = cx_s - r.z * 0.5f;
                r.y = cy_s - r.w * 0.5f;
            }

            // Handle mouse clicks & slider dragging
            if (mouse_hov && lmb_press) {
                if (w.kind == WidgetKind::Slider) {
                    dragging_slider_idx_ = i;
                } else {
                    trigger_widget(i, 0);
                }
            }
            if (dragging_slider_idx_ == i && lmb_down && w.kind == WidgetKind::Slider) {
                if (const auto* fl = bindings.find_float(w.bind); fl && fl->set) {
                    const f32 lo = w.has_range ? w.min_val : fl->min_val;
                    const f32 hi = w.has_range ? w.max_val : fl->max_val;
                    const f32 t_norm = std::clamp((mx - r.x) / std::max(r.z, 1.0f), 0.0f, 1.0f);
                    f32 nv = lo + (hi - lo) * t_norm;
                    const f32 st = w.step > 0.0f ? w.step : fl->step;
                    if (st > 1e-5f) nv = std::round(nv / st) * st;
                    fl->set(std::clamp(nv, lo, hi));
                }
            }

            // ---- Render widget ----
            if (w.kind == WidgetKind::Static) {
                if (w.uv_normal.valid()) {
                    ui.textured_rect_uv(r.x, r.y, r.z, r.w, atlas_tex_,
                                        w.uv_normal.u0, w.uv_normal.v0, w.uv_normal.u1, w.uv_normal.v1,
                                        {1.0f, 1.0f, 1.0f, p_alpha});
                }
            } else if (w.kind == WidgetKind::Button) {
                const f32 hi_t = std::clamp(std::max(w.hover_t, w.active_t), 0.0f, 1.0f);
                const UvRect& hi_uv = (w.active_t > w.hover_t && w.uv_active.valid())
                                          ? w.uv_active
                                          : (w.uv_hover.valid() ? w.uv_hover : w.uv_normal);
                if (w.uv_normal.valid()) {
                    const f32 base_a = p_alpha * (1.0f - hi_t * 0.85f);
                    if (base_a > 0.01f) {
                        ui.textured_rect_uv(r.x, r.y, r.z, r.w, atlas_tex_,
                                            w.uv_normal.u0, w.uv_normal.v0, w.uv_normal.u1, w.uv_normal.v1,
                                            {1.0f, 1.0f, 1.0f, base_a});
                    }
                }
                if (hi_uv.valid() && hi_t > 0.01f) {
                    ui.textured_rect_uv(r.x, r.y, r.z, r.w, atlas_tex_,
                                        hi_uv.u0, hi_uv.v0, hi_uv.u1, hi_uv.v1,
                                        {1.0f, 1.0f, 1.0f, p_alpha * hi_t});
                }
                // AAA Hybrid Native Text: renders button text 1:1 pixel-hinted on top of baked chrome/icons -> ZERO blur!
                if (w.live_label && !w.label.empty()) {
                    const f32 fs = std::max(10.0f, std::round(w.font_size * sc));
                    const f32 tw = ui.measure_text(w.label, fs);
                    const f32 tx = std::floor((w.align_center ? (r.x + (r.z - tw) * 0.5f) : (r.x + w.label_x * sc)) + 0.5f);
                    const f32 ty = std::floor(r.y + (r.w - fs) * 0.5f + 0.5f);
                    const math::Vec4 tcol = ui_mix(w.color, w.hover_color, hi_t);
                    ui.text(tx + 1.0f, ty + 1.0f, w.label, fs, {0.0f, 0.0f, 0.0f, 0.88f * p_alpha});
                    ui.text(tx, ty, w.label, fs, ui_alpha(tcol, p_alpha));
                } else if (!w.uv_normal.valid()) {
                    // Fallback vector draw if button wasn't baked
                    const math::Vec4 bg = ui_mix({0.07f, 0.09f, 0.11f, 0.82f * p_alpha},
                                                 {w.accent.x, w.accent.y, w.accent.z, 0.22f * p_alpha}, hi_t);
                    const math::Vec4 brd = ui_mix({w.accent.x, w.accent.y, w.accent.z, 0.25f * p_alpha},
                                                  {w.accent.x, w.accent.y, w.accent.z, 0.85f * p_alpha}, hi_t);
                    ui.rect_rounded(r.x, r.y, r.z, r.w, 3.0f * sc, bg, brd, 1.2f * sc);
                    const f32 fs = std::max(10.0f, std::round(w.font_size * sc));
                    const f32 tw = ui.measure_text(w.label, fs);
                    ui.text(r.x + (r.z - tw) * 0.5f, r.y + (r.w - fs) * 0.5f, w.label, fs,
                            ui_alpha(w.color, p_alpha));
                }
            } else if (w.kind == WidgetKind::Toggle) {
                bool on = false;
                if (const auto* bb = bindings.find_bool(w.bind); bb && bb->get) on = bb->get();
                const f32 rad = r.w * 0.5f;
                const math::Vec4 track = on ? math::Vec4{w.accent.x * 0.85f, w.accent.y * 0.85f, w.accent.z * 0.85f, 0.90f * p_alpha}
                                            : math::Vec4{0.10f, 0.12f, 0.14f, 0.92f * p_alpha};
                const math::Vec4 brd = is_hov ? ui_alpha(w.accent, 0.95f * p_alpha)
                                              : math::Vec4{w.accent.x, w.accent.y, w.accent.z, 0.38f * p_alpha};
                ui.rect_rounded(r.x, r.y, r.z, r.w, rad, track, brd, 1.2f * sc);
                const f32 knob_d = std::max(6.0f, r.w - 6.0f * sc);
                const f32 kx = on ? (r.x + r.z - knob_d - 3.0f * sc) : (r.x + 3.0f * sc);
                ui.rect_rounded(kx, r.y + 3.0f * sc, knob_d, knob_d, knob_d * 0.5f,
                                {0.96f, 0.94f, 0.89f, p_alpha});
                const f32 fs = std::max(9.5f, 11.5f * sc);
                const char* txt = on ? "ON" : "OFF";
                const f32 tx = on ? (r.x + 7.0f * sc) : (r.x + r.z - ui.measure_text(txt, fs) - 7.0f * sc);
                ui.text(tx, r.y + (r.w - fs) * 0.5f, txt, fs,
                        on ? math::Vec4{0.06f, 0.07f, 0.08f, p_alpha} : math::Vec4{0.72f, 0.72f, 0.68f, p_alpha});
            } else if (w.kind == WidgetKind::Slider) {
                f32 val = 0.0f, lo = 0.0f, hi = 1.0f;
                std::string fmt = "%.2f";
                if (const auto* fl = bindings.find_float(w.bind); fl && fl->get) {
                    val = fl->get();
                    lo = w.has_range ? w.min_val : fl->min_val;
                    hi = w.has_range ? w.max_val : fl->max_val;
                    fmt = fl->fmt;
                }
                const f32 t_norm = std::clamp((val - lo) / std::max(hi - lo, 1e-5f), 0.0f, 1.0f);
                const f32 track_h = std::max(4.0f, 6.0f * sc);
                const f32 track_y = r.y + (r.w - track_h) * 0.5f;
                const f32 bar_w = std::max(24.0f, r.z - 54.0f * sc);
                ui.rect_rounded(r.x, track_y, bar_w, track_h, track_h * 0.5f,
                                {0.10f, 0.12f, 0.14f, 0.92f * p_alpha},
                                {w.accent.x, w.accent.y, w.accent.z, (is_hov ? 0.80f : 0.30f) * p_alpha}, 1.0f * sc);
                if (t_norm > 0.005f) {
                    ui.rect_rounded(r.x, track_y, bar_w * t_norm, track_h, track_h * 0.5f,
                                    {w.accent.x, w.accent.y, w.accent.z, 0.92f * p_alpha});
                }
                const f32 kd = std::max(10.0f, 14.0f * sc);
                ui.rect_rounded(r.x + bar_w * t_norm - kd * 0.5f, r.y + (r.w - kd) * 0.5f, kd, kd, kd * 0.5f,
                                {0.97f, 0.95f, 0.90f, p_alpha}, {w.accent.x, w.accent.y, w.accent.z, p_alpha}, 1.5f * sc);
                char vbuf[32];
                std::snprintf(vbuf, sizeof(vbuf), fmt.c_str(), static_cast<double>(val));
                const f32 fs = std::max(10.0f, 12.5f * sc);
                ui.text(r.x + bar_w + 10.0f * sc, r.y + (r.w - fs) * 0.5f, vbuf, fs, ui_alpha(w.color, p_alpha));
            } else if (w.kind == WidgetKind::Choice) {
                std::string cur_label = "—";
                if (const auto* ch = bindings.find_choice(w.bind); ch && ch->get && !ch->options.empty()) {
                    const int idx = std::clamp(ch->get(), 0, static_cast<int>(ch->options.size()) - 1);
                    cur_label = ch->options[static_cast<usize>(idx)];
                }
                const math::Vec4 bg = is_hov ? math::Vec4{w.accent.x, w.accent.y, w.accent.z, 0.20f * p_alpha}
                                             : math::Vec4{0.08f, 0.10f, 0.12f, 0.88f * p_alpha};
                const math::Vec4 brd = {w.accent.x, w.accent.y, w.accent.z, (is_hov ? 0.90f : 0.35f) * p_alpha};
                ui.rect_rounded(r.x, r.y, r.z, r.w, 3.0f * sc, bg, brd, 1.1f * sc);
                const f32 fs = std::max(10.0f, w.font_size * sc);
                const std::string disp = "<  " + cur_label + "  >";
                const f32 tw = ui.measure_text(disp, fs);
                ui.text(r.x + (r.z - tw) * 0.5f, r.y + (r.w - fs) * 0.5f, disp, fs, ui_alpha(w.color, p_alpha));
            } else if (w.kind == WidgetKind::Keybind) {
                const bool listening = (rebind_widget_idx_ == i);
                std::string ktxt = listening ? "PRESS ANY KEY..." : "NONE";
                if (!listening) {
                    if (const auto* kb = bindings.find_key(w.bind); kb && kb->get) {
                        ktxt = web_ui_key_name(kb->get());
                    }
                }
                const math::Vec4 bg = listening ? math::Vec4{w.accent.x, w.accent.y, w.accent.z, 0.32f * p_alpha}
                                                : (is_hov ? math::Vec4{w.accent.x, w.accent.y, w.accent.z, 0.18f * p_alpha}
                                                          : math::Vec4{0.08f, 0.10f, 0.12f, 0.90f * p_alpha});
                const math::Vec4 brd = listening ? math::Vec4{1.0f, 0.85f, 0.45f, p_alpha}
                                                 : math::Vec4{w.accent.x, w.accent.y, w.accent.z, (is_hov ? 0.90f : 0.38f) * p_alpha};
                ui.rect_rounded(r.x, r.y, r.z, r.w, 3.0f * sc, bg, brd, (listening ? 1.8f : 1.1f) * sc);
                const f32 fs = std::max(10.0f, w.font_size * sc);
                const f32 tw = ui.measure_text(ktxt, fs);
                ui.text(r.x + (r.z - tw) * 0.5f, r.y + (r.w - fs) * 0.5f, ktxt, fs,
                        listening ? math::Vec4{1.0f, 0.94f, 0.72f, p_alpha} : ui_alpha(w.color, p_alpha));
            } else if (w.kind == WidgetKind::Bar) {
                // value -> 0..1 using the html min/max, else the float binding's range, else assume 0..1
                f32 val = 0.0f, lo = 0.0f, hi = 1.0f;
                (void)bindings.eval_value(w.bind, val);
                if (w.has_range) {
                    lo = w.min_val;
                    hi = w.max_val;
                } else if (const auto* fl = bindings.find_float(w.bind)) {
                    lo = fl->min_val;
                    hi = fl->max_val;
                }
                const f32 t = std::clamp((val - lo) / std::max(hi - lo, 1e-5f), 0.0f, 1.0f);
                const f32 rad = std::min(r.w * 0.5f, 4.0f * sc);
                ui.rect_rounded(r.x, r.y, r.z, r.w, rad, {0.03f, 0.04f, 0.05f, 0.62f * p_alpha},
                                ui_alpha(w.color, 0.35f * p_alpha), 1.0f * sc);
                if (t > 0.002f) {
                    // CSS `color` = fill colour; the bar turns warm when nearly empty
                    const math::Vec4 fill = t < 0.25f ? ui_mix(w.color, {0.95f, 0.28f, 0.22f, 1.0f}, 1.0f - t / 0.25f) : w.color;
                    const f32 inset = std::max(1.0f, 1.5f * sc);
                    ui.rect_rounded(r.x + inset, r.y + inset, std::max(1.0f, (r.z - inset * 2.0f) * t),
                                    r.w - inset * 2.0f, std::max(0.0f, rad - inset), ui_alpha(fill, 0.95f * p_alpha));
                }
            } else if (w.kind == WidgetKind::RadialBar) {
                // Live Circular / Radial Progress Ring (data-nova-radial="pawn.stamina01")
                f32 val = 0.0f, lo = 0.0f, hi = 1.0f;
                (void)bindings.eval_value(w.bind, val);
                if (w.has_range) {
                    lo = w.min_val;
                    hi = w.max_val;
                } else if (const auto* fl = bindings.find_float(w.bind)) {
                    lo = fl->min_val;
                    hi = fl->max_val;
                }
                const f32 t = std::clamp((val - lo) / std::max(hi - lo, 1e-5f), 0.0f, 1.0f);
                const f32 cx_r = r.x + r.z * 0.5f;
                const f32 cy_r = r.y + r.w * 0.5f;
                const f32 thick = std::clamp(w.ring_thickness * sc, 2.0f, std::min(r.z, r.w) * 0.35f);
                const f32 radius = std::max(4.0f, std::min(r.z, r.w) * 0.5f - thick * 0.5f - 1.0f);
                // Subtle translucent backdrop disc
                ui.circle_filled(cx_r, cy_r, radius + thick * 0.5f, {0.03f, 0.045f, 0.065f, 0.55f * p_alpha}, 36);
                // Background ring track (48 smooth segments)
                constexpr int kSegs = 48;
                constexpr f32 kTwoPi = 6.28318530718f;
                const f32 start_rad = w.start_angle_deg * (3.14159265359f / 180.0f);
                const math::Vec4 track_col{0.14f, 0.17f, 0.22f, 0.72f * p_alpha};
                for (int s = 0; s < kSegs; ++s) {
                    const f32 a0 = start_rad + (static_cast<f32>(s) / static_cast<f32>(kSegs)) * kTwoPi;
                    const f32 a1 = start_rad + (static_cast<f32>(s + 1) / static_cast<f32>(kSegs)) * kTwoPi;
                    ui.line(cx_r + std::cos(a0) * radius, cy_r + std::sin(a0) * radius,
                            cx_r + std::cos(a1) * radius, cy_r + std::sin(a1) * radius, thick, track_col);
                }
                // Active progress arc (turns warm red below 25%)
                if (t > 0.002f) {
                    const math::Vec4 fill = t < 0.25f ? ui_mix(w.color, {0.95f, 0.28f, 0.22f, 1.0f}, 1.0f - t / 0.25f) : w.color;
                    const math::Vec4 arc_col = ui_alpha(fill, 0.96f * p_alpha);
                    const f32 sweep = t * kTwoPi;
                    const int active_segs = std::max(1, static_cast<int>(std::ceil(t * static_cast<f32>(kSegs))));
                    for (int s = 0; s < active_segs; ++s) {
                        const f32 a0 = start_rad + (static_cast<f32>(s) / static_cast<f32>(active_segs)) * sweep;
                        const f32 a1 = start_rad + (static_cast<f32>(s + 1) / static_cast<f32>(active_segs)) * sweep;
                        ui.line(cx_r + std::cos(a0) * radius, cy_r + std::sin(a0) * radius,
                                cx_r + std::cos(a1) * radius, cy_r + std::sin(a1) * radius, thick, arc_col);
                    }
                    // Smooth rounded endcaps
                    const f32 end_a = start_rad + sweep;
                    ui.circle_filled(cx_r + std::cos(start_rad) * radius, cy_r + std::sin(start_rad) * radius,
                                     thick * 0.5f, arc_col, 10);
                    ui.circle_filled(cx_r + std::cos(end_a) * radius, cy_r + std::sin(end_a) * radius,
                                     thick * 0.5f, arc_col, 10);
                }
                if (w.show_value) {
                    char rbuf[32];
                    if (hi <= 1.05f && lo >= 0.0f) {
                        std::snprintf(rbuf, sizeof(rbuf), "%.0f%%", static_cast<double>(t * 100.0f));
                    } else {
                        std::snprintf(rbuf, sizeof(rbuf), "%.0f", static_cast<double>(val));
                    }
                    const f32 fs = std::max(10.0f, std::min(w.font_size * sc, radius * 0.85f));
                    const f32 tw = ui.measure_text(rbuf, fs);
                    ui.text(cx_r - tw * 0.5f + 1.0f, cy_r - fs * 0.5f + 1.0f, rbuf, fs, {0.0f, 0.0f, 0.0f, 0.85f * p_alpha});
                    ui.text(cx_r - tw * 0.5f, cy_r - fs * 0.5f, rbuf, fs, ui_alpha(w.color, p_alpha));
                }
            } else if (w.kind == WidgetKind::TextInput) {
                // Live Interactive Text Input Box (data-nova-input="player.name")
                const bool editing = (editing_input_idx_ == i);
                const std::string cur_val = read_input_str(w);
                const math::Vec4 bg = editing ? math::Vec4{0.055f, 0.075f, 0.105f, 0.96f * p_alpha}
                                              : (is_hov ? math::Vec4{0.075f, 0.095f, 0.125f, 0.92f * p_alpha}
                                                        : math::Vec4{0.045f, 0.060f, 0.082f, 0.88f * p_alpha});
                const math::Vec4 brd = editing ? ui_alpha(w.accent, 0.98f * p_alpha)
                                               : math::Vec4{w.accent.x, w.accent.y, w.accent.z, (is_hov ? 0.78f : 0.36f) * p_alpha};
                ui.rect_rounded(r.x, r.y, r.z, r.w, 5.0f * sc, bg, brd, (editing ? 1.8f : 1.1f) * sc);
                const f32 fs = std::max(10.0f, w.font_size * sc);
                const f32 pad_x = 10.0f * sc;
                const f32 ty = std::floor(r.y + (r.w - fs) * 0.5f + 0.5f);
                ui.push_clip(r.x + 4.0f * sc, r.y + 2.0f, std::max(4.0f, r.z - 8.0f * sc), std::max(4.0f, r.w - 4.0f));
                if (cur_val.empty() && !editing) {
                    const std::string ph = w.placeholder.empty() ? "Type here..." : w.placeholder;
                    ui.text(r.x + pad_x, ty, ph, fs, {0.58f, 0.64f, 0.72f, 0.78f * p_alpha});
                } else {
                    const f32 tw = ui.measure_text(cur_val, fs);
                    const f32 scroll_x = std::max(0.0f, tw - (r.z - pad_x * 2.0f - 6.0f * sc));
                    const f32 tx = r.x + pad_x - scroll_x;
                    ui.text(tx + 1.0f, ty + 1.0f, cur_val, fs, {0.0f, 0.0f, 0.0f, 0.80f * p_alpha});
                    ui.text(tx, ty, cur_val, fs, ui_alpha(w.color, p_alpha));
                    if (editing && (static_cast<int>(caret_time_ * 2.1f) & 1) == 0) {
                        ui.rect(tx + tw + 1.5f * sc, r.y + (r.w - fs * 1.1f) * 0.5f,
                                std::max(1.5f, 1.8f * sc), fs * 1.1f, ui_alpha(w.accent, p_alpha));
                    }
                }
                ui.pop_clip();
            } else if (w.kind == WidgetKind::Grid) {
                // Dynamic Scrollable Inventory Grid / Shop / Quest Log (data-nova-grid / data-nova-list)
                std::vector<WebUiBindings::ListItem> items;
                const auto* lb = bindings.find_list(w.bind);
                if (lb && lb->get) {
                    items = lb->get();
                } else if (bindings.list_resolver) {
                    (void)bindings.list_resolver(w.bind, items);
                }

                // Frame container
                ui.rect_rounded(r.x, r.y, r.z, r.w, 6.0f * sc,
                                {0.038f, 0.050f, 0.068f, 0.86f * p_alpha},
                                ui_alpha(w.accent, (mouse_hov ? 0.62f : 0.30f) * p_alpha), 1.1f * sc);

                const int cols = std::max(1, static_cast<int>(w.grid_cols));
                const f32 pad = 8.0f * sc;
                const f32 gap = std::max(2.0f, w.item_gap * sc);
                const f32 sb_w = 5.0f * sc;
                const f32 inner_w = std::max(24.0f, r.z - pad * 2.0f - sb_w - 4.0f * sc);
                const f32 cell_w = std::max(20.0f, (inner_w - gap * static_cast<f32>(cols - 1)) / static_cast<f32>(cols));
                const f32 cell_h = std::max(24.0f, w.cell_h * sc);
                const int rows = (static_cast<int>(items.size()) + cols - 1) / cols;
                const f32 content_h = (rows > 0) ? (static_cast<f32>(rows) * cell_h + static_cast<f32>(rows - 1) * gap) : 0.0f;
                const f32 view_h = std::max(16.0f, r.w - pad * 2.0f);
                const f32 max_scroll = std::max(0.0f, content_h - view_h);

                if (mouse_hov && std::abs(input.wheel_delta()) > 0.01f) {
                    w.scroll_y -= input.wheel_delta() * std::max(36.0f * sc, cell_h * 0.65f);
                }
                w.scroll_y = std::clamp(w.scroll_y, 0.0f, max_scroll);

                const bool lmb_rel = interactive && input.was_released(platform::MouseButton::Left);
                int hovered_item = -1;
                std::string tooltip_title, tooltip_sub;
                f32 tip_x = mx, tip_y = my;

                ui.push_clip(r.x + 2.0f, r.y + 2.0f, std::max(4.0f, r.z - 4.0f), std::max(4.0f, r.w - 4.0f));
                if (items.empty()) {
                    const f32 fs = std::max(10.0f, w.font_size * sc);
                    const char* emp = "(Empty)";
                    const f32 tw = ui.measure_text(emp, fs);
                    ui.text(r.x + (r.z - tw) * 0.5f, r.y + (r.w - fs) * 0.5f, emp, fs, {0.56f, 0.62f, 0.70f, 0.75f * p_alpha});
                } else {
                    for (int idx = 0; idx < static_cast<int>(items.size()); ++idx) {
                        const int rr = idx / cols;
                        const int cc = idx % cols;
                        const f32 cx0 = r.x + pad + static_cast<f32>(cc) * (cell_w + gap);
                        const f32 cy0 = r.y + pad + static_cast<f32>(rr) * (cell_h + gap) - w.scroll_y;
                        if (cy0 + cell_h < r.y || cy0 > r.y + r.w) continue;

                        const auto& it = items[static_cast<usize>(idx)];
                        const bool hov_c = mouse_hov && mx >= cx0 && mx <= cx0 + cell_w && my >= cy0 && my <= cy0 + cell_h;
                        if (hov_c) {
                            hovered_item = idx;
                            tooltip_title = it.title;
                            tooltip_sub = it.subtitle;
                        }
                        const bool is_drag_src = (drag_list_widget_idx_ == i && drag_list_item_idx_ == idx && drag_list_moved_);
                        const math::Vec4 acc = it.disabled ? math::Vec4{0.42f, 0.45f, 0.50f, 1.0f} : it.accent;
                        const math::Vec4 bg = is_drag_src
                            ? math::Vec4{acc.x, acc.y, acc.z, 0.14f * p_alpha}
                            : (it.selected ? math::Vec4{acc.x * 0.35f, acc.y * 0.35f, acc.z * 0.35f, 0.52f * p_alpha}
                                           : (hov_c ? math::Vec4{0.10f, 0.14f, 0.19f, 0.94f * p_alpha}
                                                    : math::Vec4{0.062f, 0.080f, 0.106f, 0.90f * p_alpha}));
                        const math::Vec4 brd = (hov_c || it.selected) ? ui_alpha(acc, 0.92f * p_alpha)
                                                                      : ui_alpha(acc, 0.34f * p_alpha);
                        ui.rect_rounded(cx0, cy0, cell_w, cell_h, 5.0f * sc, bg, brd, (hov_c || it.selected ? 1.5f : 1.0f) * sc);

                        // Rarity / category left accent bar (list mode) or top bar (grid mode)
                        if (cols == 1) {
                            ui.rect_rounded(cx0 + 2.0f * sc, cy0 + 4.0f * sc, 3.0f * sc, std::max(4.0f, cell_h - 8.0f * sc),
                                            1.5f * sc, ui_alpha(acc, 0.90f * p_alpha));
                        } else {
                            ui.rect_rounded(cx0 + 4.0f * sc, cy0 + 2.0f * sc, std::max(4.0f, cell_w - 8.0f * sc), 2.5f * sc,
                                            1.2f * sc, ui_alpha(acc, 0.85f * p_alpha));
                        }

                        // Optional icon
                        f32 tx = cx0 + 9.0f * sc;
                        if (!it.icon_path.empty()) {
                            if (const CachedImage* ci = resolve_dynamic_image(it.icon_path)) {
                                const f32 isz = (cols == 1) ? std::min(cell_h - 12.0f * sc, 38.0f * sc)
                                                            : std::min({cell_w - 14.0f * sc, cell_h - 24.0f * sc, 44.0f * sc});
                                if (isz > 8.0f) {
                                    if (cols == 1) {
                                        draw_fitted_image(ui, *ci, tx, cy0 + (cell_h - isz) * 0.5f, isz, isz, 0u, p_alpha);
                                        tx += isz + 8.0f * sc;
                                    } else {
                                        draw_fitted_image(ui, *ci, cx0 + (cell_w - isz) * 0.5f, cy0 + 6.0f * sc, isz, isz, 0u, p_alpha);
                                    }
                                }
                            }
                        }

                        // Title & Subtitle
                        const f32 fs = std::max(9.5f, w.font_size * sc * (cols > 1 ? 0.84f : 1.0f));
                        const math::Vec4 tcol = it.disabled ? math::Vec4{0.54f, 0.58f, 0.64f, p_alpha} : ui_alpha(w.color, p_alpha);
                        if (cols == 1) {
                            const bool has_sub = !it.subtitle.empty();
                            const f32 ty = has_sub ? (cy0 + cell_h * 0.22f) : (cy0 + (cell_h - fs) * 0.5f);
                            ui.text(tx, ty, it.title, fs, tcol);
                            if (has_sub) {
                                ui.text(tx, ty + fs * 1.18f, it.subtitle, std::max(8.5f, fs * 0.80f),
                                        {0.68f, 0.74f, 0.82f, 0.88f * p_alpha});
                            }
                        } else {
                            const f32 tw = ui.measure_text(it.title, fs);
                            const f32 ty = cy0 + cell_h - fs - (it.progress01 >= 0.0f ? 9.0f * sc : 5.0f * sc);
                            ui.text(cx0 + std::max(4.0f * sc, (cell_w - tw) * 0.5f), ty, it.title, fs, tcol);
                        }

                        // Badge (stack count / price / level) in top-right corner
                        if (!it.badge.empty()) {
                            const f32 bfs = std::max(8.5f, fs * 0.82f);
                            const f32 bw = ui.measure_text(it.badge, bfs) + 8.0f * sc;
                            const f32 bh = bfs + 4.0f * sc;
                            const f32 bx = cx0 + cell_w - bw - 4.0f * sc;
                            const f32 by = cy0 + (cols == 1 ? (cell_h - bh) * 0.5f : 5.0f * sc);
                            ui.rect_rounded(bx, by, bw, bh, 3.5f * sc, {0.03f, 0.04f, 0.06f, 0.84f * p_alpha},
                                            ui_alpha(acc, 0.55f * p_alpha), 0.9f * sc);
                            ui.text(bx + 4.0f * sc, by + 2.0f * sc, it.badge, bfs, ui_alpha(acc, p_alpha));
                        }

                        // Optional durability / quest progress bar along bottom edge
                        if (it.progress01 >= 0.0f) {
                            const f32 pt = std::clamp(it.progress01, 0.0f, 1.0f);
                            const f32 bx = cx0 + 5.0f * sc;
                            const f32 bw = std::max(8.0f, cell_w - 10.0f * sc);
                            const f32 by = cy0 + cell_h - 5.0f * sc;
                            ui.rect_rounded(bx, by, bw, 3.0f * sc, 1.5f * sc, {0.02f, 0.03f, 0.04f, 0.78f * p_alpha});
                            if (pt > 0.01f) {
                                ui.rect_rounded(bx, by, std::max(2.0f, bw * pt), 3.0f * sc, 1.5f * sc, ui_alpha(acc, 0.92f * p_alpha));
                            }
                        }

                        // Mouse press -> begin click or drag-swap
                        if (hov_c && lmb_press && !it.disabled) {
                            drag_list_widget_idx_ = i;
                            drag_list_item_idx_ = idx;
                            drag_list_start_x_ = mx;
                            drag_list_start_y_ = my;
                            drag_list_moved_ = false;
                        }
                    }
                }

                // Scrollbar thumb when content exceeds viewport height
                if (max_scroll > 1.0f) {
                    const f32 track_x = r.x + r.z - sb_w - 3.0f * sc;
                    const f32 track_y = r.y + pad;
                    const f32 track_h = view_h;
                    const f32 thumb_h = std::max(18.0f * sc, track_h * (view_h / std::max(content_h, 1.0f)));
                    const f32 thumb_y = track_y + (track_h - thumb_h) * (w.scroll_y / max_scroll);
                    ui.rect_rounded(track_x, track_y, sb_w, track_h, sb_w * 0.5f, {0.08f, 0.10f, 0.13f, 0.65f * p_alpha});
                    ui.rect_rounded(track_x, thumb_y, sb_w, thumb_h, sb_w * 0.5f, ui_alpha(w.accent, 0.80f * p_alpha));
                }
                ui.pop_clip();

                // Active Drag-and-Drop ghost + drop/click commit
                if (drag_list_widget_idx_ == i && drag_list_item_idx_ >= 0 &&
                    drag_list_item_idx_ < static_cast<int>(items.size())) {
                    if (lmb_down) {
                        if (w.allow_drag_swap &&
                            (std::abs(mx - drag_list_start_x_) > 6.0f || std::abs(my - drag_list_start_y_) > 6.0f)) {
                            drag_list_moved_ = true;
                        }
                        if (drag_list_moved_) {
                            const auto& di = items[static_cast<usize>(drag_list_item_idx_)];
                            const f32 gw = std::min(cell_w, 160.0f * sc);
                            const f32 gh = 26.0f * sc;
                            ui.rect_rounded(mx + 8.0f * sc, my - gh * 0.5f, gw, gh, 5.0f * sc,
                                            {0.05f, 0.08f, 0.12f, 0.94f}, ui_alpha(di.accent, 0.96f), 1.4f * sc);
                            ui.text(mx + 14.0f * sc, my - 5.5f * sc, di.title, 10.5f * sc, {0.95f, 0.98f, 1.0f, 1.0f});
                        }
                    } else if (lmb_rel) {
                        const int src_i = drag_list_item_idx_;
                        const bool did_swap = drag_list_moved_ && w.allow_drag_swap && hovered_item >= 0 && hovered_item != src_i;
                        if (did_swap) {
                            if (lb && lb->on_swap) lb->on_swap(src_i, hovered_item);
                            else if (bindings.list_swap_handler) bindings.list_swap_handler(w.bind, src_i, hovered_item);
                            play_sfx(SfxEvent::Toggle);
                        } else if (hovered_item == src_i) {
                            const auto& clicked = items[static_cast<usize>(src_i)];
                            if (lb && lb->on_click) lb->on_click(src_i, clicked);
                            else if (bindings.list_click_handler) bindings.list_click_handler(w.bind, src_i, clicked);
                            if (!w.cmd.empty()) {
                                const std::string full = (w.cmd.find(':') == std::string::npos)
                                    ? (w.cmd + ":" + clicked.id)
                                    : w.cmd;
                                (void)bindings.invoke_cmd(full);
                            }
                            play_sfx(SfxEvent::Click);
                        }
                        drag_list_widget_idx_ = -1;
                        drag_list_item_idx_ = -1;
                        drag_list_moved_ = false;
                    }
                }

                // Crisp Hover Tooltip for Grid items with descriptions
                if (hovered_item >= 0 && !tooltip_sub.empty() && drag_list_widget_idx_ < 0 && cols > 1) {
                    const f32 tfs = std::max(10.0f, 11.5f * sc);
                    const f32 sfs = std::max(9.0f, 10.0f * sc);
                    const f32 tw = std::max(ui.measure_text(tooltip_title, tfs), ui.measure_text(tooltip_sub, sfs)) + 18.0f * sc;
                    const f32 th = tfs + sfs + 16.0f * sc;
                    const f32 tx = std::clamp(tip_x + 12.0f * sc, ox + 4.0f, std::max(ox + 4.0f, ox + sw - tw - 4.0f));
                    const f32 ty = std::clamp(tip_y - th - 8.0f * sc, oy + 4.0f, std::max(oy + 4.0f, oy + sh - th - 4.0f));
                    ui.rect_rounded(tx, ty, tw, th, 5.0f * sc, {0.035f, 0.048f, 0.070f, 0.96f * p_alpha},
                                    ui_alpha(w.accent, 0.78f * p_alpha), 1.1f * sc);
                    ui.text(tx + 9.0f * sc, ty + 6.0f * sc, tooltip_title, tfs, {0.96f, 0.98f, 1.0f, p_alpha});
                    ui.text(tx + 9.0f * sc, ty + 9.0f * sc + tfs, tooltip_sub, sfs, {0.72f, 0.78f, 0.86f, 0.94f * p_alpha});
                }
            } else if (w.kind == WidgetKind::ViewportTex) {
                // Live GPU RenderTarget Texture OR Tactical Radar Minimap (data-nova-viewport="minimap")
                const rhi::TextureHandle bound_tex = !w.bind.empty() ? bindings.eval_texture(w.bind) : rhi::TextureHandle{};
                if (bound_tex.valid()) {
                    ui.rect_rounded(r.x - 1.5f * sc, r.y - 1.5f * sc, r.z + 3.0f * sc, r.w + 3.0f * sc, 6.0f * sc,
                                    {0.03f, 0.04f, 0.06f, 0.85f * p_alpha}, ui_alpha(w.accent, 0.72f * p_alpha), 1.3f * sc);
                    ui.textured_rect(r.x, r.y, r.z, r.w, bound_tex, {1.0f, 1.0f, 1.0f, p_alpha});
                } else {
                    // Built-in Tactical Radar Minimap (player heading cone + range rings + N/E/S/W compass + live entity blips!)
                    const f32 cx_m = r.x + r.z * 0.5f;
                    const f32 cy_m = r.y + r.w * 0.5f;
                    const f32 rad = std::max(16.0f, std::min(r.z, r.w) * 0.5f - 2.0f * sc);
                    const f32 range_m = std::max(5.0f, w.minimap_range_m);

                    if (w.minimap_circular) {
                        ui.circle_filled(cx_m, cy_m, rad, {0.032f, 0.046f, 0.066f, 0.84f * p_alpha}, 48);
                        ui.circle_outline(cx_m, cy_m, rad, 1.8f * sc, ui_alpha(w.accent, 0.80f * p_alpha), 48);
                        ui.circle_outline(cx_m, cy_m, rad * 0.66f, 1.0f * sc, {0.42f, 0.58f, 0.72f, 0.24f * p_alpha}, 36);
                        ui.circle_outline(cx_m, cy_m, rad * 0.33f, 1.0f * sc, {0.42f, 0.58f, 0.72f, 0.20f * p_alpha}, 28);
                    } else {
                        ui.rect_rounded(r.x, r.y, r.z, r.w, 8.0f * sc, {0.032f, 0.046f, 0.066f, 0.84f * p_alpha},
                                        ui_alpha(w.accent, 0.80f * p_alpha), 1.6f * sc);
                        ui.circle_outline(cx_m, cy_m, rad * 0.60f, 1.0f * sc, {0.42f, 0.58f, 0.72f, 0.20f * p_alpha}, 32);
                    }
                    // Subtle radar crosshairs
                    ui.line(cx_m - rad * 0.88f, cy_m, cx_m + rad * 0.88f, cy_m, 1.0f * sc, {0.45f, 0.60f, 0.75f, 0.16f * p_alpha});
                    ui.line(cx_m, cy_m - rad * 0.88f, cx_m, cy_m + rad * 0.88f, 1.0f * sc, {0.45f, 0.60f, 0.75f, 0.16f * p_alpha});

                    // Rotate world relative to player yaw so "up" on minimap is always forward!
                    const f32 cyaw = std::cos(minimap_player_yaw_);
                    const f32 syaw = std::sin(minimap_player_yaw_);

                    // Player view FOV cone (upward)
                    const f32 cone_l = rad * 0.42f;
                    const f32 cone_w = rad * 0.24f;
                    ui.line(cx_m, cy_m, cx_m - cone_w, cy_m - cone_l, 1.2f * sc, ui_alpha(w.accent, 0.45f * p_alpha));
                    ui.line(cx_m, cy_m, cx_m + cone_w, cy_m - cone_l, 1.2f * sc, ui_alpha(w.accent, 0.45f * p_alpha));

                    // North indicator on rim
                    {
                        const f32 nx_d = -syaw;
                        const f32 ny_d = -cyaw;
                        const f32 cfs = std::max(9.0f, 10.5f * sc);
                        const f32 n_px = cx_m + nx_d * (rad - 10.0f * sc);
                        const f32 n_py = cy_m + ny_d * (rad - 10.0f * sc);
                        ui.circle_filled(n_px, n_py, 7.5f * sc, {0.06f, 0.08f, 0.12f, 0.90f * p_alpha}, 12);
                        const f32 nw = ui.measure_text("N", cfs);
                        ui.text(n_px - nw * 0.5f, n_py - cfs * 0.5f, "N", cfs, {0.98f, 0.36f, 0.30f, p_alpha});
                    }

                    // Live world entity / enemy / objective blips
                    for (const auto& b : minimap_blips_) {
                        const f32 dx = b.world_pos.x - minimap_player_pos_.x;
                        const f32 dz = b.world_pos.z - minimap_player_pos_.z;
                        // Local right/forward relative to player yaw (forward = (sin(yaw), -cos(yaw)) or (-sin, -cos))
                        const f32 rx_w = dx * cyaw + dz * syaw;
                        const f32 fwd_w = -dx * syaw + dz * cyaw;
                        f32 ux = rx_w / range_m;
                        f32 uy = fwd_w / range_m;
                        const f32 d2 = ux * ux + uy * uy;
                        if (d2 > 0.86f * 0.86f) {
                            if (!b.is_objective) continue;
                            const f32 inv_l = 0.86f / std::sqrt(d2);
                            ux *= inv_l;
                            uy *= inv_l;
                        }
                        const f32 bx = cx_m + ux * rad;
                        const f32 by = cy_m + uy * rad;
                        const f32 br = std::max(2.2f, b.radius * sc);
                        ui.circle_filled(bx, by, br, ui_alpha(b.color, 0.95f * p_alpha), 10);
                        if (b.is_objective) {
                            ui.circle_outline(bx, by, br + 2.5f * sc, 1.2f * sc, ui_alpha(b.color, 0.80f * p_alpha), 12);
                        }
                    }

                    // Crisp Player chevron/dot at center
                    ui.circle_filled(cx_m, cy_m, 4.2f * sc, {0.96f, 0.99f, 1.0f, p_alpha}, 12);
                    ui.line(cx_m, cy_m - 7.5f * sc, cx_m - 4.0f * sc, cy_m + 3.0f * sc, 1.6f * sc, ui_alpha(w.accent, p_alpha));
                    ui.line(cx_m, cy_m - 7.5f * sc, cx_m + 4.0f * sc, cy_m + 3.0f * sc, 1.6f * sc, ui_alpha(w.accent, p_alpha));
                }
            } else if (w.kind == WidgetKind::Text) {
                std::string txt;
                if (w.bind == "modal.title") txt = modal_title;
                else if (w.bind == "modal.body") txt = modal_body;
                else if (!w.bind.empty()) txt = bindings.eval_text(w.bind);
                if (txt.empty()) txt = w.label;
                const f32 fs = std::max(10.0f, w.font_size * sc);
                // Simple word-wrap inside r.z for multi-line modal descriptions
                if (w.w > 40.0f && ui.measure_text(txt, fs) > r.z) {
                    f32 cy = r.y;
                    usize pos = 0;
                    while (pos < txt.size() && cy + fs <= r.y + r.w + fs) {
                        usize best = pos;
                        usize cur = pos;
                        while (cur < txt.size()) {
                            usize nxt = txt.find(' ', cur);
                            if (nxt == std::string::npos) nxt = txt.size();
                            const std::string_view cand(txt.data() + pos, nxt - pos);
                            if (ui.measure_text(cand, fs) <= r.z || best == pos) {
                                best = nxt;
                                cur = (nxt < txt.size()) ? nxt + 1 : nxt;
                            } else {
                                break;
                            }
                        }
                        const std::string_view line(txt.data() + pos, best - pos);
                        ui.text(r.x, cy, line, fs, ui_alpha(w.color, p_alpha));
                        cy += fs * 1.45f;
                        pos = (best < txt.size() && txt[best] == ' ') ? best + 1 : best;
                    }
                } else {
                    const f32 tw = ui.measure_text(txt, fs);
                    const f32 tx = std::floor((w.align_center ? (r.x + (r.z - tw) * 0.5f) : r.x) + 0.5f);
                    const f32 ty = std::floor(r.y + std::max(0.0f, (r.w - fs) * 0.5f) + 0.5f);
                    // AAA optical 1px text drop shadow for guaranteed readability over bright 3D highlights
                    ui.text(tx + 1.0f, ty + 1.0f, txt, fs, {0.0f, 0.0f, 0.0f, 0.88f * p_alpha});
                    ui.text(tx, ty, txt, fs, ui_alpha(w.color, p_alpha));
                }
            } else if (w.kind == WidgetKind::Image) {
                // Live Dynamic PNG/JPG/BMP/TGA Image Slot (data-nova-img="bp.WeaponIcon")
                std::string img_path = !w.bind.empty() ? bindings.eval_image(w.bind) : std::string{};
                if (img_path.empty()) img_path = w.fallback_path;
                if (const CachedImage* ci = resolve_dynamic_image(img_path)) {
                    draw_fitted_image(ui, *ci, r.x, r.y, r.z, r.w, w.image_fit, p_alpha);
                } else if (w.uv_normal.valid()) {
                    ui.textured_rect_uv(r.x, r.y, r.z, r.w, atlas_tex_,
                                        w.uv_normal.u0, w.uv_normal.v0, w.uv_normal.u1, w.uv_normal.v1,
                                        {1.0f, 1.0f, 1.0f, p_alpha});
                }
            } else if (w.kind == WidgetKind::NotifyFeed) {
                // Live Stacked World Notification Feed (Toasts / Killfeed / Achievements)
                const std::string want_ch = w.bind.empty() ? std::string("toast") : w.bind;
                const f32 step_y = (w.h + w.item_gap) * sc;
                int drawn = 0;
                for (const auto& n : notifications_) {
                    if (want_ch != "*" && n.channel != want_ch) continue;
                    if (drawn >= static_cast<int>(w.max_items)) break;

                    const f32 in_t = std::clamp(n.age_s / 0.22f, 0.0f, 1.0f);
                    const f32 ease_in = 1.0f - (1.0f - in_t) * (1.0f - in_t) * (1.0f - in_t);
                    const f32 fade_out = (n.age_s > n.duration_s)
                                             ? std::clamp(1.0f - (n.age_s - n.duration_s) / 0.35f, 0.0f, 1.0f)
                                             : 1.0f;
                    const f32 na = p_alpha * ease_in * fade_out;
                    if (na <= 0.01f) continue;

                    const f32 slide_dir = (w.anchor_x >= 0.5f) ? 1.0f : -1.0f;
                    const f32 nx = r.x + slide_dir * (1.0f - ease_in) * 42.0f * sc;
                    const f32 ny = r.y + (w.stack_up ? -static_cast<f32>(drawn) * step_y : static_cast<f32>(drawn) * step_y);
                    const f32 nw = r.z;
                    const f32 nh = r.w;

                    if (w.uv_normal.valid()) {
                        ui.textured_rect_uv(nx, ny, nw, nh, atlas_tex_,
                                            w.uv_normal.u0, w.uv_normal.v0, w.uv_normal.u1, w.uv_normal.v1,
                                            {1.0f, 1.0f, 1.0f, na});
                    } else {
                        ui.rect_rounded(nx, ny, nw, nh, 6.0f * sc,
                                        {0.055f, 0.072f, 0.102f, 0.90f * na},
                                        ui_alpha(n.accent, 0.72f * na), 1.2f * sc);
                        // Crisp left accent bar
                        ui.rect_rounded(nx + 2.0f * sc, ny + 4.0f * sc, 3.5f * sc, std::max(4.0f, nh - 8.0f * sc),
                                        2.0f * sc, ui_alpha(n.accent, na));
                    }

                    f32 tx = nx + 14.0f * sc;
                    if (!n.icon_path.empty()) {
                        if (const CachedImage* ci = resolve_dynamic_image(n.icon_path)) {
                            const f32 isz = std::min(nh - 14.0f * sc, 44.0f * sc);
                            if (isz > 8.0f) {
                                draw_fitted_image(ui, *ci, tx, ny + (nh - isz) * 0.5f, isz, isz, 0u, na);
                                tx += isz + 10.0f * sc;
                            }
                        }
                    }

                    const f32 tfs = std::max(11.0f, w.font_size * sc);
                    const f32 sfs = std::max(9.5f, tfs * 0.78f);
                    const bool has_sub = !n.subtitle.empty();
                    const f32 ty_title = has_sub ? (ny + nh * 0.22f) : (ny + (nh - tfs) * 0.5f);
                    ui.text(tx + 1.0f, ty_title + 1.0f, n.title, tfs, {0.0f, 0.0f, 0.0f, 0.85f * na});
                    ui.text(tx, ty_title, n.title, tfs, ui_alpha(w.color, na));
                    if (has_sub) {
                        const f32 ty_sub = ty_title + tfs * 1.22f;
                        ui.text(tx + 1.0f, ty_sub + 1.0f, n.subtitle, sfs, {0.0f, 0.0f, 0.0f, 0.75f * na});
                        ui.text(tx, ty_sub, n.subtitle, sfs, {0.76f, 0.80f, 0.86f, 0.92f * na});
                    }

                    // Remaining-time thin progress accent bar along the bottom edge
                    const f32 rem = std::clamp(1.0f - n.age_s / std::max(n.duration_s, 0.1f), 0.0f, 1.0f);
                    if (rem > 0.01f) {
                        ui.rect_rounded(nx + 4.0f * sc, ny + nh - 3.5f * sc,
                                        std::max(2.0f, (nw - 8.0f * sc) * rem), 2.5f * sc,
                                        1.2f * sc, ui_alpha(n.accent, 0.88f * na));
                    }
                    ++drawn;
                }
            }
            // Note: WidgetKind::WorldMarker is a reusable template drawn below for each submitted WorldMarkerInstance.
            // Crisp pulsing Gamepad / Keyboard Spatial Focus Ring
            if (interactable && pad_focus_ring_ && focused_idx_ == i) {
                const f32 pulse = 0.65f + 0.35f * std::sin(caret_time_ * 6.5f);
                const f32 pad_r = 3.0f * sc + pulse * 1.5f * sc;
                const math::Vec4 ring_col = ui_alpha(w.accent, (0.68f + 0.30f * pulse) * p_alpha);
                ui.rect_rounded(r.x - pad_r, r.y - pad_r, r.z + pad_r * 2.0f, r.w + pad_r * 2.0f,
                                6.0f * sc, {0.0f, 0.0f, 0.0f, 0.0f}, ring_col, 2.0f * sc);
            }
        }
    }

    // ---- Pass 3: 3D World-Space UI Markers (WorldToScreen projected onto HTML template cards!) ----
    if (has_world_camera_ && !world_markers_.empty() && open_anim_ > 0.01f) {
        auto find_marker_template = [&](std::string_view tpl) -> const Widget* {
            const Widget* fallback_w = nullptr;
            for (const Widget& w : widgets_) {
                if (w.kind != WidgetKind::WorldMarker) continue;
                if (!fallback_w) fallback_w = &w;
                if (w.bind == tpl || w.id == tpl) return &w;
            }
            return fallback_w;
        };

        for (const WorldMarkerInstance& m : world_markers_) {
            const math::Vec3 dvec{m.world_pos.x - world_cam_pos_.x,
                                  m.world_pos.y - world_cam_pos_.y,
                                  m.world_pos.z - world_cam_pos_.z};
            const f32 dist_m = std::sqrt(dvec.x * dvec.x + dvec.y * dvec.y + dvec.z * dvec.z);
            if (m.max_distance_m > 0.5f && dist_m > m.max_distance_m) continue;

            math::Vec2 sp{};
            if (!project_world_point(m.world_pos, ox, oy, sw, sh, sp, m.clamp_to_edge)) continue;

            const f32 dist_fade = (m.max_distance_m > 5.0f && dist_m > m.max_distance_m * 0.82f)
                                      ? std::clamp(1.0f - (dist_m - m.max_distance_m * 0.82f) / (m.max_distance_m * 0.18f), 0.0f, 1.0f)
                                      : 1.0f;
            const f32 ma = open_anim_ * dist_fade;
            if (ma <= 0.01f) continue;

            const Widget* tpl = find_marker_template(m.template_name);
            const f32 mw = (tpl && tpl->w > 10.0f ? tpl->w : 210.0f) * sc;
            const f32 mh = (tpl && tpl->h > 10.0f ? tpl->h : 44.0f) * sc;
            const f32 mx0 = std::floor(sp.x - mw * 0.5f + 0.5f);
            const f32 my0 = std::floor(sp.y - mh - 8.0f * sc + 0.5f);

            if (tpl && tpl->uv_normal.valid()) {
                ui.textured_rect_uv(mx0, my0, mw, mh, atlas_tex_,
                                    tpl->uv_normal.u0, tpl->uv_normal.v0, tpl->uv_normal.u1, tpl->uv_normal.v1,
                                    {1.0f, 1.0f, 1.0f, ma});
            } else {
                ui.rect_rounded(mx0, my0, mw, mh, 6.0f * sc,
                                {0.048f, 0.064f, 0.092f, 0.86f * ma},
                                ui_alpha(m.accent, 0.75f * ma), 1.2f * sc);
            }
            // Small downward pointer diamond anchored on the exact projected 3D point
            ui.circle_filled(sp.x, sp.y, 3.2f * sc, ui_alpha(m.accent, ma), 10);

            f32 tx = mx0 + 10.0f * sc;
            if (!m.icon_path.empty()) {
                if (const CachedImage* ci = resolve_dynamic_image(m.icon_path)) {
                    const f32 isz = std::min(mh - 12.0f * sc, 28.0f * sc);
                    if (isz > 6.0f) {
                        draw_fitted_image(ui, *ci, tx, my0 + (mh - isz) * 0.5f, isz, isz, 0u, ma);
                        tx += isz + 8.0f * sc;
                    }
                }
            }

            const f32 tfs = std::max(10.5f, (tpl ? tpl->font_size : 14.0f) * sc);
            const math::Vec4 tcol = tpl ? tpl->color : math::Vec4{0.94f, 0.96f, 1.0f, 1.0f};
            const bool has_bar = (m.progress01 >= 0.0f);
            const f32 ty = has_bar ? (my0 + 6.0f * sc) : (my0 + (mh - tfs) * 0.5f);
            ui.text(tx + 1.0f, ty + 1.0f, m.title, tfs, {0.0f, 0.0f, 0.0f, 0.85f * ma});
            ui.text(tx, ty, m.title, tfs, ui_alpha(tcol, ma));

            if (m.show_distance) {
                char dbuf[24];
                std::snprintf(dbuf, sizeof(dbuf), "%.0fm", static_cast<double>(dist_m));
                const f32 dfs = std::max(9.5f, tfs * 0.82f);
                const f32 dw = ui.measure_text(dbuf, dfs);
                ui.text(mx0 + mw - dw - 10.0f * sc, ty + (tfs - dfs) * 0.5f, dbuf, dfs, ui_alpha(m.accent, ma));
            }
            if (has_bar) {
                const f32 bx = tx;
                const f32 bw = std::max(24.0f, mx0 + mw - tx - 10.0f * sc);
                const f32 bh = std::max(4.0f, 5.0f * sc);
                const f32 by = my0 + mh - bh - 7.0f * sc;
                const f32 t = std::clamp(m.progress01, 0.0f, 1.0f);
                ui.rect_rounded(bx, by, bw, bh, bh * 0.5f, {0.02f, 0.03f, 0.04f, 0.72f * ma});
                if (t > 0.01f) {
                    const math::Vec4 bcol = t < 0.25f ? math::Vec4{0.95f, 0.28f, 0.24f, ma} : ui_alpha(m.accent, ma);
                    ui.rect_rounded(bx, by, std::max(2.0f, bw * t), bh, bh * 0.5f, bcol);
                }
            }
        }
    }
    // Cinematic Crimson Damage Vignette Flash (triggered via trigger_damage_flash on player hit)
    if (damage_flash_ > 0.01f) {
        const f32 df = std::clamp(damage_flash_, 0.0f, 1.0f);
        const f32 edge_w = sw * 0.14f;
        const f32 edge_h = sh * 0.16f;
        const math::Vec4 red_hi{0.82f, 0.08f, 0.08f, 0.48f * df};
        const math::Vec4 red_lo{0.82f, 0.08f, 0.08f, 0.0f};
        ui.rect_gradient_h(ox, oy, edge_w, sh, red_hi, red_lo);
        ui.rect_gradient_h(ox + sw - edge_w, oy, edge_w, sh, red_lo, red_hi);
        ui.rect_gradient(ox, oy, sw, edge_h, red_hi, red_lo);
        ui.rect_gradient(ox, oy + sh - edge_h, sw, edge_h, red_lo, red_hi);
    }
    if (interactive && focused_idx_ != prev_focus && focused_idx_ >= 0) {
        play_sfx(SfxEvent::Hover);
    }
    if (pushed_clip) ui.pop_clip();
}

WebUiRuntime::LayoutEditResult WebUiRuntime::update_and_draw_layout_editor(UiOverlay& ui, const platform::Input& input,
                                                                           u32 screen_w, u32 screen_h, bool allow_input) {
    LayoutEditResult res{};
    if (!loaded_) return res;

    const bool has_region = region.z > 1.0f && region.w > 1.0f;
    const bool has_clip = clip_region.z > 1.0f && clip_region.w > 1.0f;
    const f32 ox = has_region ? region.x : 0.0f;
    const f32 oy = has_region ? region.y : 0.0f;
    const f32 sw = has_region ? region.z : static_cast<f32>(std::max(screen_w, 1u));
    const f32 sh = has_region ? region.w : static_cast<f32>(std::max(screen_h, 1u));
    const f32 sc = std::min(sw / design_w_, sh / design_h_);
    const f32 inv_sc = 1.0f / std::max(sc, 1e-4f);
    const f32 extra_w = sw - design_w_ * sc;
    const f32 extra_h = sh - design_h_ * sc;

    const f32 cx_lo = has_clip ? clip_region.x : ox;
    const f32 cy_lo = has_clip ? clip_region.y : oy;
    const f32 cx_hi = has_clip ? (clip_region.x + clip_region.z) : (ox + sw);
    const f32 cy_hi = has_clip ? (clip_region.y + clip_region.w) : (oy + sh);

    auto map_rect = [&](const Widget& w) -> math::Vec4 {
        const f32 ax = ox + extra_w * w.anchor_x;
        const f32 ay = oy + extra_h * w.anchor_y;
        return {std::floor(ax + w.x * sc + 0.5f),
                std::floor(ay + w.y * sc + 0.5f),
                std::max(8.0f, std::floor(w.w * sc + 0.5f)),
                std::max(8.0f, std::floor(w.h * sc + 0.5f))};
    };

    auto widget_visible = [&](const Widget& w) -> bool {
        if (w.is_backdrop) return false;
        auto it = panel_open_.find(w.panel);
        return (it != panel_open_.end() && it->second);
    };

    const f32 mx = input.mouse_x();
    const f32 my = input.mouse_y();
    const bool in_region = (mx >= cx_lo && mx <= cx_hi && my >= cy_lo && my <= cy_hi);
    const bool lmb_press = allow_input && in_region && input.was_pressed(platform::MouseButton::Left);
    const bool lmb_down = allow_input && input.is_down(platform::MouseButton::Left);
    const bool shift_held = input.is_down(platform::Key::LeftShift) || input.is_down(platform::Key::RightShift);
    const bool alt_held = input.is_down(platform::Key::LeftAlt) || input.is_down(platform::Key::RightAlt);
    const bool ctrl_held = input.is_down(platform::Key::LeftCtrl) || input.is_down(platform::Key::RightCtrl);

    if (!lmb_down) {
        edit_drag_mode_ = 0;
        edit_drag_undo_committed_ = false;
    }

    // Keyboard Undo (Ctrl+Z), Redo (Ctrl+Y / Ctrl+Shift+Z), Delete & Arrow-key nudging
    if (allow_input && edit_drag_mode_ == 0) {
        if (ctrl_held && !shift_held && input.was_pressed(platform::Key::Z)) {
            if (undo_layout_edit()) res.modified = true;
        } else if (ctrl_held && (input.was_pressed(platform::Key::Y) || (shift_held && input.was_pressed(platform::Key::Z)))) {
            if (redo_layout_edit()) res.modified = true;
        } else if (edit_selected_idx_ >= 0 && edit_selected_idx_ < static_cast<int>(widgets_.size())) {
            if (input.was_pressed(platform::Key::Delete)) {
                if (remove_widget(edit_selected_idx_)) res.modified = true;
            } else {
                const f32 step = shift_held ? 10.0f : 1.0f;
                f32 nx = 0.0f, ny = 0.0f;
                if (input.was_pressed_or_repeat(platform::Key::Left)) nx -= step;
                if (input.was_pressed_or_repeat(platform::Key::Right)) nx += step;
                if (input.was_pressed_or_repeat(platform::Key::Up)) ny -= step;
                if (input.was_pressed_or_repeat(platform::Key::Down)) ny += step;
                if (nx != 0.0f || ny != 0.0f) {
                    push_layout_undo();
                    Widget& sw_w = widgets_[static_cast<usize>(edit_selected_idx_)];
                    sw_w.x = std::round((sw_w.x + nx) * 2.0f) * 0.5f;
                    sw_w.y = std::round((sw_w.y + ny) * 2.0f) * 0.5f;
                    layout_dirty_ = true;
                    res.modified = true;
                }
            }
        }
    }

    // Helper: 8 handle screen centers (2=NW, 3=N, 4=NE, 5=E, 6=SE, 7=S, 8=SW, 9=W)
    auto handle_pos = [](const math::Vec4& r, int mode) -> math::Vec2 {
        const f32 xm = r.x + r.z * 0.5f;
        const f32 ym = r.y + r.w * 0.5f;
        switch (mode) {
        case 2: return {r.x, r.y};
        case 3: return {xm, r.y};
        case 4: return {r.x + r.z, r.y};
        case 5: return {r.x + r.z, ym};
        case 6: return {r.x + r.z, r.y + r.w};
        case 7: return {xm, r.y + r.w};
        case 8: return {r.x, r.y + r.w};
        case 9: return {r.x, ym};
        default: return {xm, ym};
        }
    };
    auto handle_cursor = [](int mode) -> platform::CursorShape {
        switch (mode) {
        case 1: return platform::CursorShape::Move;
        case 2: case 6: return platform::CursorShape::ResizeNWSE;
        case 4: case 8: return platform::CursorShape::ResizeNESW;
        case 3: case 7: return platform::CursorShape::ResizeNS;
        case 5: case 9: return platform::CursorShape::ResizeEW;
        default: return platform::CursorShape::Arrow;
        }
    };

    // Hit-test 8 handles of currently selected widget FIRST
    int hover_handle = 0;
    const f32 h_hit = 8.0f;
    if (allow_input && in_region && edit_selected_idx_ >= 0 &&
        edit_selected_idx_ < static_cast<int>(widgets_.size()) &&
        widget_visible(widgets_[static_cast<usize>(edit_selected_idx_)])) {
        const math::Vec4 sr = map_rect(widgets_[static_cast<usize>(edit_selected_idx_)]);
        for (int hm = 2; hm <= 9; ++hm) {
            const math::Vec2 hp = handle_pos(sr, hm);
            if (std::abs(mx - hp.x) <= h_hit && std::abs(my - hp.y) <= h_hit) {
                hover_handle = hm;
                break;
            }
        }
    }

    // Hit-test widgets (prefer topmost / smallest area non-static control so inner buttons/bars beat background cards!)
    int hover_idx = -1;
    if (allow_input && in_region && hover_handle == 0) {
        f32 best_score = 1.0e30f;
        for (int i = 0; i < static_cast<int>(widgets_.size()); ++i) {
            const Widget& w = widgets_[static_cast<usize>(i)];
            if (!widget_visible(w)) continue;
            const math::Vec4 r = map_rect(w);
            if (mx >= r.x && mx <= r.x + r.z && my >= r.y && my <= r.y + r.w) {
                // Static cards get higher score penalty so interactive controls on top always win selection
                const f32 area = r.z * r.w * (w.kind == WidgetKind::Static ? 8.0f : 1.0f);
                if (area <= best_score) {
                    best_score = area;
                    hover_idx = i;
                }
            }
        }
    }

    // Start Move or Handle-Resize drag (capture pre-drag snapshot lazily — only commits to Undo when actually moved!)
    if (lmb_press) {
        if (hover_handle >= 2 && edit_selected_idx_ >= 0) {
            const Widget& sw_w = widgets_[static_cast<usize>(edit_selected_idx_)];
            edit_drag_pre_snap_ = widgets_;
            edit_drag_undo_committed_ = false;
            edit_drag_mode_ = hover_handle;
            edit_drag_mx0_ = mx;
            edit_drag_my0_ = my;
            edit_orig_x_ = sw_w.x;
            edit_orig_y_ = sw_w.y;
            edit_orig_w_ = sw_w.w;
            edit_orig_h_ = sw_w.h;
        } else if (hover_idx >= 0) {
            edit_selected_idx_ = hover_idx;
            const Widget& sw_w = widgets_[static_cast<usize>(edit_selected_idx_)];
            edit_drag_pre_snap_ = widgets_;
            edit_drag_undo_committed_ = false;
            edit_drag_mode_ = 1;
            edit_drag_mx0_ = mx;
            edit_drag_my0_ = my;
            edit_orig_x_ = sw_w.x;
            edit_orig_y_ = sw_w.y;
            edit_orig_w_ = sw_w.w;
            edit_orig_h_ = sw_w.h;
        } else {
            edit_selected_idx_ = -1;
            edit_drag_mode_ = 0;
            edit_drag_undo_committed_ = false;
        }
    }

    // Active drag update with smart alignment snapping + Shift 8px grid snap
    bool snapped_x = false, snapped_y = false;
    f32 snap_line_x = 0.0f, snap_line_y = 0.0f;
    if (edit_drag_mode_ > 0 && lmb_down && edit_selected_idx_ >= 0 &&
        edit_selected_idx_ < static_cast<int>(widgets_.size())) {
        Widget& w = widgets_[static_cast<usize>(edit_selected_idx_)];
        const f32 prev_x = w.x, prev_y = w.y, prev_w = w.w, prev_h = w.h;
        const f32 ddx = (mx - edit_drag_mx0_) * inv_sc;
        const f32 ddy = (my - edit_drag_my0_) * inv_sc;
        const f32 kMinW = 16.0f, kMinH = 12.0f;

        auto grid_snap = [&](f32 v) { return shift_held ? (std::round(v / 8.0f) * 8.0f) : std::round(v); };

        if (edit_drag_mode_ == 1) {
            f32 nx = grid_snap(edit_orig_x_ + ddx);
            f32 ny = grid_snap(edit_orig_y_ + ddy);
            // Smart alignment snap to canvas center + other visible widgets' edges (hold Alt to disable)
            if (!alt_held && !shift_held) {
                constexpr f32 kSnapTol = 6.0f;
                const f32 cx_cand = nx + w.w * 0.5f;
                const f32 cy_cand = ny + w.h * 0.5f;
                if (std::abs(cx_cand - design_w_ * 0.5f) <= kSnapTol) {
                    nx = design_w_ * 0.5f - w.w * 0.5f;
                    snapped_x = true;
                    snap_line_x = ox + extra_w * w.anchor_x + (design_w_ * 0.5f) * sc;
                }
                if (std::abs(cy_cand - design_h_ * 0.5f) <= kSnapTol) {
                    ny = design_h_ * 0.5f - w.h * 0.5f;
                    snapped_y = true;
                    snap_line_y = oy + extra_h * w.anchor_y + (design_h_ * 0.5f) * sc;
                }
                for (int oi = 0; oi < static_cast<int>(widgets_.size()); ++oi) {
                    if (oi == edit_selected_idx_) continue;
                    const Widget& o = widgets_[static_cast<usize>(oi)];
                    if (!widget_visible(o) || o.panel != w.panel) continue;
                    if (!snapped_x) {
                        if (std::abs(nx - o.x) <= kSnapTol) {
                            nx = o.x; snapped_x = true; snap_line_x = ox + extra_w * o.anchor_x + o.x * sc;
                        } else if (std::abs((nx + w.w) - (o.x + o.w)) <= kSnapTol) {
                            nx = o.x + o.w - w.w; snapped_x = true; snap_line_x = ox + extra_w * o.anchor_x + (o.x + o.w) * sc;
                        }
                    }
                    if (!snapped_y) {
                        if (std::abs(ny - o.y) <= kSnapTol) {
                            ny = o.y; snapped_y = true; snap_line_y = oy + extra_h * o.anchor_y + o.y * sc;
                        } else if (std::abs((ny + w.h) - (o.y + o.h)) <= kSnapTol) {
                            ny = o.y + o.h - w.h; snapped_y = true; snap_line_y = oy + extra_h * o.anchor_y + (o.y + o.h) * sc;
                        }
                    }
                }
            }
            w.x = nx;
            w.y = ny;
        } else {
            f32 x0 = edit_orig_x_, y0 = edit_orig_y_;
            f32 x1 = edit_orig_x_ + edit_orig_w_, y1 = edit_orig_y_ + edit_orig_h_;
            const bool mv_l = (edit_drag_mode_ == 2 || edit_drag_mode_ == 8 || edit_drag_mode_ == 9);
            const bool mv_r = (edit_drag_mode_ == 4 || edit_drag_mode_ == 5 || edit_drag_mode_ == 6);
            const bool mv_t = (edit_drag_mode_ == 2 || edit_drag_mode_ == 3 || edit_drag_mode_ == 4);
            const bool mv_b = (edit_drag_mode_ == 6 || edit_drag_mode_ == 7 || edit_drag_mode_ == 8);
            if (mv_l) x0 = std::min(x1 - kMinW, grid_snap(edit_orig_x_ + ddx));
            if (mv_r) x1 = std::max(x0 + kMinW, grid_snap(edit_orig_x_ + edit_orig_w_ + ddx));
            if (mv_t) y0 = std::min(y1 - kMinH, grid_snap(edit_orig_y_ + ddy));
            if (mv_b) y1 = std::max(y0 + kMinH, grid_snap(edit_orig_y_ + edit_orig_h_ + ddy));
            w.x = x0;
            w.y = y0;
            w.w = x1 - x0;
            w.h = y1 - y0;
        }
        const bool moved_any = (std::abs(w.x - prev_x) > 1e-3f || std::abs(w.y - prev_y) > 1e-3f ||
                                std::abs(w.w - prev_w) > 1e-3f || std::abs(w.h - prev_h) > 1e-3f);
        if (moved_any) {
            if (!edit_drag_undo_committed_) {
                layout_undo_.push_back(edit_drag_pre_snap_);
                layout_redo_.clear();
                if (layout_undo_.size() > 64u) layout_undo_.erase(layout_undo_.begin());
                edit_drag_undo_committed_ = true;
            }
            layout_dirty_ = true;
            res.modified = true;
        }
    }

    // ---- Draw Visual Layout Editor Overlay ----
    const bool pushed_ed_clip = has_region || has_clip;
    if (has_clip) ui.push_clip(clip_region.x, clip_region.y, clip_region.z, clip_region.w);
    else if (has_region) ui.push_clip(ox, oy, sw, sh);

    // Subtle canvas edit border (no intrusive bottom banner covering bottom-anchored HUD widgets!)
    ui.rect_outline(ox + 1.0f, oy + 1.0f, sw - 2.0f, sh - 2.0f, 1.5f, {0.22f, 0.86f, 0.96f, 0.42f});

    // Faint outlines on all visible widgets + hover highlight
    for (int i = 0; i < static_cast<int>(widgets_.size()); ++i) {
        const Widget& w = widgets_[static_cast<usize>(i)];
        if (!widget_visible(w)) continue;
        const math::Vec4 r = map_rect(w);
        if (i == edit_selected_idx_) continue;
        const bool hov = (i == hover_idx && edit_drag_mode_ == 0);
        ui.rect_outline(r.x, r.y, r.z, r.w, hov ? 1.5f : 1.0f,
                        hov ? math::Vec4{0.98f, 0.78f, 0.28f, 0.88f}
                            : math::Vec4{0.48f, 0.64f, 0.82f, 0.24f});
    }

    // Smart alignment snap lines
    if (snapped_x) ui.line(snap_line_x, oy, snap_line_x, oy + sh, 1.2f, {0.98f, 0.36f, 0.58f, 0.90f});
    if (snapped_y) ui.line(ox, snap_line_y, ox + sw, snap_line_y, 1.2f, {0.98f, 0.36f, 0.58f, 0.90f});

    // Selected widget gizmo: cyan frame + 8 handles + anchor pin + live coordinate badge
    if (edit_selected_idx_ >= 0 && edit_selected_idx_ < static_cast<int>(widgets_.size()) &&
        widget_visible(widgets_[static_cast<usize>(edit_selected_idx_)])) {
        const Widget& w = widgets_[static_cast<usize>(edit_selected_idx_)];
        const math::Vec4 r = map_rect(w);
        const math::Vec4 col_sel{0.22f, 0.88f, 0.98f, 0.98f};
        const math::Vec4 col_anc{0.98f, 0.78f, 0.24f, 0.92f};

        // Anchor crosshair pin + subtle tether line
        const f32 pin_x = ox + sw * w.anchor_x;
        const f32 pin_y = oy + sh * w.anchor_y;
        const f32 wcx = r.x + r.z * 0.5f;
        const f32 wcy = r.y + r.w * 0.5f;
        ui.line(pin_x, pin_y, wcx, wcy, 1.0f, {0.98f, 0.78f, 0.24f, 0.38f});
        ui.circle_filled(pin_x, pin_y, 5.0f, col_anc, 12);
        ui.circle_outline(pin_x, pin_y, 8.5f, 1.2f, col_anc, 16);

        // Main selection outline
        ui.rect_outline(r.x, r.y, r.z, r.w, 1.8f, col_sel);

        // 8 resize handles
        for (int hm = 2; hm <= 9; ++hm) {
            const math::Vec2 hp = handle_pos(r, hm);
            const bool active_h = (edit_drag_mode_ == hm) || (edit_drag_mode_ == 0 && hover_handle == hm);
            const f32 hs = active_h ? 5.0f : 3.8f;
            ui.rect_rounded(hp.x - hs, hp.y - hs, hs * 2.0f, hs * 2.0f, 1.5f,
                            active_h ? col_anc : math::Vec4{0.96f, 0.98f, 1.0f, 1.0f}, col_sel, 1.2f);
        }

        // Live dimension & ID badge above widget
        char bbuf[128];
        std::snprintf(bbuf, sizeof(bbuf), "%s [%s]  %.0fx%.0f  @ (%.0f, %.0f)",
                      w.id.empty() ? "widget" : w.id.c_str(), widget_kind_name(w.kind),
                      static_cast<double>(w.w), static_cast<double>(w.h),
                      static_cast<double>(w.x), static_cast<double>(w.y));
        const f32 bfs = 10.5f;
        const f32 bw = ui.measure_text(bbuf, bfs) + 12.0f;
        const f32 bh = 18.0f;
        const f32 bx = std::clamp(r.x, ox + 4.0f, std::max(ox + 4.0f, ox + sw - bw - 4.0f));
        const f32 by = (r.y - bh - 6.0f >= oy + 4.0f) ? (r.y - bh - 6.0f) : (r.y + r.w + 6.0f);
        ui.rect_rounded(bx, by, bw, bh, 4.0f, {0.04f, 0.06f, 0.09f, 0.92f}, col_sel, 1.0f);
        ui.text(bx + 6.0f, by + 3.5f, bbuf, bfs, {0.92f, 0.97f, 1.0f, 1.0f});
    }

    if (pushed_ed_clip) ui.pop_clip();

    res.selected_idx = edit_selected_idx_;
    res.active_drag = (edit_drag_mode_ > 0);
    res.hovered_any = (edit_drag_mode_ > 0) || (hover_handle >= 2) || (hover_idx >= 0);
    res.cursor = (edit_drag_mode_ > 0) ? handle_cursor(edit_drag_mode_)
                                       : ((hover_handle >= 2) ? handle_cursor(hover_handle)
                                                              : ((hover_idx >= 0) ? platform::CursorShape::Move
                                                                                  : platform::CursorShape::Arrow));
    return res;
}

} // namespace nova::renderer
