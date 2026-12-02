#include "rrsk/operations.hpp"
#include "rrsk/sha256.hpp"
#include "rrsk/state.hpp"

#include <algorithm>
#include <format>
#include <limits>
#include <ranges>

namespace rrsk {

bool RepresentationState::has_resource(const ResourceId& id) const noexcept {
    return resource_kind(id).has_value();
}

std::optional<ResourceKind> RepresentationState::resource_kind(const ResourceId& id) const noexcept {
    if (materialities.contains(id)) return ResourceKind::Materiality;
    if (identities.contains(id)) return ResourceKind::Identity;
    if (descriptors.contains(id)) return ResourceKind::Descriptor;
    if (relations.contains(id)) return ResourceKind::Relation;
    if (contexts.contains(id)) return ResourceKind::Context;
    if (correspondences.contains(id)) return ResourceKind::Correspondence;
    return std::nullopt;
}

std::optional<Provenance> RepresentationState::resource_provenance(const ResourceId& id) const {
    if (const auto it = materialities.find(id); it != materialities.end()) return it->second.provenance;
    if (const auto it = identities.find(id); it != identities.end()) return it->second.provenance;
    if (const auto it = descriptors.find(id); it != descriptors.end()) return it->second.provenance;
    if (const auto it = relations.find(id); it != relations.end()) return it->second.provenance;
    if (const auto it = contexts.find(id); it != contexts.end()) return it->second.provenance;
    if (const auto it = correspondences.find(id); it != correspondences.end()) return it->second.provenance;
    return std::nullopt;
}

std::optional<AssertionStatus> RepresentationState::resource_status(const ResourceId& id) const noexcept {
    if (materialities.contains(id)) return AssertionStatus::Active;
    if (const auto it = identities.find(id); it != identities.end()) return it->second.status;
    if (const auto it = descriptors.find(id); it != descriptors.end()) return it->second.status;
    if (const auto it = relations.find(id); it != relations.end()) return it->second.status;
    if (const auto it = contexts.find(id); it != contexts.end()) return it->second.status;
    if (const auto it = correspondences.find(id); it != correspondences.end()) return it->second.status;
    return std::nullopt;
}

std::vector<ResourceId> RepresentationState::all_resource_ids() const {
    std::vector<ResourceId> ids;
    ids.reserve(materialities.size() + identities.size() + descriptors.size() +
                relations.size() + contexts.size() + correspondences.size());
    for (const auto& [id, _] : materialities) ids.push_back(id);
    for (const auto& [id, _] : identities) ids.push_back(id);
    for (const auto& [id, _] : descriptors) ids.push_back(id);
    for (const auto& [id, _] : relations) ids.push_back(id);
    for (const auto& [id, _] : contexts) ids.push_back(id);
    for (const auto& [id, _] : correspondences) ids.push_back(id);
    std::ranges::sort(ids);
    return ids;
}

namespace {

[[nodiscard]] json::Value string_vector_to_json(const std::vector<std::string>& vec) {
    json::Array arr;
    arr.reserve(vec.size());
    for (const auto& s : vec) {
        arr.emplace_back(s);
    }
    return json::Value{std::move(arr)};
}

[[nodiscard]] std::expected<std::vector<std::string>, std::string> string_vector_from_json(
    const json::Value& v, std::string_view field_name) {
    const auto* arr = v.as_array();
    if (!arr) {
        return std::unexpected(std::format("Field '{}' must be an array of strings", field_name));
    }
    std::vector<std::string> out;
    out.reserve(arr->size());
    for (const auto& item : *arr) {
        const auto s = item.as_string();
        if (!s) {
            return std::unexpected(std::format("Element in '{}' must be a string", field_name));
        }
        out.emplace_back(*s);
    }
    return out;
}

[[nodiscard]] std::expected<std::string, std::string> required_string(
    const json::Object& obj, std::string_view key) {
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) {
        return std::unexpected(std::format("Missing required field '{}'", key));
    }
    const auto s = it->second.as_string();
    if (!s) {
        return std::unexpected(std::format("Field '{}' must be a string", key));
    }
    return std::string(*s);
}

[[nodiscard]] std::expected<std::optional<std::string>, std::string> optional_string(
    const json::Object& obj, std::string_view key) {
    const auto it = obj.find(std::string(key));
    if (it == obj.end() || it->second.is_null()) {
        return std::nullopt;
    }
    const auto s = it->second.as_string();
    if (!s) {
        return std::unexpected(std::format("Field '{}' must be a string or null", key));
    }
    return std::string(*s);
}

[[nodiscard]] std::expected<std::uint64_t, std::string> required_u64(
    const json::Object& obj, std::string_view key) {
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) {
        return std::unexpected(std::format("Missing required integer field '{}'", key));
    }
    const auto n = it->second.as_int();
    if (!n || *n < 0) {
        return std::unexpected(std::format("Field '{}' must be a non-negative integer", key));
    }
    return static_cast<std::uint64_t>(*n);
}

[[nodiscard]] json::Value u64_to_json(std::uint64_t v) {
    constexpr auto kMaxI64 = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    const auto clamped = std::min(v, kMaxI64);
    return json::Value{static_cast<std::int64_t>(clamped)};
}

template <typename MapT>
[[nodiscard]] json::Value map_to_json_array(const MapT& m) {
    json::Array arr;
    arr.reserve(m.size());
    for (const auto& [_, val] : m) {
        arr.push_back(to_json(val));
    }
    return json::Value{std::move(arr)};
}

template <typename MapT, typename ParseFn>
[[nodiscard]] std::expected<void, std::string> parse_resource_array(
    const json::Object& obj, std::string_view key, MapT& out, ParseFn&& parse_fn) {
    const auto it = obj.find(std::string(key));
    if (it == obj.end()) {
        return std::unexpected(std::format("Missing required array field '{}'", key));
    }
    const auto* arr = it->second.as_array();
    if (!arr) {
        return std::unexpected(std::format("Field '{}' must be an array", key));
    }
    for (const auto& item : *arr) {
        auto parsed = parse_fn(item);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        const auto id = parsed->id;
        out.insert_or_assign(id, std::move(*parsed));
    }
    return {};
}

[[nodiscard]] json::Value optional_string_json(const std::optional<std::string>& v) {
    if (!v) {
        return json::Value{nullptr};
    }
    return json::Value{*v};
}

}  // namespace

json::Value to_json(const Attributes& attrs) {
    json::Object obj;
    for (const auto& [k, v] : attrs) {
        obj.emplace(k, json::Value{v});
    }
    return json::Value{std::move(obj)};
}

std::expected<Attributes, std::string> attributes_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) {
        return std::unexpected("Attributes/metadata must be a JSON object");
    }
    Attributes out;
    for (const auto& [k, val] : *obj) {
        const auto s = val.as_string();
        if (!s) {
            return std::unexpected(std::format("Metadata value for key '{}' must be a string", k));
        }
        out.insert_or_assign(k, std::string(*s));
    }
    return out;
}

