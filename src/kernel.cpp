#include "rrsk/kernel.hpp"

#include <algorithm>
#include <flat_set>
#include <format>
#include <ranges>

namespace rrsk {
namespace {

[[nodiscard]] bool has_process_provenance(const Provenance& p) noexcept {
    return is_non_empty_text(p.method) && is_non_empty_text(p.elaborated_by) &&
           is_non_empty_text(p.authorized_by) && is_non_empty_text(p.timestamp);
}

[[nodiscard]] std::expected<void, KernelError> validate_process_provenance(const Provenance& p) {
    if (!has_process_provenance(p)) {
        return std::unexpected(KernelError{
            KernelErrorCode::MissingProvenance,
            "Provenance requires non-empty method, elaborated_by, authorized_by, and timestamp",
            ""});
    }
    return {};
}

[[nodiscard]] std::expected<void, KernelError> validate_derived_provenance(
    const RepresentationState& state, const Provenance& p) {
    if (auto ok = validate_process_provenance(p); !ok) {
        return ok;
    }
    if (p.materiality_ids.empty()) {
        return std::unexpected(KernelError{
            KernelErrorCode::MissingProvenance,
            "Constituted resource requires at least one supporting materiality_id",
            ""});
    }
    for (const auto& mid : p.materiality_ids) {
        if (!state.materialities.contains(mid)) {
            return std::unexpected(KernelError{
                KernelErrorCode::ResourceNotFound,
                std::format("Referenced materiality '{}' does not exist in space '{}'", mid, state.space_id),
                mid});
        }
    }
    return {};
}

[[nodiscard]] std::expected<ResourceId, KernelError> allocate_resource_id(
    RepresentationState& state, const std::optional<ResourceId>& requested, std::string_view prefix) {
    if (requested.has_value()) {
        if (!is_valid_identifier(*requested)) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvalidIdentifier,
                std::format("Invalid resource identifier '{}'", *requested),
                *requested});
        }
        if (state.has_resource(*requested)) {
            return std::unexpected(KernelError{
                KernelErrorCode::ResourceAlreadyExists,
                std::format("Resource '{}' already exists in space '{}'", *requested, state.space_id),
                *requested});
        }
        return *requested;
    }
    while (true) {
        auto candidate = std::format("{}:{}_{}", state.space_id, prefix, state.next_resource_seq++);
        if (!state.has_resource(candidate)) {
            return candidate;
        }
    }
}

[[nodiscard]] std::expected<std::shared_ptr<const RepresentationState>, KernelError> find_head(
    const KernelState& ks, const SpaceId& space_id) {
    const auto sp_it = ks.spaces.find(space_id);
    if (sp_it == ks.spaces.end()) {
        return std::unexpected(KernelError{
            KernelErrorCode::SpaceNotFound,
            std::format("Representation space '{}' not found", space_id),
            space_id});
    }
    const auto st_it = ks.states.find(sp_it->second.head_state_id);
    if (st_it == ks.states.end() || !st_it->second) {
        return std::unexpected(KernelError{
            KernelErrorCode::StateNotFound,
            std::format("Head state '{}' for space '{}' not found",
                        sp_it->second.head_state_id, space_id),
            sp_it->second.head_state_id});
    }
    return st_it->second;
}

void add_origin(
    RepresentationState& state, const ResourceId& rid, const OriginContribution& origin) {
    auto& vec = state.origins[rid];
    if (std::ranges::find(vec, origin) == vec.end()) {
        vec.push_back(origin);
        std::ranges::sort(vec);
    }
}

template <typename MapT>
[[nodiscard]] std::expected<void, KernelError> merge_resource_map(
    RepresentationState& dst,
    MapT& dst_map,
    const MapT& src_map,
    ResourceKind expected_kind,
    const RepresentationState& constituent) {
    for (const auto& [rid, res] : src_map) {
        const auto existing_kind = dst.resource_kind(rid);
        if (!existing_kind.has_value()) {
            dst_map.insert_or_assign(rid, res);
        } else {
            if (*existing_kind != expected_kind) {
                return std::unexpected(KernelError{
                    KernelErrorCode::CompositionConflict,
                    std::format("Resource '{}' has conflicting kinds across composed states", rid),
                    rid});
            }
            const auto it = dst_map.find(rid);
            if (it == dst_map.end() || !(it->second == res)) {
                return std::unexpected(KernelError{
                    KernelErrorCode::CompositionConflict,
                    std::format("Resource '{}' has conflicting definitions across composed states", rid),
                    rid});
            }
        }

        if (const auto coit = constituent.origins.find(rid); coit != constituent.origins.end()) {
            for (const auto& prior : coit->second) {
                add_origin(dst, rid, prior);
            }
        }
        add_origin(dst, rid, OriginContribution{constituent.space_id, constituent.state_id});
    }
    return {};
}

