#include "nova/anim/anim_io.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nova::anim {
namespace {

// ----------------------------------------------------------------------------- writer ----------
void put_num(std::string& o, f64 v) {
    char buf[40];
    if (std::isnan(v) || std::isinf(v)) v = 0.0;
    std::snprintf(buf, sizeof(buf), "%.9g", v);
    o += buf;
}
void put_str(std::string& o, std::string_view s) {
    o += '"';
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) { /* drop control chars */ }
        else o += c;
    }
    o += '"';
}
std::string hex_guid(u64 g) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%llX", static_cast<unsigned long long>(g));
    return buf;
}

template <class F>
void put_array(std::string& o, usize n, F&& each) {
    o += '[';
    for (usize i = 0; i < n; ++i) { if (i) o += ','; each(i); }
    o += ']';
}

void write_modifier(std::string& o, const FModifier& m) {
    o += "{\"k\":"; put_num(o, static_cast<int>(m.kind));
    o += ",\"mute\":"; o += m.mute ? "true" : "false";
    o += ",\"inf\":"; put_num(o, m.influence);
    if (m.use_range) { o += ",\"r\":["; put_num(o, m.range_start); o += ','; put_num(o, m.range_end); o += ']'; }
    switch (m.kind) {
        case FModifier::Kind::Cycles:
            o += ",\"cm\":["; put_num(o, static_cast<int>(m.before)); o += ','; put_num(o, static_cast<int>(m.after));
            o += ','; put_num(o, m.cycles_before); o += ','; put_num(o, m.cycles_after); o += ']';
            break;
        case FModifier::Kind::Noise:
            o += ",\"nz\":["; put_num(o, m.scale); o += ','; put_num(o, m.strength); o += ','; put_num(o, m.phase);
            o += ','; put_num(o, m.offset); o += ','; put_num(o, m.depth); o += ']';
            break;
        case FModifier::Kind::Stepped:
            o += ",\"st\":["; put_num(o, m.step); o += ','; put_num(o, m.step_offset); o += ']';
            break;
        case FModifier::Kind::Generator:
            o += ",\"gn\":["; for (usize i = 0; i < 4; ++i) { if (i) o += ','; put_num(o, m.coeffs[i]); }
            o += ','; put_num(o, m.additive ? 1 : 0); o += ']';
            break;
        case FModifier::Kind::Limits:
            o += ",\"lm\":["; put_num(o, m.min_x); o += ','; put_num(o, m.max_x); o += ','; put_num(o, m.min_y);
            o += ','; put_num(o, m.max_y); o += ','; put_num(o, m.use_limits); o += ']';
            break;
    }
    o += '}';
}

void write_curve(std::string& o, const FCurve& c, const PropertyRegistry& reg) {
    const PropDesc* d = reg.get(c.prop_id);
    o += "{\"path\":";
    put_str(o, d ? std::string_view(d->path) : std::string_view(c.unresolved_path));
    o += ",\"i\":"; put_num(o, c.array_index);
    if (!c.group.empty()) { o += ",\"group\":"; put_str(o, c.group); }
    o += ",\"extrap\":"; put_num(o, static_cast<int>(c.extrap));
    if (c.mute) o += ",\"mute\":true";
    if (c.lock) o += ",\"lock\":true";
    const usize n = c.keys.size();
    o += ",\"co\":"; put_array(o, n * 2, [&](usize i) { put_num(o, i % 2 ? c.keys[i / 2].co.y : c.keys[i / 2].co.x); });
    o += ",\"hl\":"; put_array(o, n * 2, [&](usize i) { put_num(o, i % 2 ? c.keys[i / 2].handle_left.y : c.keys[i / 2].handle_left.x); });
    o += ",\"hr\":"; put_array(o, n * 2, [&](usize i) { put_num(o, i % 2 ? c.keys[i / 2].handle_right.y : c.keys[i / 2].handle_right.x); });
    o += ",\"ht\":"; put_array(o, n * 2, [&](usize i) { put_num(o, static_cast<int>(i % 2 ? c.keys[i / 2].h_right : c.keys[i / 2].h_left)); });
    o += ",\"ip\":"; put_array(o, n, [&](usize i) { put_num(o, static_cast<int>(c.keys[i].interp)); });
    o += ",\"ez\":"; put_array(o, n, [&](usize i) { put_num(o, static_cast<int>(c.keys[i].easing)); });
    o += ",\"kt\":"; put_array(o, n, [&](usize i) { put_num(o, static_cast<int>(c.keys[i].type)); });
    bool custom = false;
    for (const Keyframe& k : c.keys) custom |= (k.back != 1.70158f || k.amplitude != 0.8f || k.period != 4.1f);
    if (custom) {
        o += ",\"bap\":"; put_array(o, n * 3, [&](usize i) {
            const Keyframe& k = c.keys[i / 3];
            put_num(o, (i % 3 == 0) ? k.back : (i % 3 == 1) ? k.amplitude : k.period);
        });
    }
    o += ",\"mods\":"; put_array(o, c.modifiers.size(), [&](usize i) { write_modifier(o, c.modifiers[i]); });
    o += '}';
}