json::Value to_json(const Provenance& prov) {
    json::Object obj;
    obj.emplace("authorized_by", prov.authorized_by);
    obj.emplace("elaborated_by", prov.elaborated_by);
    obj.emplace("materiality_ids", string_vector_to_json(prov.materiality_ids));
    obj.emplace("metadata", to_json(prov.metadata));
    obj.emplace("method", prov.method);
    obj.emplace("rationale_ref", prov.rationale_ref);
    obj.emplace("timestamp", prov.timestamp);
    return json::Value{std::move(obj)};
}

std::expected<Provenance, std::string> provenance_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) {
        return std::unexpected("Provenance must be a JSON object");
    }
    Provenance p;
    if (const auto it = obj->find("materiality_ids"); it != obj->end()) {
        auto mats = string_vector_from_json(it->second, "materiality_ids");
        if (!mats) return std::unexpected(mats.error());
        p.materiality_ids = std::move(*mats);
    }
    if (const auto s = optional_string(*obj, "method"); !s) return std::unexpected(s.error()); else p.method = s->value_or("");
    if (const auto s = optional_string(*obj, "elaborated_by"); !s) return std::unexpected(s.error()); else p.elaborated_by = s->value_or("");
    if (const auto s = optional_string(*obj, "authorized_by"); !s) return std::unexpected(s.error()); else p.authorized_by = s->value_or("");
    if (const auto s = optional_string(*obj, "rationale_ref"); !s) return std::unexpected(s.error()); else p.rationale_ref = s->value_or("");
    if (const auto s = optional_string(*obj, "timestamp"); !s) return std::unexpected(s.error()); else p.timestamp = s->value_or("");
    if (const auto it = obj->find("metadata"); it != obj->end()) {
        auto attrs = attributes_from_json(it->second);
        if (!attrs) return std::unexpected(attrs.error());
        p.metadata = std::move(*attrs);
    }
    return p;
}

json::Value to_json(const OriginContribution& origin) {
    json::Object obj;
    obj.emplace("space_id", origin.space_id);
    obj.emplace("state_id", origin.state_id);
    return json::Value{std::move(obj)};
}

std::expected<OriginContribution, std::string> origin_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) {
        return std::unexpected("OriginContribution must be a JSON object");
    }
    auto space = required_string(*obj, "space_id");
    if (!space) return std::unexpected(space.error());
    auto state = required_string(*obj, "state_id");
    if (!state) return std::unexpected(state.error());
    return OriginContribution{std::move(*space), std::move(*state)};
}

json::Value to_json(const Materiality& m) {
    json::Object obj;
    obj.emplace("digest", m.digest);
    obj.emplace("id", m.id);
    obj.emplace("kind", m.kind);
    obj.emplace("locator", m.locator);
    obj.emplace("metadata", to_json(m.metadata));
    obj.emplace("provenance", to_json(m.provenance));
    return json::Value{std::move(obj)};
}

std::expected<Materiality, std::string> materiality_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("Materiality must be a JSON object");
    Materiality m;
    if (auto r = required_string(*obj, "id"); !r) return std::unexpected(r.error()); else m.id = std::move(*r);
    if (auto r = required_string(*obj, "kind"); !r) return std::unexpected(r.error()); else m.kind = std::move(*r);
    if (auto r = required_string(*obj, "locator"); !r) return std::unexpected(r.error()); else m.locator = std::move(*r);
    if (auto r = required_string(*obj, "digest"); !r) return std::unexpected(r.error()); else m.digest = std::move(*r);
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("Materiality missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        m.provenance = std::move(*r);
    }
    if (const auto it = obj->find("metadata"); it != obj->end()) {
        if (auto r = attributes_from_json(it->second); !r) return std::unexpected(r.error()); else m.metadata = std::move(*r);
    }
    return m;
}

json::Value to_json(const Identity& id) {
    json::Object obj;
    obj.emplace("context_id", optional_string_json(id.context_id));
    obj.emplace("id", id.id);
    obj.emplace("metadata", to_json(id.metadata));
    obj.emplace("provenance", to_json(id.provenance));
    obj.emplace("status", std::string(to_string(id.status)));
    return json::Value{std::move(obj)};
}

std::expected<Identity, std::string> identity_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("Identity must be a JSON object");
    Identity out;
    if (auto r = required_string(*obj, "id"); !r) return std::unexpected(r.error()); else out.id = std::move(*r);
    if (auto r = optional_string(*obj, "context_id"); !r) return std::unexpected(r.error()); else out.context_id = std::move(*r);
    if (auto r = required_string(*obj, "status"); !r) return std::unexpected(r.error()); else {
        auto st = parse_assertion_status(*r);
        if (!st) return std::unexpected("Invalid assertion status in Identity");
        out.status = *st;
    }
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("Identity missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        out.provenance = std::move(*r);
    }
    if (const auto it = obj->find("metadata"); it != obj->end()) {
        if (auto r = attributes_from_json(it->second); !r) return std::unexpected(r.error()); else out.metadata = std::move(*r);
    }
    return out;
}

json::Value to_json(const Descriptor& d) {
    json::Object obj;
    obj.emplace("context_id", optional_string_json(d.context_id));
    obj.emplace("dimension", d.dimension);
    obj.emplace("id", d.id);
    obj.emplace("metadata", to_json(d.metadata));
    obj.emplace("provenance", to_json(d.provenance));
    obj.emplace("status", std::string(to_string(d.status)));
    obj.emplace("supersedes", optional_string_json(d.supersedes));
    obj.emplace("target_id", d.target_id);
    obj.emplace("value", d.value);
    return json::Value{std::move(obj)};
}

std::expected<Descriptor, std::string> descriptor_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("Descriptor must be a JSON object");
    Descriptor out;
    if (auto r = required_string(*obj, "id"); !r) return std::unexpected(r.error()); else out.id = std::move(*r);
    if (auto r = required_string(*obj, "target_id"); !r) return std::unexpected(r.error()); else out.target_id = std::move(*r);
    if (auto r = required_string(*obj, "dimension"); !r) return std::unexpected(r.error()); else out.dimension = std::move(*r);
    if (auto r = required_string(*obj, "value"); !r) return std::unexpected(r.error()); else out.value = std::move(*r);
    if (auto r = optional_string(*obj, "context_id"); !r) return std::unexpected(r.error()); else out.context_id = std::move(*r);
    if (auto r = optional_string(*obj, "supersedes"); !r) return std::unexpected(r.error()); else out.supersedes = std::move(*r);
    if (auto r = required_string(*obj, "status"); !r) return std::unexpected(r.error()); else {
        auto st = parse_assertion_status(*r);
        if (!st) return std::unexpected("Invalid assertion status in Descriptor");
        out.status = *st;
    }
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("Descriptor missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        out.provenance = std::move(*r);
    }
    if (const auto it = obj->find("metadata"); it != obj->end()) {
        if (auto r = attributes_from_json(it->second); !r) return std::unexpected(r.error()); else out.metadata = std::move(*r);
    }
    return out;
}