[[nodiscard]] std::expected<TransitionOutcome, KernelError> finalize_transition(
    const KernelState& current,
    RepresentationState next_rep,
    const Operation& op,
    std::optional<ResourceId> affected_id,
    const Provenance& prov,
    bool is_new_space) {
    TransitionRecord tr;
    tr.sequence = current.next_transition_seq;
    tr.operation = std::string(operation_name(op));
    tr.space_id = next_rep.space_id;
    tr.resulting_state_id = next_rep.state_id;
    tr.parent_state_ids = next_rep.parent_state_ids;
    tr.affected_resource_id = std::move(affected_id);
    tr.parameters = operation_params_to_json(op);
    tr.provenance = prov;

    next_rep.transition = tr;
    next_rep.state_digest = compute_state_digest(next_rep, current.digest_scheme);

    KernelState next_ks = current;
    next_ks.next_transition_seq = current.next_transition_seq + 1;

    const auto next_stid = next_rep.state_id;
    const auto next_spid = next_rep.space_id;
    const auto res_id = tr.affected_resource_id;

    next_ks.states.insert_or_assign(
        next_stid, std::make_shared<const RepresentationState>(std::move(next_rep)));

    if (is_new_space) {
        SpaceRecord sp;
        sp.space_id = next_spid;
        sp.head_state_id = next_stid;
        sp.history.push_back(next_stid);
        next_ks.spaces.insert_or_assign(next_spid, std::move(sp));
    } else {
        auto& sp = next_ks.spaces.at(next_spid);
        sp.head_state_id = next_stid;
        sp.history.push_back(next_stid);
    }

    next_ks.transition_log.push_back(tr);

    const auto report = verify_invariants(next_ks);
    if (!report.ok()) {
        const auto& first = report.violations.front();
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            std::format("Invariant '{}' violated: {}", to_string(first.invariant), first.message),
            first.resource_id.empty() ? first.state_id : first.resource_id});
    }

    return TransitionOutcome{
        std::move(next_ks),
        next_stid,
        res_id,
        std::move(tr),
    };
}

}  // namespace