// ----------------------------------------------------------------------------- parser ----------
struct JVal {
    enum class T : u8 { Null, Bool, Num, Str, Arr, Obj } t = T::Null;
    bool b = false;
    f64 n = 0.0;
    std::string s;
    std::vector<JVal> a;
    std::vector<std::pair<std::string, JVal>> o;

    [[nodiscard]] const JVal* get(std::string_view k) const {
        for (const auto& kv : o) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    [[nodiscard]] f64 num(f64 def = 0.0) const { return t == T::Num ? n : (t == T::Bool ? (b ? 1.0 : 0.0) : def); }
};

struct Parser {
    std::string_view in;
    usize p = 0;
    bool ok = true;
    int depth = 0;

    void ws() { while (p < in.size() && (in[p] == ' ' || in[p] == '\n' || in[p] == '\r' || in[p] == '\t')) ++p; }
    bool eat(char c) { ws(); if (p < in.size() && in[p] == c) { ++p; return true; } return false; }

    std::string str() {
        std::string r;
        if (!eat('"')) { ok = false; return r; }
        while (p < in.size() && in[p] != '"') {
            if (in[p] == '\\' && p + 1 < in.size()) {
                ++p;
                const char e = in[p];
                r += (e == 'n') ? '\n' : (e == 't') ? '\t' : e; // \uXXXX is not produced by the writer
            } else r += in[p];
            ++p;
        }
        if (p >= in.size()) { ok = false; return r; }
        ++p;
        return r;
    }