json::Value to_json(const Relation& r) {
    json::Object obj;
    obj.emplace("context_id", optional_string_json(r.context_id));
    obj.emplace("id", r.id);
    obj.emplace("kind", r.kind);
    obj.emplace("metadata", to_json(r.metadata));
    obj.emplace("provenance", to_json(r.provenance));
    obj.emplace("source_id", r.source_id);
    obj.emplace("status", std::string(to_string(r.status)));
    obj.emplace("supersedes", optional_string_json(r.supersedes));
    obj.emplace("target_id", r.target_id);
    return json::Value{std::move(obj)};
}

std::expected<Relation, std::string> relation_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("Relation must be a JSON object");
    Relation out;
    if (auto r = required_string(*obj, "id"); !r) return std::unexpected(r.error()); else out.id = std::move(*r);
    if (auto r = required_string(*obj, "kind"); !r) return std::unexpected(r.error()); else out.kind = std::move(*r);
    if (auto r = required_string(*obj, "source_id"); !r) return std::unexpected(r.error()); else out.source_id = std::move(*r);
    if (auto r = required_string(*obj, "target_id"); !r) return std::unexpected(r.error()); else out.target_id = std::move(*r);
    if (auto r = optional_string(*obj, "context_id"); !r) return std::unexpected(r.error()); else out.context_id = std::move(*r);
    if (auto r = optional_string(*obj, "supersedes"); !r) return std::unexpected(r.error()); else out.supersedes = std::move(*r);
    if (auto r = required_string(*obj, "status"); !r) return std::unexpected(r.error()); else {
        auto st = parse_assertion_status(*r);
        if (!st) return std::unexpected("Invalid assertion status in Relation");
        out.status = *st;
    }
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("Relation missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        out.provenance = std::move(*r);
    }
    if (const auto it = obj->find("metadata"); it != obj->end()) {
        if (auto r = attributes_from_json(it->second); !r) return std::unexpected(r.error()); else out.metadata = std::move(*r);
    }
    return out;
}

json::Value to_json(const Context& c) {
    json::Object obj;
    obj.emplace("id", c.id);
    obj.emplace("kind", c.kind);
    obj.emplace("member_ids", string_vector_to_json(c.member_ids));
    obj.emplace("metadata", to_json(c.metadata));
    obj.emplace("provenance", to_json(c.provenance));
    obj.emplace("status", std::string(to_string(c.status)));
    return json::Value{std::move(obj)};
}

std::expected<Context, std::string> context_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("Context must be a JSON object");
    Context out;
    if (auto r = required_string(*obj, "id"); !r) return std::unexpected(r.error()); else out.id = std::move(*r);
    if (auto r = required_string(*obj, "kind"); !r) return std::unexpected(r.error()); else out.kind = std::move(*r);
    if (const auto it = obj->find("member_ids"); it == obj->end()) {
        return std::unexpected("Context missing member_ids");
    } else if (auto r = string_vector_from_json(it->second, "member_ids"); !r) {
        return std::unexpected(r.error());
    } else {
        out.member_ids = std::move(*r);
    }
    if (auto r = required_string(*obj, "status"); !r) return std::unexpected(r.error()); else {
        auto st = parse_assertion_status(*r);
        if (!st) return std::unexpected("Invalid assertion status in Context");
        out.status = *st;
    }
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("Context missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        out.provenance = std::move(*r);
    }
    if (const auto it = obj->find("metadata"); it != obj->end()) {
        if (auto r = attributes_from_json(it->second); !r) return std::unexpected(r.error()); else out.metadata = std::move(*r);
    }
    return out;
}

json::Value to_json(const Correspondence& c) {
    json::Object obj;
    obj.emplace("id", c.id);
    obj.emplace("kind", c.kind);
    obj.emplace("left_resource_id", c.left_resource_id);
    obj.emplace("left_state_id", c.left_state_id);
    obj.emplace("metadata", to_json(c.metadata));
    obj.emplace("provenance", to_json(c.provenance));
    obj.emplace("right_resource_id", c.right_resource_id);
    obj.emplace("right_state_id", c.right_state_id);
    obj.emplace("status", std::string(to_string(c.status)));
    return json::Value{std::move(obj)};
}

std::expected<Correspondence, std::string> correspondence_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("Correspondence must be a JSON object");
    Correspondence out;
    if (auto r = required_string(*obj, "id"); !r) return std::unexpected(r.error()); else out.id = std::move(*r);
    if (auto r = required_string(*obj, "kind"); !r) return std::unexpected(r.error()); else out.kind = std::move(*r);
    if (auto r = required_string(*obj, "left_state_id"); !r) return std::unexpected(r.error()); else out.left_state_id = std::move(*r);
    if (auto r = required_string(*obj, "left_resource_id"); !r) return std::unexpected(r.error()); else out.left_resource_id = std::move(*r);
    if (auto r = required_string(*obj, "right_state_id"); !r) return std::unexpected(r.error()); else out.right_state_id = std::move(*r);
    if (auto r = required_string(*obj, "right_resource_id"); !r) return std::unexpected(r.error()); else out.right_resource_id = std::move(*r);
    if (auto r = required_string(*obj, "status"); !r) return std::unexpected(r.error()); else {
        auto st = parse_assertion_status(*r);
        if (!st) return std::unexpected("Invalid assertion status in Correspondence");
        out.status = *st;
    }
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("Correspondence missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        out.provenance = std::move(*r);
    }
    if (const auto it = obj->find("metadata"); it != obj->end()) {
        if (auto r = attributes_from_json(it->second); !r) return std::unexpected(r.error()); else out.metadata = std::move(*r);
    }
    return out;
}

json::Value to_json(const TransitionRecord& tr) {
    json::Object obj;
    obj.emplace("affected_resource_id", optional_string_json(tr.affected_resource_id));
    obj.emplace("operation", tr.operation);
    obj.emplace("parameters", tr.parameters);
    obj.emplace("parent_state_ids", string_vector_to_json(tr.parent_state_ids));
    obj.emplace("provenance", to_json(tr.provenance));
    obj.emplace("resulting_state_id", tr.resulting_state_id);
    obj.emplace("sequence", u64_to_json(tr.sequence));
    obj.emplace("space_id", tr.space_id);
    return json::Value{std::move(obj)};
}