std::expected<TransitionOutcome, KernelError> Kernel::apply(
    const KernelState& current, const Operation& op) {
    return std::visit(
        [&](const auto& concrete) -> std::expected<TransitionOutcome, KernelError> {
            using T = std::decay_t<decltype(concrete)>;

            if constexpr (std::is_same_v<T, CreateSpaceOp>) {
                if (!is_valid_identifier(concrete.space_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidIdentifier,
                        std::format("Invalid space_id '{}'", concrete.space_id),
                        concrete.space_id});
                }
                if (current.spaces.contains(concrete.space_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::SpaceAlreadyExists,
                        std::format("Representation space '{}' already exists", concrete.space_id),
                        concrete.space_id});
                }
                if (auto ok = validate_process_provenance(concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }

                RepresentationState next;
                next.space_id = concrete.space_id;
                next.revision = 0;
                next.state_id = std::format("{}@r0", concrete.space_id);
                next.next_resource_seq = 1;
                next.metadata = concrete.metadata;

                return finalize_transition(
                    current, std::move(next), op, std::nullopt, concrete.provenance, true);
            } else if constexpr (std::is_same_v<T, RegisterMaterialityOp>) {
                auto head = find_head(current, concrete.space_id);
                if (!head) return std::unexpected(head.error());
                if (auto ok = validate_process_provenance(concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                if (!is_non_empty_text(concrete.kind) || !is_non_empty_text(concrete.locator) ||
                    !is_non_empty_text(concrete.digest)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidParameter,
                        "Materiality requires non-empty kind, locator, and digest",
                        ""});
                }
                for (const auto& mid : concrete.provenance.materiality_ids) {
                    if (!(*head)->materialities.contains(mid)) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::ResourceNotFound,
                            std::format("Supporting materiality '{}' not found", mid),
                            mid});
                    }
                }

                RepresentationState next = **head;
                next.revision = (*head)->revision + 1;
                next.state_id = std::format("{}@r{}", next.space_id, next.revision);
                next.parent_state_ids = {(*head)->state_id};

                auto rid = allocate_resource_id(next, concrete.id, "mat");
                if (!rid) return std::unexpected(rid.error());

                Materiality mat;
                mat.id = *rid;
                mat.kind = concrete.kind;
                mat.locator = concrete.locator;
                mat.digest = concrete.digest;
                mat.provenance = concrete.provenance;
                mat.metadata = concrete.metadata;

                next.materialities.insert_or_assign(*rid, std::move(mat));
                add_origin(next, *rid, OriginContribution{next.space_id, next.state_id});

                return finalize_transition(
                    current, std::move(next), op, *rid, concrete.provenance, false);
            } else if constexpr (std::is_same_v<T, ConstituteIdentityOp>) {
                auto head = find_head(current, concrete.space_id);
                if (!head) return std::unexpected(head.error());
                if (auto ok = validate_derived_provenance(**head, concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                if (concrete.context_id.has_value() &&
                    !(*head)->contexts.contains(*concrete.context_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Context '{}' not found in space '{}'",
                                    *concrete.context_id, concrete.space_id),
                        *concrete.context_id});
                }

                RepresentationState next = **head;
                next.revision = (*head)->revision + 1;
                next.state_id = std::format("{}@r{}", next.space_id, next.revision);
                next.parent_state_ids = {(*head)->state_id};

                auto rid = allocate_resource_id(next, concrete.id, "id");
                if (!rid) return std::unexpected(rid.error());

                Identity ident;
                ident.id = *rid;
                ident.context_id = concrete.context_id;
                ident.status = AssertionStatus::Active;
                ident.provenance = concrete.provenance;
                ident.metadata = concrete.metadata;

                next.identities.insert_or_assign(*rid, std::move(ident));
                add_origin(next, *rid, OriginContribution{next.space_id, next.state_id});

                return finalize_transition(
                    current, std::move(next), op, *rid, concrete.provenance, false);
            } else if constexpr (std::is_same_v<T, CharacterizeOp>) {
                auto head = find_head(current, concrete.space_id);
                if (!head) return std::unexpected(head.error());
                if (auto ok = validate_derived_provenance(**head, concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                if (!is_non_empty_text(concrete.dimension)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidParameter,
                        "Descriptor dimension must be non-empty",
                        "dimension"});
                }
                if (!(*head)->has_resource(concrete.target_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Descriptor target '{}' not found in space '{}'",
                                    concrete.target_id, concrete.space_id),
                        concrete.target_id});
                }
                if (concrete.context_id.has_value() &&
                    !(*head)->contexts.contains(*concrete.context_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Context '{}' not found in space '{}'",
                                    *concrete.context_id, concrete.space_id),
                        *concrete.context_id});
                }
                if (concrete.supersedes.has_value()) {
                    const auto kind = (*head)->resource_kind(*concrete.supersedes);
                    if (!kind.has_value()) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::ResourceNotFound,
                            std::format("Superseded descriptor '{}' not found", *concrete.supersedes),
                            *concrete.supersedes});
                    }
                    if (*kind != ResourceKind::Descriptor) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::InvalidResourceKind,
                            std::format("Resource '{}' is not a Descriptor", *concrete.supersedes),
                            *concrete.supersedes});
                    }
                }

                RepresentationState next = **head;
                next.revision = (*head)->revision + 1;
                next.state_id = std::format("{}@r{}", next.space_id, next.revision);
                next.parent_state_ids = {(*head)->state_id};

                auto rid = allocate_resource_id(next, concrete.id, "desc");
                if (!rid) return std::unexpected(rid.error());

                if (concrete.supersedes.has_value()) {
                    next.descriptors.at(*concrete.supersedes).status = AssertionStatus::Superseded;
                }

                Descriptor desc;
                desc.id = *rid;
                desc.target_id = concrete.target_id;
                desc.dimension = concrete.dimension;
                desc.value = concrete.value;
                desc.context_id = concrete.context_id;
                desc.supersedes = concrete.supersedes;
                desc.status = AssertionStatus::Active;
                desc.provenance = concrete.provenance;
                desc.metadata = concrete.metadata;

                next.descriptors.insert_or_assign(*rid, std::move(desc));
                add_origin(next, *rid, OriginContribution{next.space_id, next.state_id});

                return finalize_transition(
                    current, std::move(next), op, *rid, concrete.provenance, false);
            } else if constexpr (std::is_same_v<T, RelateOp>) {
                auto head = find_head(current, concrete.space_id);
                if (!head) return std::unexpected(head.error());
                if (auto ok = validate_derived_provenance(**head, concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                if (!is_non_empty_text(concrete.kind)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidParameter, "Relation kind must be non-empty", "kind"});
                }
                if (!(*head)->has_resource(concrete.source_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Relation source '{}' not found", concrete.source_id),
                        concrete.source_id});
                }
                if (!(*head)->has_resource(concrete.target_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Relation target '{}' not found", concrete.target_id),
                        concrete.target_id});
                }
                if (concrete.context_id.has_value() &&
                    !(*head)->contexts.contains(*concrete.context_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Context '{}' not found", *concrete.context_id),
                        *concrete.context_id});
                }
                if (concrete.supersedes.has_value()) {
                    const auto kind = (*head)->resource_kind(*concrete.supersedes);
                    if (!kind.has_value()) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::ResourceNotFound,
                            std::format("Superseded relation '{}' not found", *concrete.supersedes),
                            *concrete.supersedes});
                    }
                    if (*kind != ResourceKind::Relation) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::InvalidResourceKind,
                            std::format("Resource '{}' is not a Relation", *concrete.supersedes),
                            *concrete.supersedes});
                    }
                }

                RepresentationState next = **head;
                next.revision = (*head)->revision + 1;
                next.state_id = std::format("{}@r{}", next.space_id, next.revision);
                next.parent_state_ids = {(*head)->state_id};

                auto rid = allocate_resource_id(next, concrete.id, "rel");
                if (!rid) return std::unexpected(rid.error());

                if (concrete.supersedes.has_value()) {
                    next.relations.at(*concrete.supersedes).status = AssertionStatus::Superseded;
                }

                Relation rel;
                rel.id = *rid;
                rel.kind = concrete.kind;
                rel.source_id = concrete.source_id;
                rel.target_id = concrete.target_id;
                rel.context_id = concrete.context_id;
                rel.supersedes = concrete.supersedes;
                rel.status = AssertionStatus::Active;
                rel.provenance = concrete.provenance;
                rel.metadata = concrete.metadata;

                next.relations.insert_or_assign(*rid, std::move(rel));
                add_origin(next, *rid, OriginContribution{next.space_id, next.state_id});

                return finalize_transition(
                    current, std::move(next), op, *rid, concrete.provenance, false);
            } else if constexpr (std::is_same_v<T, DefineContextOp>) {
                auto head = find_head(current, concrete.space_id);
                if (!head) return std::unexpected(head.error());
                if (auto ok = validate_derived_provenance(**head, concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                if (!is_non_empty_text(concrete.kind)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidParameter, "Context kind must be non-empty", "kind"});
                }
                std::flat_set<ResourceId> seen_members;
                for (const auto& mid : concrete.member_ids) {
                    if (!seen_members.insert(mid).second) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::InvalidParameter,
                            std::format("Duplicate member '{}' in context", mid),
                            mid});
                    }
                    if (!(*head)->has_resource(mid)) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::ResourceNotFound,
                            std::format("Context member '{}' not found", mid),
                            mid});
                    }
                }

                RepresentationState next = **head;
                next.revision = (*head)->revision + 1;
                next.state_id = std::format("{}@r{}", next.space_id, next.revision);
                next.parent_state_ids = {(*head)->state_id};

                auto rid = allocate_resource_id(next, concrete.id, "ctx");
                if (!rid) return std::unexpected(rid.error());

                Context ctx;
                ctx.id = *rid;
                ctx.kind = concrete.kind;
                ctx.member_ids = concrete.member_ids;
                ctx.status = AssertionStatus::Active;
                ctx.provenance = concrete.provenance;
                ctx.metadata = concrete.metadata;

                next.contexts.insert_or_assign(*rid, std::move(ctx));
                add_origin(next, *rid, OriginContribution{next.space_id, next.state_id});

                return finalize_transition(
                    current, std::move(next), op, *rid, concrete.provenance, false);
            } else if constexpr (std::is_same_v<T, TransitionStatusOp>) {
                auto head = find_head(current, concrete.space_id);
                if (!head) return std::unexpected(head.error());
                if (auto ok = validate_process_provenance(concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                const auto kind = (*head)->resource_kind(concrete.target_id);
                if (!kind.has_value()) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Target resource '{}' not found", concrete.target_id),
                        concrete.target_id});
                }
                if (*kind == ResourceKind::Materiality) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ImmutableResource,
                        std::format("Materiality '{}' is immutable and cannot change assertion status",
                                    concrete.target_id),
                        concrete.target_id});
                }

                RepresentationState next = **head;
                next.revision = (*head)->revision + 1;
                next.state_id = std::format("{}@r{}", next.space_id, next.revision);
                next.parent_state_ids = {(*head)->state_id};

                switch (*kind) {
                    case ResourceKind::Identity:
                        next.identities.at(concrete.target_id).status = concrete.new_status;
                        break;
                    case ResourceKind::Descriptor:
                        next.descriptors.at(concrete.target_id).status = concrete.new_status;
                        break;
                    case ResourceKind::Relation:
                        next.relations.at(concrete.target_id).status = concrete.new_status;
                        break;
                    case ResourceKind::Context:
                        next.contexts.at(concrete.target_id).status = concrete.new_status;
                        break;
                    case ResourceKind::Correspondence:
                        next.correspondences.at(concrete.target_id).status = concrete.new_status;
                        break;
                    case ResourceKind::Materiality:
                        break;
                }

                return finalize_transition(
                    current, std::move(next), op, concrete.target_id, concrete.provenance, false);
            } else if constexpr (std::is_same_v<T, ComposeSpacesOp>) {
                if (!is_valid_identifier(concrete.new_space_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidIdentifier,
                        std::format("Invalid composed space_id '{}'", concrete.new_space_id),
                        concrete.new_space_id});
                }
                if (current.spaces.contains(concrete.new_space_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::SpaceAlreadyExists,
                        std::format("Representation space '{}' already exists", concrete.new_space_id),
                        concrete.new_space_id});
                }
                if (auto ok = validate_process_provenance(concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                if (concrete.constituent_state_ids.size() < 2) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidParameter,
                        "compose_spaces requires at least 2 constituent states",
                        "constituent_state_ids"});
                }

                std::flat_set<StateId> unique_constituents;
                std::vector<std::shared_ptr<const RepresentationState>> constituents;
                constituents.reserve(concrete.constituent_state_ids.size());

                std::uint64_t max_seq = 1;
                for (const auto& cstid : concrete.constituent_state_ids) {
                    if (!unique_constituents.insert(cstid).second) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::InvalidParameter,
                            std::format("Duplicate constituent state '{}' in compose_spaces", cstid),
                            cstid});
                    }
                    const auto sit = current.states.find(cstid);
                    if (sit == current.states.end() || !sit->second) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::StateNotFound,
                            std::format("Constituent state '{}' not found", cstid),
                            cstid});
                    }
                    max_seq = std::max(max_seq, sit->second->next_resource_seq);
                    constituents.push_back(sit->second);
                }

                RepresentationState next;
                next.space_id = concrete.new_space_id;
                next.revision = 0;
                next.state_id = std::format("{}@r0", concrete.new_space_id);
                next.parent_state_ids = concrete.constituent_state_ids;
                next.constituent_states = concrete.constituent_state_ids;
                next.next_resource_seq = max_seq;
                next.metadata = concrete.metadata;

                for (const auto& cptr : constituents) {
                    const auto& c = *cptr;
                    if (auto r = merge_resource_map(next, next.materialities, c.materialities, ResourceKind::Materiality, c); !r) return std::unexpected(r.error());
                    if (auto r = merge_resource_map(next, next.identities, c.identities, ResourceKind::Identity, c); !r) return std::unexpected(r.error());
                    if (auto r = merge_resource_map(next, next.descriptors, c.descriptors, ResourceKind::Descriptor, c); !r) return std::unexpected(r.error());
                    if (auto r = merge_resource_map(next, next.relations, c.relations, ResourceKind::Relation, c); !r) return std::unexpected(r.error());
                    if (auto r = merge_resource_map(next, next.contexts, c.contexts, ResourceKind::Context, c); !r) return std::unexpected(r.error());
                    if (auto r = merge_resource_map(next, next.correspondences, c.correspondences, ResourceKind::Correspondence, c); !r) return std::unexpected(r.error());
                }

                for (const auto& mid : concrete.provenance.materiality_ids) {
                    if (!next.materialities.contains(mid)) {
                        return std::unexpected(KernelError{
                            KernelErrorCode::ResourceNotFound,
                            std::format("Referenced materiality '{}' not found in composed space", mid),
                            mid});
                    }
                }

                return finalize_transition(
                    current, std::move(next), op, std::nullopt, concrete.provenance, true);
            } else if constexpr (std::is_same_v<T, CorrespondOp>) {
                auto head = find_head(current, concrete.space_id);
                if (!head) return std::unexpected(head.error());
                if (auto ok = validate_derived_provenance(**head, concrete.provenance); !ok) {
                    return std::unexpected(ok.error());
                }
                if (!is_non_empty_text(concrete.kind)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidParameter,
                        "Correspondence kind must be non-empty",
                        "kind"});
                }
                if (concrete.left_state_id == concrete.right_state_id) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::InvalidParameter,
                        "Correspondence must connect resources from two distinct states",
                        concrete.left_state_id});
                }

                const auto lit = current.states.find(concrete.left_state_id);
                if (lit == current.states.end() || !lit->second) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::StateNotFound,
                        std::format("Left state '{}' not found", concrete.left_state_id),
                        concrete.left_state_id});
                }
                const auto rit = current.states.find(concrete.right_state_id);
                if (rit == current.states.end() || !rit->second) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::StateNotFound,
                        std::format("Right state '{}' not found", concrete.right_state_id),
                        concrete.right_state_id});
                }
                if (!lit->second->has_resource(concrete.left_resource_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Left resource '{}' not found in state '{}'",
                                    concrete.left_resource_id, concrete.left_state_id),
                        concrete.left_resource_id});
                }
                if (!rit->second->has_resource(concrete.right_resource_id)) {
                    return std::unexpected(KernelError{
                        KernelErrorCode::ResourceNotFound,
                        std::format("Right resource '{}' not found in state '{}'",
                                    concrete.right_resource_id, concrete.right_state_id),
                        concrete.right_resource_id});
                }

                RepresentationState next = **head;
                next.revision = (*head)->revision + 1;
                next.state_id = std::format("{}@r{}", next.space_id, next.revision);
                next.parent_state_ids = {(*head)->state_id};

                auto rid = allocate_resource_id(next, concrete.id, "corr");
                if (!rid) return std::unexpected(rid.error());

                Correspondence corr;
                corr.id = *rid;
                corr.kind = concrete.kind;
                corr.left_state_id = concrete.left_state_id;
                corr.left_resource_id = concrete.left_resource_id;
                corr.right_state_id = concrete.right_state_id;
                corr.right_resource_id = concrete.right_resource_id;
                corr.status = AssertionStatus::Active;
                corr.provenance = concrete.provenance;
                corr.metadata = concrete.metadata;

                next.correspondences.insert_or_assign(*rid, std::move(corr));
                add_origin(next, *rid, OriginContribution{next.space_id, next.state_id});

                return finalize_transition(
                    current, std::move(next), op, *rid, concrete.provenance, false);
            }
        },
        op);
}