    JVal val() {
        JVal v;
        if (++depth > 64) { ok = false; return v; }
        ws();
        if (p >= in.size()) { ok = false; --depth; return v; }
        const char c = in[p];
        if (c == '{') {
            ++p; v.t = JVal::T::Obj;
            if (!eat('}')) {
                do {
                    ws();
                    std::string k = str();
                    if (!ok || !eat(':')) { ok = false; break; }
                    JVal c2 = val();
                    if (!ok) break;
                    v.o.emplace_back(std::move(k), std::move(c2));
                } while (eat(','));
                if (ok && !eat('}')) ok = false;
            }
        } else if (c == '[') {
            ++p; v.t = JVal::T::Arr;
            if (!eat(']')) {
                do {
                    JVal e = val();
                    if (!ok) break;
                    v.a.push_back(std::move(e));
                } while (eat(','));
                if (ok && !eat(']')) ok = false;
            }
        } else if (c == '"') {
            v.t = JVal::T::Str; v.s = str();
        } else if (in.compare(p, 4, "true") == 0) { v.t = JVal::T::Bool; v.b = true; p += 4; }
        else if (in.compare(p, 5, "false") == 0) { v.t = JVal::T::Bool; v.b = false; p += 5; }
        else if (in.compare(p, 4, "null") == 0) { p += 4; }
        else {
            char* end = nullptr;
            const std::string tmp(in.substr(p, 40));
            v.n = std::strtod(tmp.c_str(), &end);
            if (end == tmp.c_str()) { ok = false; }
            else { v.t = JVal::T::Num; p += static_cast<usize>(end - tmp.c_str()); }
        }
        --depth;
        return v;
    }
};

u64 parse_guid(const JVal* v) {
    if (!v || v->t != JVal::T::Str) return 0;
    return std::strtoull(v->s.c_str(), nullptr, 16);
}
template <class E> E enum_in(const JVal* v, E def, int max) {
    if (!v || v->t != JVal::T::Num) return def;
    const int i = static_cast<int>(v->n);
    return (i < 0 || i > max) ? def : static_cast<E>(i);
}
f32 numi(const JVal& arr, usize i, f32 def = 0.0f) { return i < arr.a.size() ? static_cast<f32>(arr.a[i].num(def)) : def; }

FModifier read_modifier(const JVal& j) {
    FModifier m;
    m.kind = enum_in(j.get("k"), FModifier::Kind::Cycles, 4);
    if (const JVal* v = j.get("mute")) m.mute = v->num() != 0.0;
    if (const JVal* v = j.get("inf")) m.influence = static_cast<f32>(v->num(1.0));
    if (const JVal* r = j.get("r")) { m.use_range = true; m.range_start = numi(*r, 0); m.range_end = numi(*r, 1); }
    if (const JVal* v = j.get("cm")) {
        m.before = static_cast<FModifier::CycleMode>(std::clamp(static_cast<int>(numi(*v, 0)), 0, 2));
        m.after = static_cast<FModifier::CycleMode>(std::clamp(static_cast<int>(numi(*v, 1)), 0, 2));
        m.cycles_before = static_cast<i32>(numi(*v, 2)); m.cycles_after = static_cast<i32>(numi(*v, 3));
    }
    if (const JVal* v = j.get("nz")) { m.scale = numi(*v, 0, 1.0f); m.strength = numi(*v, 1, 1.0f); m.phase = numi(*v, 2, 1.0f); m.offset = numi(*v, 3); m.depth = static_cast<i32>(numi(*v, 4)); }
    if (const JVal* v = j.get("st")) { m.step = numi(*v, 0, 2.0f); m.step_offset = numi(*v, 1); }
    if (const JVal* v = j.get("gn")) { for (usize i = 0; i < 4; ++i) m.coeffs[i] = numi(*v, i); m.additive = numi(*v, 4) != 0.0f; }
    if (const JVal* v = j.get("lm")) { m.min_x = numi(*v, 0); m.max_x = numi(*v, 1); m.min_y = numi(*v, 2); m.max_y = numi(*v, 3); m.use_limits = static_cast<u8>(numi(*v, 4)); }
    return m;
}

bool read_curve(const JVal& j, const PropertyRegistry& reg, FCurve& c) {
    const JVal* path = j.get("path");
    const JVal* co = j.get("co");
    if (!path || path->t != JVal::T::Str || !co || co->t != JVal::T::Arr) return false;
    const i32 id = reg.find_id(path->s);
    if (id >= 0) c.prop_id = static_cast<u32>(id);
    else { c.prop_id = FCurve::kUnresolved; c.unresolved_path = path->s; }
    if (const JVal* v = j.get("i")) c.array_index = static_cast<u8>(std::clamp(static_cast<int>(v->num()), 0, 3));
    if (const JVal* v = j.get("group"); v && v->t == JVal::T::Str) c.group = v->s;
    c.extrap = enum_in(j.get("extrap"), Extrapolation::Constant, 1);
    if (const JVal* v = j.get("mute")) c.mute = v->num() != 0.0;
    if (const JVal* v = j.get("lock")) c.lock = v->num() != 0.0;

    const usize n = co->a.size() / 2;
    const JVal* hl = j.get("hl"); const JVal* hr = j.get("hr"); const JVal* ht = j.get("ht");
    const JVal* ip = j.get("ip"); const JVal* ez = j.get("ez"); const JVal* kt = j.get("kt"); const JVal* bap = j.get("bap");
    c.keys.resize(n);
    for (usize i = 0; i < n; ++i) {
        Keyframe& k = c.keys[i];
        k.co = {numi(*co, i * 2), numi(*co, i * 2 + 1)};
        k.handle_left = hl ? math::Vec2{numi(*hl, i * 2, k.co.x - 1.0f), numi(*hl, i * 2 + 1, k.co.y)} : math::Vec2{k.co.x - 1.0f, k.co.y};
        k.handle_right = hr ? math::Vec2{numi(*hr, i * 2, k.co.x + 1.0f), numi(*hr, i * 2 + 1, k.co.y)} : math::Vec2{k.co.x + 1.0f, k.co.y};
        if (ht) {
            k.h_left = static_cast<HandleType>(std::clamp(static_cast<int>(numi(*ht, i * 2, 4)), 0, 4));
            k.h_right = static_cast<HandleType>(std::clamp(static_cast<int>(numi(*ht, i * 2 + 1, 4)), 0, 4));
        }
        if (ip) k.interp = static_cast<Interp>(std::clamp(static_cast<int>(numi(*ip, i, 2)), 0, 12));
        if (ez) k.easing = static_cast<Easing>(std::clamp(static_cast<int>(numi(*ez, i)), 0, 3));
        if (kt) k.type = static_cast<KeyType>(std::clamp(static_cast<int>(numi(*kt, i)), 0, 5));
        if (bap) { k.back = numi(*bap, i * 3, 1.70158f); k.amplitude = numi(*bap, i * 3 + 1, 0.8f); k.period = numi(*bap, i * 3 + 2, 4.1f); }
    }
    c.sort_keys();
    if (const JVal* m = j.get("mods"); m && m->t == JVal::T::Arr)
        for (const JVal& mj : m->a) c.modifiers.push_back(read_modifier(mj));
    return true;
}

} // namespace

