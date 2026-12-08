#include "nova/gameplay/actor/actor_overrides.hpp"

#include "nova/gameplay/actor/actor_io.hpp"

#include <nlohmann/json.hpp>

#include <unordered_map>

namespace nova::gameplay::actor {

namespace {

using Json = nlohmann::json;

std::string dump(const Json& j) { return j.dump(-1, ' ', false, Json::error_handler_t::replace); }

Json to_json(const ActorAsset& a) {
    const std::string text = serialize_actor_json(a);
    return Json::parse(text.begin(), text.end(), nullptr, /*allow_exceptions=*/false);
}

// Index of every single-record component by tag. Tags that occur more than once (parts / slots) are excluded.
std::unordered_map<std::string, Json*> single_components(Json& doc) {
    std::unordered_map<std::string, Json*> out;
    std::unordered_map<std::string, int> seen;
    const auto it = doc.find("components");
    if (it == doc.end() || !it->is_array()) return out;
    for (Json& c : *it) {
        if (!c.is_object()) continue;
        const auto t = c.find("comp");
        if (t == c.end() || !t->is_string()) continue;
        const std::string& tag = t->get_ref<const std::string&>();
        if (++seen[tag] == 1) out[tag] = &c;
        else out.erase(tag);
    }
    return out;
}

bool same_kind(const Json& a, const Json& b) {
    if (a.is_number() && b.is_number()) return true;
    return a.type() == b.type();
}

} // namespace

ActorPropertyOverrides compute_property_overrides(const ActorAsset& base, const ActorAsset& instance) {
    ActorPropertyOverrides ov{};
    Json b = to_json(base);
    Json i = to_json(instance);
    if (b.is_discarded() || i.is_discarded()) return ov;
    auto bc = single_components(b);
    auto ic = single_components(i);
    for (const auto& [tag, iobj] : ic) {
        const auto bit = bc.find(tag);
        if (bit == bc.end()) continue; // component added on the instance: structural, not a property override
        const Json& bobj = *bit->second;
        for (auto kv = iobj->begin(); kv != iobj->end(); ++kv) {
            if (kv.key() == "comp") continue;
            const auto bv = bobj.find(kv.key());
            if (bv == bobj.end() || *bv != kv.value()) ov.values[tag + "." + kv.key()] = dump(kv.value());
        }
    }
    return ov;
}

ActorAsset apply_property_overrides(const ActorAsset& base, const ActorPropertyOverrides& overrides, usize* out_dropped) {
    usize dropped = 0;
    if (overrides.empty()) {
        if (out_dropped) *out_dropped = 0;
        return base;
    }
    Json doc = to_json(base);
    if (doc.is_discarded()) {
        if (out_dropped) *out_dropped = overrides.size();
        return base;
    }
    auto comps = single_components(doc);
    for (const auto& [path, value_text] : overrides.values) {
        // Tags may contain dots (plugin namespaces); keys never do, so split at the last dot.
        const usize dot = path.rfind('.');
        if (dot == std::string::npos || dot == 0 || dot + 1 >= path.size()) { ++dropped; continue; }
        const auto cit = comps.find(path.substr(0, dot));
        if (cit == comps.end()) { ++dropped; continue; }
        const Json value = Json::parse(value_text.begin(), value_text.end(), nullptr, false);
        if (value.is_discarded()) { ++dropped; continue; }
        Json& obj = *cit->second;
        const std::string key = path.substr(dot + 1);
        const auto existing = obj.find(key);
        if (existing != obj.end() && !same_kind(*existing, value)) { ++dropped; continue; }
        obj[key] = value;
    }
    ActorAsset out{};
    if (!deserialize_actor_json(dump(doc), out)) {
        if (out_dropped) *out_dropped = overrides.size();
        return base;
    }
    if (out_dropped) *out_dropped = dropped;
    return out;
}

std::string serialize_property_overrides(const ActorPropertyOverrides& overrides) {
    Json j = Json::object();
    for (const auto& [path, value_text] : overrides.values) {
        Json v = Json::parse(value_text.begin(), value_text.end(), nullptr, false);
        if (!v.is_discarded()) j[path] = std::move(v);
    }
    return dump(j);
}

bool parse_property_overrides(std::string_view text, ActorPropertyOverrides& out) {
    out = ActorPropertyOverrides{};
    const Json j = Json::parse(text.begin(), text.end(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) return false;
    for (auto it = j.begin(); it != j.end(); ++it) {
        if (it.value().is_object() || it.value().is_array()) continue; // only scalar property values
        out.values[it.key()] = dump(it.value());
    }
    return true;
}

} // namespace nova::gameplay::actor