std::expected<std::shared_ptr<const RepresentationState>, KernelError> Kernel::get_head_state(
    const KernelState& state, const SpaceId& space_id) {
    return find_head(state, space_id);
}

std::expected<std::shared_ptr<const RepresentationState>, KernelError> Kernel::get_state(
    const KernelState& state, const StateId& state_id) {
    const auto it = state.states.find(state_id);
    if (it == state.states.end() || !it->second) {
        return std::unexpected(KernelError{
            KernelErrorCode::StateNotFound,
            std::format("State '{}' not found", state_id),
            state_id});
    }
    return it->second;
}

std::expected<std::vector<std::shared_ptr<const RepresentationState>>, KernelError> Kernel::get_trajectory(
    const KernelState& state, const SpaceId& space_id) {
    const auto sp_it = state.spaces.find(space_id);
    if (sp_it == state.spaces.end()) {
        return std::unexpected(KernelError{
            KernelErrorCode::SpaceNotFound,
            std::format("Representation space '{}' not found", space_id),
            space_id});
    }
    std::vector<std::shared_ptr<const RepresentationState>> out;
    out.reserve(sp_it->second.history.size());
    for (const auto& stid : sp_it->second.history) {
        auto st = get_state(state, stid);
        if (!st) return std::unexpected(st.error());
        out.push_back(std::move(*st));
    }
    return out;
}