// ============================================================================== public API =======
std::string to_json(const AnimLibrary& lib, const PropertyRegistry& reg) {
    std::string o;
    o.reserve(4096);
    o += "{\"fps\":"; put_num(o, lib.time.fps);
    o += ",\"start\":"; put_num(o, lib.time.frame_start);
    o += ",\"end\":"; put_num(o, lib.time.frame_end);
    o += ",\"current\":"; put_num(o, lib.time.current);
    if (lib.time.use_preview) {
        o += ",\"preview\":["; put_num(o, lib.time.preview_start); o += ','; put_num(o, lib.time.preview_end); o += ']';
    }
    o += ",\"markers\":";
    put_array(o, lib.markers.size(), [&](usize i) {
        const Marker& m = lib.markers[i];
        o += "{\"f\":"; put_num(o, m.frame); o += ",\"name\":"; put_str(o, m.name);
        if (m.camera_guid) { o += ",\"camera\":"; put_str(o, hex_guid(m.camera_guid)); }
        o += '}';
    });
    o += ",\"actions\":";
    put_array(o, lib.actions.size(), [&](usize i) {
        const Action& a = lib.actions[i];
        o += "{\"id\":"; put_num(o, static_cast<f64>(a.id)); o += ",\"name\":"; put_str(o, a.name);
        o += ",\"curves\":";
        put_array(o, a.curves.size(), [&](usize ci) { write_curve(o, a.curves[ci], reg); });
        o += '}';
    });
    o += ",\"bindings\":";
    put_array(o, lib.bindings.size(), [&](usize i) {
        const AnimData& b = lib.bindings[i];
        o += "{\"guid\":"; put_str(o, hex_guid(b.owner_guid));
        o += ",\"action\":"; put_num(o, static_cast<f64>(b.action_id));
        o += ",\"influence\":"; put_num(o, b.influence);
        o += ",\"blend\":"; put_num(o, static_cast<int>(b.blend));
        if (b.mute) o += ",\"mute\":true";
        o += '}';
    });
    o += '}';
    return o;
}