std::expected<TransitionRecord, std::string> transition_record_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("TransitionRecord must be a JSON object");
    TransitionRecord tr;
    if (auto r = required_u64(*obj, "sequence"); !r) return std::unexpected(r.error()); else tr.sequence = *r;
    if (auto r = required_string(*obj, "operation"); !r) return std::unexpected(r.error()); else tr.operation = std::move(*r);
    if (auto r = required_string(*obj, "space_id"); !r) return std::unexpected(r.error()); else tr.space_id = std::move(*r);
    if (auto r = required_string(*obj, "resulting_state_id"); !r) return std::unexpected(r.error()); else tr.resulting_state_id = std::move(*r);
    if (auto r = optional_string(*obj, "affected_resource_id"); !r) return std::unexpected(r.error()); else tr.affected_resource_id = std::move(*r);
    if (const auto it = obj->find("parent_state_ids"); it == obj->end()) {
        return std::unexpected("TransitionRecord missing parent_state_ids");
    } else if (auto r = string_vector_from_json(it->second, "parent_state_ids"); !r) {
        return std::unexpected(r.error());
    } else {
        tr.parent_state_ids = std::move(*r);
    }
    if (const auto it = obj->find("parameters"); it == obj->end()) {
        return std::unexpected("TransitionRecord missing parameters");
    } else {
        tr.parameters = it->second;
    }
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("TransitionRecord missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        tr.provenance = std::move(*r);
    }
    return tr;
}

json::Value canonical_state_payload(
    const RepresentationState& state,
    DigestScheme scheme,
    std::optional<std::uint64_t> sequence_override) {
    json::Object origins_obj;
    for (const auto& [rid, vec] : state.origins) {
        json::Array arr;
        arr.reserve(vec.size());
        for (const auto& o : vec) {
            arr.push_back(to_json(o));
        }
        origins_obj.emplace(rid, json::Value{std::move(arr)});
    }

    json::Object obj;
    obj.emplace("constituent_states", string_vector_to_json(state.constituent_states));
    obj.emplace("contexts", map_to_json_array(state.contexts));
    obj.emplace("correspondences", map_to_json_array(state.correspondences));
    obj.emplace("descriptors", map_to_json_array(state.descriptors));
    obj.emplace("identities", map_to_json_array(state.identities));
    obj.emplace("materialities", map_to_json_array(state.materialities));
    obj.emplace("metadata", to_json(state.metadata));
    obj.emplace("next_resource_seq", u64_to_json(state.next_resource_seq));
    obj.emplace("origins", json::Value{std::move(origins_obj)});
    obj.emplace("parent_state_ids", string_vector_to_json(state.parent_state_ids));
    obj.emplace("relations", map_to_json_array(state.relations));
    obj.emplace("revision", u64_to_json(state.revision));
    obj.emplace("space_id", state.space_id);
    obj.emplace("state_id", state.state_id);

    if (scheme == DigestScheme::V1_SequenceBound) {
        TransitionRecord tr_v1 = state.transition;
        if (sequence_override.has_value()) {
            tr_v1.sequence = *sequence_override;
        }
        obj.emplace("transition", to_json(tr_v1));
    } else {
        json::Object tr_intrinsic;
        tr_intrinsic.emplace("affected_resource_id", optional_string_json(state.transition.affected_resource_id));
        tr_intrinsic.emplace("operation", state.transition.operation);
        tr_intrinsic.emplace("parameters", state.transition.parameters);
        tr_intrinsic.emplace("parent_state_ids", string_vector_to_json(state.transition.parent_state_ids));
        tr_intrinsic.emplace("provenance", to_json(state.transition.provenance));
        tr_intrinsic.emplace("resulting_state_id", state.transition.resulting_state_id);
        tr_intrinsic.emplace("space_id", state.transition.space_id);
        obj.emplace("transition", json::Value{std::move(tr_intrinsic)});
    }
    return json::Value{std::move(obj)};
}

std::string compute_state_digest(
    const RepresentationState& state,
    DigestScheme scheme,
    std::optional<std::uint64_t> sequence_override) {
    return sha256_hex(json::dump(canonical_state_payload(state, scheme, sequence_override), false));
}

json::Value to_json(const RepresentationState& state) {
    auto payload = canonical_state_payload(state);
    auto* obj = payload.as_object();
    obj->insert_or_assign("transition", to_json(state.transition));
    obj->emplace("state_digest", state.state_digest);
    return payload;
}

std::expected<RepresentationState, std::string> representation_state_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("RepresentationState must be a JSON object");

    RepresentationState s;
    if (auto r = required_string(*obj, "state_id"); !r) return std::unexpected(r.error()); else s.state_id = std::move(*r);
    if (auto r = required_string(*obj, "space_id"); !r) return std::unexpected(r.error()); else s.space_id = std::move(*r);
    if (auto r = required_u64(*obj, "revision"); !r) return std::unexpected(r.error()); else s.revision = *r;
    if (auto r = required_u64(*obj, "next_resource_seq"); !r) return std::unexpected(r.error()); else s.next_resource_seq = *r;
    if (auto r = required_string(*obj, "state_digest"); !r) return std::unexpected(r.error()); else s.state_digest = std::move(*r);

    if (const auto it = obj->find("parent_state_ids"); it == obj->end()) {
        return std::unexpected("RepresentationState missing parent_state_ids");
    } else if (auto r = string_vector_from_json(it->second, "parent_state_ids"); !r) {
        return std::unexpected(r.error());
    } else {
        s.parent_state_ids = std::move(*r);
    }

    if (const auto it = obj->find("constituent_states"); it == obj->end()) {
        return std::unexpected("RepresentationState missing constituent_states");
    } else if (auto r = string_vector_from_json(it->second, "constituent_states"); !r) {
        return std::unexpected(r.error());
    } else {
        s.constituent_states = std::move(*r);
    }

    if (const auto it = obj->find("metadata"); it != obj->end()) {
        if (auto r = attributes_from_json(it->second); !r) return std::unexpected(r.error()); else s.metadata = std::move(*r);
    }

    if (auto r = parse_resource_array(*obj, "materialities", s.materialities, materiality_from_json); !r) return std::unexpected(r.error());
    if (auto r = parse_resource_array(*obj, "identities", s.identities, identity_from_json); !r) return std::unexpected(r.error());
    if (auto r = parse_resource_array(*obj, "descriptors", s.descriptors, descriptor_from_json); !r) return std::unexpected(r.error());
    if (auto r = parse_resource_array(*obj, "relations", s.relations, relation_from_json); !r) return std::unexpected(r.error());
    if (auto r = parse_resource_array(*obj, "contexts", s.contexts, context_from_json); !r) return std::unexpected(r.error());
    if (auto r = parse_resource_array(*obj, "correspondences", s.correspondences, correspondence_from_json); !r) return std::unexpected(r.error());

    if (const auto it = obj->find("origins"); it == obj->end()) {
        return std::unexpected("RepresentationState missing origins");
    } else if (const auto* orig_obj = it->second.as_object(); !orig_obj) {
        return std::unexpected("RepresentationState origins must be an object");
    } else {
        for (const auto& [rid, arr_val] : *orig_obj) {
            const auto* arr = arr_val.as_array();
            if (!arr) {
                return std::unexpected("Origin entry must be an array");
            }
            std::vector<OriginContribution> vec;
            vec.reserve(arr->size());
            for (const auto& item : *arr) {
                auto o = origin_from_json(item);
                if (!o) return std::unexpected(o.error());
                vec.push_back(std::move(*o));
            }
            s.origins.insert_or_assign(rid, std::move(vec));
        }
    }

    if (const auto it = obj->find("transition"); it == obj->end()) {
        return std::unexpected("RepresentationState missing transition");
    } else if (auto r = transition_record_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        s.transition = std::move(*r);
    }

    return s;
}