std::expected<ProvenanceTrace, KernelError> Kernel::trace_provenance(
    const KernelState& state, const StateId& state_id, const ResourceId& resource_id) {
    auto st = get_state(state, state_id);
    if (!st) return std::unexpected(st.error());

    const auto kind = (*st)->resource_kind(resource_id);
    const auto prov = (*st)->resource_provenance(resource_id);
    if (!kind.has_value() || !prov.has_value()) {
        return std::unexpected(KernelError{
            KernelErrorCode::ResourceNotFound,
            std::format("Resource '{}' not found in state '{}'", resource_id, state_id),
            resource_id});
    }

    ProvenanceTrace trace;
    trace.state_id = state_id;
    trace.resource_id = resource_id;
    trace.kind = *kind;
    trace.provenance = *prov;

    for (const auto& mid : prov->materiality_ids) {
        if (const auto mit = (*st)->materialities.find(mid); mit != (*st)->materialities.end()) {
            trace.resolved_materialities.push_back(mit->second);
        }
    }
    if (const auto oit = (*st)->origins.find(resource_id); oit != (*st)->origins.end()) {
        trace.origins = oit->second;
    }
    return trace;
}

std::expected<std::vector<ResourceId>, KernelError> Kernel::project_constituent(
    const KernelState& state, const StateId& composed_state_id, const SpaceId& origin_space_id) {
    auto st = get_state(state, composed_state_id);
    if (!st) return std::unexpected(st.error());

    std::vector<ResourceId> result;
    for (const auto& [rid, vec] : (*st)->origins) {
        const bool from_origin = std::ranges::any_of(vec, [&](const OriginContribution& oc) {
            return oc.space_id == origin_space_id;
        });
        if (from_origin) {
            result.push_back(rid);
        }
    }
    std::ranges::sort(result);
    return result;
}