bool from_json(std::string_view json, AnimLibrary& lib, const PropertyRegistry& reg) {
    Parser ps{json};
    const JVal root = ps.val();
    if (!ps.ok || root.t != JVal::T::Obj) return false;

    AnimLibrary out;
    if (const JVal* v = root.get("fps")) out.time.fps = std::clamp(static_cast<f32>(v->num(24.0)), 1.0f, 480.0f);
    if (const JVal* v = root.get("start")) out.time.frame_start = static_cast<i32>(v->num(1.0));
    if (const JVal* v = root.get("end")) out.time.frame_end = std::max(out.time.frame_start, static_cast<i32>(v->num(250.0)));
    if (const JVal* v = root.get("current")) out.time.current = v->num(1.0);
    if (const JVal* v = root.get("preview"); v && v->t == JVal::T::Arr) {
        out.time.use_preview = true;
        out.time.preview_start = static_cast<i32>(numi(*v, 0)); out.time.preview_end = static_cast<i32>(numi(*v, 1));
    }
    if (const JVal* v = root.get("markers"); v && v->t == JVal::T::Arr) {
        for (const JVal& mj : v->a) {
            Marker m;
            if (const JVal* f = mj.get("f")) m.frame = f->num(1.0);
            if (const JVal* nm = mj.get("name"); nm && nm->t == JVal::T::Str) m.name = nm->s;
            m.camera_guid = parse_guid(mj.get("camera"));
            out.markers.push_back(std::move(m));
        }
    }
    if (const JVal* v = root.get("actions"); v && v->t == JVal::T::Arr) {
        for (const JVal& aj : v->a) {
            Action a;
            if (const JVal* id = aj.get("id")) a.id = static_cast<u64>(id->num());
            if (const JVal* nm = aj.get("name"); nm && nm->t == JVal::T::Str) a.name = nm->s;
            if (const JVal* cs = aj.get("curves"); cs && cs->t == JVal::T::Arr) {
                for (const JVal& cj : cs->a) {
                    FCurve c;
                    if (read_curve(cj, reg, c)) a.curves.push_back(std::move(c));
                }
            }
            if (a.id == 0) a.id = out.next_action_id;
            out.next_action_id = std::max(out.next_action_id, a.id + 1);
            out.actions.push_back(std::move(a));
        }
    }
    if (const JVal* v = root.get("bindings"); v && v->t == JVal::T::Arr) {
        for (const JVal& bj : v->a) {
            AnimData b;
            b.owner_guid = parse_guid(bj.get("guid"));
            if (const JVal* a = bj.get("action")) b.action_id = static_cast<u64>(a->num());
            if (const JVal* i = bj.get("influence")) b.influence = static_cast<f32>(i->num(1.0));
            b.blend = enum_in(bj.get("blend"), AnimData::Blend::Replace, 4);
            if (const JVal* m = bj.get("mute")) b.mute = m->num() != 0.0;
            out.bindings.push_back(b);
        }
    }
    // Recompute auto handles that were stored as Auto: keeps old files valid after a maths fix.
    for (Action& a : out.actions) for (FCurve& c : a.curves) c.recalc_handles();
    out.revision = lib.revision + 1;
    lib = std::move(out);
    return true;
}

std::string_view extract_animation_block(std::string_view s) noexcept {
    const std::string_view key = "\"animation\"";
    usize p = 0;
    // Top-level only: skip strings, track nesting depth so a "animation" inside another object is ignored.
    int depth = 0;
    while (p < s.size()) {
        const char c = s[p];
        if (c == '"') {
            if (depth == 1 && s.compare(p, key.size(), key) == 0) {
                usize q = p + key.size();
                while (q < s.size() && (s[q] == ' ' || s[q] == '\n' || s[q] == '\r' || s[q] == '\t')) ++q;
                if (q >= s.size() || s[q] != ':') return {};
                ++q;
                while (q < s.size() && (s[q] == ' ' || s[q] == '\n' || s[q] == '\r' || s[q] == '\t')) ++q;
                if (q >= s.size() || s[q] != '{') return {};
                const usize start = q;
                int d = 0;
                bool in_str = false;
                for (; q < s.size(); ++q) {
                    const char ch = s[q];
                    if (in_str) { if (ch == '\\') ++q; else if (ch == '"') in_str = false; continue; }
                    if (ch == '"') in_str = true;
                    else if (ch == '{') ++d;
                    else if (ch == '}') { if (--d == 0) return s.substr(start, q - start + 1); }
                }
                return {};
            }
            ++p;
            while (p < s.size() && s[p] != '"') { if (s[p] == '\\') ++p; ++p; }
        } else if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') --depth;
        ++p;
    }
    return {};
}

} // namespace nova::anim