json::Value to_json(const SpaceRecord& space) {
    json::Object obj;
    obj.emplace("head_state_id", space.head_state_id);
    obj.emplace("history", string_vector_to_json(space.history));
    obj.emplace("space_id", space.space_id);
    return json::Value{std::move(obj)};
}

std::expected<SpaceRecord, std::string> space_record_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("SpaceRecord must be a JSON object");
    SpaceRecord sp;
    if (auto r = required_string(*obj, "space_id"); !r) return std::unexpected(r.error()); else sp.space_id = std::move(*r);
    if (auto r = required_string(*obj, "head_state_id"); !r) return std::unexpected(r.error()); else sp.head_state_id = std::move(*r);
    if (const auto it = obj->find("history"); it == obj->end()) {
        return std::unexpected("SpaceRecord missing history");
    } else if (auto r = string_vector_from_json(it->second, "history"); !r) {
        return std::unexpected(r.error());
    } else {
        sp.history = std::move(*r);
    }
    return sp;
}

namespace {

[[nodiscard]] json::Value canonical_migration_header_payload(const MigrationRecord& mr) {
    json::Object obj;
    obj.emplace("from_digest_scheme", std::string(to_string(mr.from_digest_scheme)));
    obj.emplace("from_format", mr.from_format);
    obj.emplace("migration_id", mr.migration_id);
    obj.emplace("provenance", to_json(mr.provenance));
    obj.emplace("source_store_locator", mr.source_store_locator);
    obj.emplace("source_store_sha256", mr.source_store_sha256);
    obj.emplace("source_transitions_sha256", optional_string_json(mr.source_transitions_sha256));
    obj.emplace("to_digest_scheme", std::string(to_string(mr.to_digest_scheme)));
    obj.emplace("to_format", mr.to_format);
    return json::Value{std::move(obj)};
}

}  // namespace

std::string compute_migration_header_digest(const MigrationRecord& mr) {
    return sha256_hex(json::dump(canonical_migration_header_payload(mr), false));
}

json::Value to_json(const StateDigestCorrespondence& corr) {
    json::Object obj;
    obj.emplace("from_digest", corr.from_digest);
    obj.emplace("from_digest_scheme", std::string(to_string(corr.from_digest_scheme)));
    obj.emplace("original_sequence", u64_to_json(corr.original_sequence));
    obj.emplace("state_id", corr.state_id);
    obj.emplace("to_digest", corr.to_digest);
    obj.emplace("to_digest_scheme", std::string(to_string(corr.to_digest_scheme)));
    return json::Value{std::move(obj)};
}

std::expected<StateDigestCorrespondence, std::string> state_digest_correspondence_from_json(
    const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("StateDigestCorrespondence must be a JSON object");
    StateDigestCorrespondence c;
    if (auto r = required_string(*obj, "state_id"); !r) return std::unexpected(r.error()); else c.state_id = std::move(*r);
    if (auto r = required_u64(*obj, "original_sequence"); !r) return std::unexpected(r.error()); else c.original_sequence = *r;
    if (auto r = required_string(*obj, "from_digest_scheme"); !r) return std::unexpected(r.error()); else {
        auto ds = parse_digest_scheme(*r);
        if (!ds) return std::unexpected(std::format("Invalid from_digest_scheme '{}'", *r));
        c.from_digest_scheme = *ds;
    }
    if (auto r = required_string(*obj, "from_digest"); !r) return std::unexpected(r.error()); else c.from_digest = std::move(*r);
    if (auto r = required_string(*obj, "to_digest_scheme"); !r) return std::unexpected(r.error()); else {
        auto ds = parse_digest_scheme(*r);
        if (!ds) return std::unexpected(std::format("Invalid to_digest_scheme '{}'", *r));
        c.to_digest_scheme = *ds;
    }
    if (auto r = required_string(*obj, "to_digest"); !r) return std::unexpected(r.error()); else c.to_digest = std::move(*r);
    return c;
}

json::Value to_json(const MigrationRecord& mr) {
    json::Array corrs;
    corrs.reserve(mr.state_correspondences.size());
    for (const auto& c : mr.state_correspondences) {
        corrs.push_back(to_json(c));
    }
    auto obj = canonical_migration_header_payload(mr);
    auto* m = obj.as_object();
    m->emplace("record_digest", mr.record_digest);
    m->emplace("state_correspondences", json::Value{std::move(corrs)});
    return obj;
}

std::expected<MigrationRecord, std::string> migration_record_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("MigrationRecord must be a JSON object");
    MigrationRecord mr;
    if (auto r = required_string(*obj, "migration_id"); !r) return std::unexpected(r.error()); else mr.migration_id = std::move(*r);
    if (auto r = required_string(*obj, "from_format"); !r) return std::unexpected(r.error()); else mr.from_format = std::move(*r);
    if (auto r = required_string(*obj, "to_format"); !r) return std::unexpected(r.error()); else mr.to_format = std::move(*r);
    if (auto r = required_string(*obj, "from_digest_scheme"); !r) return std::unexpected(r.error()); else {
        auto ds = parse_digest_scheme(*r);
        if (!ds) return std::unexpected(std::format("Invalid from_digest_scheme '{}'", *r));
        mr.from_digest_scheme = *ds;
    }
    if (auto r = required_string(*obj, "to_digest_scheme"); !r) return std::unexpected(r.error()); else {
        auto ds = parse_digest_scheme(*r);
        if (!ds) return std::unexpected(std::format("Invalid to_digest_scheme '{}'", *r));
        mr.to_digest_scheme = *ds;
    }
    if (auto r = required_string(*obj, "source_store_sha256"); !r) return std::unexpected(r.error()); else mr.source_store_sha256 = std::move(*r);
    if (auto r = optional_string(*obj, "source_transitions_sha256"); !r) return std::unexpected(r.error()); else mr.source_transitions_sha256 = std::move(*r);
    if (auto r = required_string(*obj, "source_store_locator"); !r) return std::unexpected(r.error()); else mr.source_store_locator = std::move(*r);
    if (auto r = required_string(*obj, "record_digest"); !r) return std::unexpected(r.error()); else mr.record_digest = std::move(*r);
    if (const auto it = obj->find("provenance"); it == obj->end()) {
        return std::unexpected("MigrationRecord missing provenance");
    } else if (auto r = provenance_from_json(it->second); !r) {
        return std::unexpected(r.error());
    } else {
        mr.provenance = std::move(*r);
    }
    if (const auto it = obj->find("state_correspondences"); it == obj->end() || !it->second.is_array()) {
        return std::unexpected("MigrationRecord missing state_correspondences array");
    } else {
        for (const auto& item : *it->second.as_array()) {
            auto c = state_digest_correspondence_from_json(item);
            if (!c) return std::unexpected(c.error());
            mr.state_correspondences.push_back(std::move(*c));
        }
    }
    return mr;
}