std::expected<bool, KernelError> Kernel::verify_replay_predictability(const KernelState& state) {
    KernelState replayed;
    replayed.store_format = state.store_format;
    replayed.digest_scheme = state.digest_scheme;
    for (const auto& tr : state.transition_log) {
        auto op = operation_from_json(tr.operation, tr.parameters);
        if (!op) {
            return std::unexpected(op.error());
        }
        auto outcome = Kernel::apply(replayed, *op);
        if (!outcome) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvariantViolation,
                std::format("Deterministic replay failed at sequence #{}: {}",
                            tr.sequence, outcome.error().message),
                tr.resulting_state_id});
        }
        if (outcome->resulting_state_id != tr.resulting_state_id) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvariantViolation,
                std::format("Replay state_id mismatch at #{}: expected '{}', got '{}'",
                            tr.sequence, tr.resulting_state_id, outcome->resulting_state_id),
                tr.resulting_state_id});
        }
        const auto orig_it = state.states.find(tr.resulting_state_id);
        const auto rep_it = outcome->state.states.find(outcome->resulting_state_id);
        if (orig_it == state.states.end() || !orig_it->second ||
            rep_it == outcome->state.states.end() || !rep_it->second) {
            return std::unexpected(KernelError{
                KernelErrorCode::StateNotFound,
                "Missing state during deterministic replay check",
                tr.resulting_state_id});
        }
        if (orig_it->second->state_digest != rep_it->second->state_digest) {
            return std::unexpected(KernelError{
                KernelErrorCode::InvariantViolation,
                std::format("Replay digest divergence at '{}': expected {}, got {}",
                            tr.resulting_state_id, orig_it->second->state_digest,
                            rep_it->second->state_digest),
                tr.resulting_state_id});
        }
        replayed = std::move(outcome->state);
    }

    if (replayed.spaces != state.spaces || replayed.states.size() != state.states.size()) {
        return std::unexpected(KernelError{
            KernelErrorCode::InvariantViolation,
            "Replayed KernelState structure diverges from target KernelState",
            ""});
    }
    return true;
}

}  // namespace rrsk