json::Value to_json(const KernelState& state) {
    json::Object spaces_obj;
    for (const auto& [sid, sp] : state.spaces) {
        spaces_obj.emplace(sid, to_json(sp));
    }
    json::Object states_obj;
    for (const auto& [stid, st_ptr] : state.states) {
        if (st_ptr) {
            states_obj.emplace(stid, to_json(*st_ptr));
        }
    }
    json::Array log_arr;
    log_arr.reserve(state.transition_log.size());
    for (const auto& tr : state.transition_log) {
        log_arr.push_back(to_json(tr));
    }

    json::Object root;
    root.emplace("format", state.store_format);
    if (state.store_format == kStoreFormatV2) {
        root.emplace("digest_scheme", std::string(to_string(state.digest_scheme)));
        json::Array migs;
        migs.reserve(state.migrations.size());
        for (const auto& mr : state.migrations) {
            migs.push_back(to_json(mr));
        }
        root.emplace("migrations", json::Value{std::move(migs)});
    } else if (!state.migrations.empty()) {
        json::Array migs;
        for (const auto& mr : state.migrations) {
            migs.push_back(to_json(mr));
        }
        root.emplace("migrations", json::Value{std::move(migs)});
    }
    root.emplace("next_transition_seq", u64_to_json(state.next_transition_seq));
    root.emplace("spaces", json::Value{std::move(spaces_obj)});
    root.emplace("states", json::Value{std::move(states_obj)});
    root.emplace("transition_log", json::Value{std::move(log_arr)});
    return json::Value{std::move(root)};
}

std::expected<KernelState, std::string> kernel_state_from_json(const json::Value& v) {
    const auto* obj = v.as_object();
    if (!obj) return std::unexpected("KernelState store must be a JSON object");
    auto fmt = required_string(*obj, "format");
    if (!fmt) {
        return std::unexpected(fmt.error());
    }
    if (*fmt != kStoreFormatV1 && *fmt != kStoreFormatV2) {
        return std::unexpected(std::format("Unsupported store format '{}'", *fmt));
    }

    KernelState ks;
    ks.store_format = *fmt;

    if (auto r = required_u64(*obj, "next_transition_seq"); !r) return std::unexpected(r.error()); else ks.next_transition_seq = *r;

    if (const auto it = obj->find("spaces"); it == obj->end() || !it->second.is_object()) {
        return std::unexpected("KernelState missing 'spaces' object");
    } else {
        for (const auto& [sid, sp_val] : *it->second.as_object()) {
            auto sp = space_record_from_json(sp_val);
            if (!sp) return std::unexpected(sp.error());
            ks.spaces.insert_or_assign(sid, std::move(*sp));
        }
    }

    if (const auto it = obj->find("states"); it == obj->end() || !it->second.is_object()) {
        return std::unexpected("KernelState missing 'states' object");
    } else {
        for (const auto& [stid, st_val] : *it->second.as_object()) {
            auto st = representation_state_from_json(st_val);
            if (!st) return std::unexpected(st.error());
            ks.states.insert_or_assign(stid, std::make_shared<const RepresentationState>(std::move(*st)));
        }
    }

    if (const auto it = obj->find("transition_log"); it == obj->end() || !it->second.is_array()) {
        return std::unexpected("KernelState missing 'transition_log' array");
    } else {
        for (const auto& tr_val : *it->second.as_array()) {
            auto tr = transition_record_from_json(tr_val);
            if (!tr) return std::unexpected(tr.error());
            ks.transition_log.push_back(std::move(*tr));
        }
    }

    if (const auto mit = obj->find("migrations"); mit != obj->end()) {
        if (!mit->second.is_array()) {
            return std::unexpected("KernelState 'migrations' must be an array");
        }
        for (const auto& mval : *mit->second.as_array()) {
            auto mr = migration_record_from_json(mval);
            if (!mr) return std::unexpected(mr.error());
            ks.migrations.push_back(std::move(*mr));
        }
    }

    if (const auto ds_it = obj->find("digest_scheme"); ds_it != obj->end()) {
        const auto ds_str = ds_it->second.as_string();
        if (!ds_str) {
            return std::unexpected("KernelState 'digest_scheme' must be a string");
        }
        const auto parsed_ds = parse_digest_scheme(*ds_str);
        if (!parsed_ds) {
            return std::unexpected(std::format("Unsupported digest_scheme '{}'", *ds_str));
        }
        ks.digest_scheme = *parsed_ds;
    } else if (ks.store_format == kStoreFormatV2) {
        return std::unexpected("Store format 'rrsk-store/0.2' requires explicit 'digest_scheme'");
    } else {
        // Legacy/transitional 'rrsk-store/0.1' without explicit digest_scheme:
        // Classify deterministically across V1_SequenceBound vs V2_Intrinsic, rejecting mixed schemes.
        std::size_t v1_matches = 0;
        std::size_t v2_matches = 0;
        std::size_t total = 0;
        for (const auto& [_, st_ptr] : ks.states) {
            if (!st_ptr) continue;
            ++total;
            if (compute_state_digest(*st_ptr, DigestScheme::V1_SequenceBound) == st_ptr->state_digest) {
                ++v1_matches;
            }
            if (compute_state_digest(*st_ptr, DigestScheme::V2_Intrinsic) == st_ptr->state_digest) {
                ++v2_matches;
            }
        }
        if (total == 0) {
            ks.digest_scheme = DigestScheme::V2_Intrinsic;
        } else if (v1_matches == total && v2_matches < total) {
            ks.digest_scheme = DigestScheme::V1_SequenceBound;
        } else if (v2_matches == total && v1_matches < total) {
            ks.digest_scheme = DigestScheme::V2_Intrinsic;
        } else if (v1_matches == total && v2_matches == total) {
            ks.digest_scheme = DigestScheme::V2_Intrinsic;
        } else if (v1_matches > 0 && v2_matches > 0) {
            ks.has_inconsistent_digest_scheme = true;
            ks.digest_scheme =
                (v1_matches >= v2_matches) ? DigestScheme::V1_SequenceBound : DigestScheme::V2_Intrinsic;
        } else {
            ks.digest_scheme =
                (v1_matches > v2_matches) ? DigestScheme::V1_SequenceBound : DigestScheme::V2_Intrinsic;
        }
    }

    return ks;
}

std::string_view operation_name(const Operation& op) noexcept {
    return std::visit(
        [](const auto& concrete) -> std::string_view {
            using T = std::decay_t<decltype(concrete)>;
            if constexpr (std::is_same_v<T, CreateSpaceOp>) return "create_space";
            if constexpr (std::is_same_v<T, RegisterMaterialityOp>) return "register_materiality";
            if constexpr (std::is_same_v<T, ConstituteIdentityOp>) return "constitute_identity";
            if constexpr (std::is_same_v<T, CharacterizeOp>) return "characterize";
            if constexpr (std::is_same_v<T, RelateOp>) return "relate";
            if constexpr (std::is_same_v<T, DefineContextOp>) return "define_context";
            if constexpr (std::is_same_v<T, TransitionStatusOp>) return "transition_status";
            if constexpr (std::is_same_v<T, ComposeSpacesOp>) return "compose_spaces";
            if constexpr (std::is_same_v<T, CorrespondOp>) return "correspond";
        },
        op);
}

json::Value operation_params_to_json(const Operation& op) {
    return std::visit(
        [](const auto& o) -> json::Value {
            using T = std::decay_t<decltype(o)>;
            json::Object obj;
            obj.emplace("provenance", to_json(o.provenance));

            if constexpr (std::is_same_v<T, CreateSpaceOp>) {
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("space_id", o.space_id);
            } else if constexpr (std::is_same_v<T, RegisterMaterialityOp>) {
                obj.emplace("digest", o.digest);
                obj.emplace("id", optional_string_json(o.id));
                obj.emplace("kind", o.kind);
                obj.emplace("locator", o.locator);
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("space_id", o.space_id);
            } else if constexpr (std::is_same_v<T, ConstituteIdentityOp>) {
                obj.emplace("context_id", optional_string_json(o.context_id));
                obj.emplace("id", optional_string_json(o.id));
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("space_id", o.space_id);
            } else if constexpr (std::is_same_v<T, CharacterizeOp>) {
                obj.emplace("context_id", optional_string_json(o.context_id));
                obj.emplace("dimension", o.dimension);
                obj.emplace("id", optional_string_json(o.id));
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("space_id", o.space_id);
                obj.emplace("supersedes", optional_string_json(o.supersedes));
                obj.emplace("target_id", o.target_id);
                obj.emplace("value", o.value);
            } else if constexpr (std::is_same_v<T, RelateOp>) {
                obj.emplace("context_id", optional_string_json(o.context_id));
                obj.emplace("id", optional_string_json(o.id));
                obj.emplace("kind", o.kind);
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("source_id", o.source_id);
                obj.emplace("space_id", o.space_id);
                obj.emplace("supersedes", optional_string_json(o.supersedes));
                obj.emplace("target_id", o.target_id);
            } else if constexpr (std::is_same_v<T, DefineContextOp>) {
                obj.emplace("id", optional_string_json(o.id));
                obj.emplace("kind", o.kind);
                obj.emplace("member_ids", string_vector_to_json(o.member_ids));
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("space_id", o.space_id);
            } else if constexpr (std::is_same_v<T, TransitionStatusOp>) {
                obj.emplace("new_status", std::string(to_string(o.new_status)));
                obj.emplace("space_id", o.space_id);
                obj.emplace("target_id", o.target_id);
            } else if constexpr (std::is_same_v<T, ComposeSpacesOp>) {
                obj.emplace("constituent_state_ids", string_vector_to_json(o.constituent_state_ids));
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("new_space_id", o.new_space_id);
            } else if constexpr (std::is_same_v<T, CorrespondOp>) {
                obj.emplace("id", optional_string_json(o.id));
                obj.emplace("kind", o.kind);
                obj.emplace("left_resource_id", o.left_resource_id);
                obj.emplace("left_state_id", o.left_state_id);
                obj.emplace("metadata", to_json(o.metadata));
                obj.emplace("right_resource_id", o.right_resource_id);
                obj.emplace("right_state_id", o.right_state_id);
                obj.emplace("space_id", o.space_id);
            }
            return json::Value{std::move(obj)};
        },
        op);
}

namespace {

[[nodiscard]] std::expected<Provenance, KernelError> parse_op_provenance(const json::Object& obj) {
    const auto it = obj.find("provenance");
    if (it == obj.end()) {
        return std::unexpected(KernelError{
            KernelErrorCode::MissingProvenance, "Operation missing required 'provenance' object", ""});
    }
    auto prov = provenance_from_json(it->second);
    if (!prov) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvalidParameter, "Invalid provenance payload", prov.error()});
    }
    return std::move(*prov);
}

[[nodiscard]] std::expected<Attributes, KernelError> parse_op_metadata(const json::Object& obj) {
    const auto it = obj.find("metadata");
    if (it == obj.end() || it->second.is_null()) {
        return Attributes{};
    }
    auto attrs = attributes_from_json(it->second);
    if (!attrs) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvalidParameter, "Invalid metadata payload", attrs.error()});
    }
    return std::move(*attrs);
}

[[nodiscard]] std::expected<std::string, KernelError> op_req_str(
    const json::Object& obj, std::string_view key) {
    auto r = required_string(obj, key);
    if (!r) {
        return std::unexpected(KernelError{KernelErrorCode::InvalidParameter, r.error(), std::string(key)});
    }
    return std::move(*r);
}

[[nodiscard]] std::expected<std::optional<std::string>, KernelError> op_opt_str(
    const json::Object& obj, std::string_view key) {
    auto r = optional_string(obj, key);
    if (!r) {
        return std::unexpected(KernelError{KernelErrorCode::InvalidParameter, r.error(), std::string(key)});
    }
    return std::move(*r);
}

}  // namespace

std::expected<Operation, KernelError> operation_from_json(
    std::string_view op_name, const json::Value& params) {
    const auto* obj = params.as_object();
    if (!obj) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvalidParameter, "Operation 'params' must be a JSON object", ""});
    }

    auto prov = parse_op_provenance(*obj);
    if (!prov) return std::unexpected(prov.error());

    auto meta = parse_op_metadata(*obj);
    if (!meta) return std::unexpected(meta.error());

    if (op_name == "create_space") {
        auto space_id = op_req_str(*obj, "space_id");
        if (!space_id) return std::unexpected(space_id.error());
        return CreateSpaceOp{std::move(*space_id), std::move(*meta), std::move(*prov)};
    }
    if (op_name == "register_materiality") {
        auto space_id = op_req_str(*obj, "space_id");
        auto id = op_opt_str(*obj, "id");
        auto kind = op_req_str(*obj, "kind");
        auto locator = op_req_str(*obj, "locator");
        auto digest = op_req_str(*obj, "digest");
        if (!space_id) return std::unexpected(space_id.error());
        if (!id) return std::unexpected(id.error());
        if (!kind) return std::unexpected(kind.error());
        if (!locator) return std::unexpected(locator.error());
        if (!digest) return std::unexpected(digest.error());
        return RegisterMaterialityOp{
            std::move(*space_id), std::move(*id), std::move(*kind),
            std::move(*locator), std::move(*digest), std::move(*meta), std::move(*prov)};
    }
    if (op_name == "constitute_identity") {
        auto space_id = op_req_str(*obj, "space_id");
        auto id = op_opt_str(*obj, "id");
        auto ctx = op_opt_str(*obj, "context_id");
        if (!space_id) return std::unexpected(space_id.error());
        if (!id) return std::unexpected(id.error());
        if (!ctx) return std::unexpected(ctx.error());
        return ConstituteIdentityOp{
            std::move(*space_id), std::move(*id), std::move(*ctx), std::move(*meta), std::move(*prov)};
    }
    if (op_name == "characterize") {
        auto space_id = op_req_str(*obj, "space_id");
        auto id = op_opt_str(*obj, "id");
        auto target_id = op_req_str(*obj, "target_id");
        auto dimension = op_req_str(*obj, "dimension");
        auto value = op_req_str(*obj, "value");
        auto ctx = op_opt_str(*obj, "context_id");
        auto sup = op_opt_str(*obj, "supersedes");
        if (!space_id) return std::unexpected(space_id.error());
        if (!id) return std::unexpected(id.error());
        if (!target_id) return std::unexpected(target_id.error());
        if (!dimension) return std::unexpected(dimension.error());
        if (!value) return std::unexpected(value.error());
        if (!ctx) return std::unexpected(ctx.error());
        if (!sup) return std::unexpected(sup.error());
        return CharacterizeOp{
            std::move(*space_id), std::move(*id), std::move(*target_id),
            std::move(*dimension), std::move(*value), std::move(*ctx),
            std::move(*sup), std::move(*meta), std::move(*prov)};
    }
    if (op_name == "relate") {
        auto space_id = op_req_str(*obj, "space_id");
        auto id = op_opt_str(*obj, "id");
        auto kind = op_req_str(*obj, "kind");
        auto source_id = op_req_str(*obj, "source_id");
        auto target_id = op_req_str(*obj, "target_id");
        auto ctx = op_opt_str(*obj, "context_id");
        auto sup = op_opt_str(*obj, "supersedes");
        if (!space_id) return std::unexpected(space_id.error());
        if (!id) return std::unexpected(id.error());
        if (!kind) return std::unexpected(kind.error());
        if (!source_id) return std::unexpected(source_id.error());
        if (!target_id) return std::unexpected(target_id.error());
        if (!ctx) return std::unexpected(ctx.error());
        if (!sup) return std::unexpected(sup.error());
        return RelateOp{
            std::move(*space_id), std::move(*id), std::move(*kind),
            std::move(*source_id), std::move(*target_id), std::move(*ctx),
            std::move(*sup), std::move(*meta), std::move(*prov)};
    }
    if (op_name == "define_context") {
        auto space_id = op_req_str(*obj, "space_id");
        auto id = op_opt_str(*obj, "id");
        auto kind = op_req_str(*obj, "kind");
        if (!space_id) return std::unexpected(space_id.error());
        if (!id) return std::unexpected(id.error());
        if (!kind) return std::unexpected(kind.error());
        const auto it = obj->find("member_ids");
        if (it == obj->end()) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvalidParameter, "Missing required field 'member_ids'", "member_ids"});
        }
        auto members = string_vector_from_json(it->second, "member_ids");
        if (!members) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvalidParameter, members.error(), "member_ids"});
        }
        return DefineContextOp{
            std::move(*space_id), std::move(*id), std::move(*kind),
            std::move(*members), std::move(*meta), std::move(*prov)};
    }
    if (op_name == "transition_status") {
        auto space_id = op_req_str(*obj, "space_id");
        auto target_id = op_req_str(*obj, "target_id");
        auto status_str = op_req_str(*obj, "new_status");
        if (!space_id) return std::unexpected(space_id.error());
        if (!target_id) return std::unexpected(target_id.error());
        if (!status_str) return std::unexpected(status_str.error());
        auto st = parse_assertion_status(*status_str);
        if (!st) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvalidParameter,
                std::format("Invalid assertion status '{}'", *status_str),
                "new_status"});
        }
        return TransitionStatusOp{
            std::move(*space_id), std::move(*target_id), *st, std::move(*prov)};
    }
    if (op_name == "compose_spaces") {
        auto new_space_id = op_req_str(*obj, "new_space_id");
        if (!new_space_id) return std::unexpected(new_space_id.error());
        const auto it = obj->find("constituent_state_ids");
        if (it == obj->end()) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvalidParameter,
                "Missing required field 'constituent_state_ids'",
                "constituent_state_ids"});
        }
        auto constituents = string_vector_from_json(it->second, "constituent_state_ids");
        if (!constituents) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvalidParameter, constituents.error(), "constituent_state_ids"});
        }
        return ComposeSpacesOp{
            std::move(*new_space_id), std::move(*constituents), std::move(*meta), std::move(*prov)};
    }
    if (op_name == "correspond") {
        auto space_id = op_req_str(*obj, "space_id");
        auto id = op_opt_str(*obj, "id");
        auto kind = op_req_str(*obj, "kind");
        auto ls = op_req_str(*obj, "left_state_id");
        auto lr = op_req_str(*obj, "left_resource_id");
        auto rs = op_req_str(*obj, "right_state_id");
        auto rr = op_req_str(*obj, "right_resource_id");
        if (!space_id) return std::unexpected(space_id.error());
        if (!id) return std::unexpected(id.error());
        if (!kind) return std::unexpected(kind.error());
        if (!ls) return std::unexpected(ls.error());
        if (!lr) return std::unexpected(lr.error());
        if (!rs) return std::unexpected(rs.error());
        if (!rr) return std::unexpected(rr.error());
        return CorrespondOp{
            std::move(*space_id), std::move(*id), std::move(*kind),
            std::move(*ls), std::move(*lr), std::move(*rs), std::move(*rr),
            std::move(*meta), std::move(*prov)};
    }

    return std::unexpected(KernelError{
        KernelErrorCode::UnknownOperation,
        std::format("Unknown operation '{}'", op_name),
        std::string(op_name)});
}

}  // namespace rrsk
