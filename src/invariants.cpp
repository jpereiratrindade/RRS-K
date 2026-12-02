#include "rrsk/invariants.hpp"

#include <algorithm>
#include <flat_set>
#include <format>

namespace rrsk {
namespace {

constexpr InvariantId kAllInvariants[] = {
    InvariantId::Identity,
    InvariantId::Multiplicity,
    InvariantId::Extensibility,
    InvariantId::Integrity,
    InvariantId::Provenance,
    InvariantId::Continuity,
    InvariantId::Composition,
    InvariantId::Recoverability,
    InvariantId::Predictability,
};

[[nodiscard]] bool has_process_provenance(const Provenance& p) noexcept {
    return is_non_empty_text(p.method) && is_non_empty_text(p.elaborated_by) &&
           is_non_empty_text(p.authorized_by) && is_non_empty_text(p.timestamp);
}

[[nodiscard]] bool contains_origin(
    const std::vector<OriginContribution>& vec, const OriginContribution& target) noexcept {
    return std::ranges::find(vec, target) != vec.end();
}

enum class VisitColor { Unvisited, Visiting, Visited };

bool has_cycle_dfs(
    const StateId& stid,
    const KernelState& ks,
    std::flat_map<StateId, VisitColor>& colors) {
    const auto color_it = colors.find(stid);
    if (color_it != colors.end()) {
        if (color_it->second == VisitColor::Visiting) {
            return true;
        }
        if (color_it->second == VisitColor::Visited) {
            return false;
        }
    }
    colors.insert_or_assign(stid, VisitColor::Visiting);
    const auto st_it = ks.states.find(stid);
    if (st_it != ks.states.end() && st_it->second) {
        for (const auto& pid : st_it->second->parent_state_ids) {
            if (has_cycle_dfs(pid, ks, colors)) {
                return true;
            }
        }
        for (const auto& cid : st_it->second->constituent_states) {
            if (has_cycle_dfs(cid, ks, colors)) {
                return true;
            }
        }
    }
    colors.insert_or_assign(stid, VisitColor::Visited);
    return false;
}

template <typename MapT>
bool has_supersedes_cycle(const ResourceId& start_id, const MapT& resources) {
    std::flat_set<ResourceId> visited;
    std::optional<ResourceId> cur = start_id;
    while (cur.has_value()) {
        if (!visited.insert(*cur).second) {
            return true;
        }
        const auto it = resources.find(*cur);
        if (it == resources.end()) {
            return false;
        }
        cur = it->second.supersedes;
    }
    return false;
}

}  // namespace

InvariantReport verify_invariants(const KernelState& state) {
    InvariantReport report;
    for (const auto inv : kAllInvariants) {
        report.summary.insert_or_assign(inv, true);
    }

    auto record = [&](InvariantId inv, const StateId& stid, const ResourceId& rid, std::string msg) {
        report.summary.insert_or_assign(inv, false);
        report.violations.push_back(InvariantViolation{inv, stid, rid, std::move(msg)});
    };

    if (state.has_inconsistent_digest_scheme) {
        record(InvariantId::Integrity, "", "",
               "Inconsistent mix of rrsk-digest/0.1 and rrsk-digest/0.2 states in store");
    }
    if (state.store_format == kStoreFormatV2 && state.digest_scheme != DigestScheme::V2_Intrinsic) {
        record(InvariantId::Integrity, "", "",
               "Store format rrsk-store/0.2 requires digest_scheme rrsk-digest/0.2");
    }

    // 1. Validate state map entries and DAG acyclicity
    for (const auto& [stid, s_ptr] : state.states) {
        if (!s_ptr) {
            record(InvariantId::Recoverability, stid, "", "Null RepresentationState snapshot in store");
            continue;
        }
        if (s_ptr->state_id != stid) {
            record(InvariantId::Integrity, stid, "",
                   std::format("State key '{}' mismatches internal state_id '{}'", stid, s_ptr->state_id));
        }
    }

    {
        std::flat_map<StateId, VisitColor> colors;
        for (const auto& [stid, s_ptr] : state.states) {
            if (s_ptr && has_cycle_dfs(stid, state, colors)) {
                record(InvariantId::Integrity, stid, "", "Cycle detected in representation state DAG");
                break;
            }
        }
    }

    // 2. Validate spaces & trajectories (Continuity + Recoverability)
    for (const auto& [sid, sp] : state.spaces) {
        if (sp.space_id != sid) {
            record(InvariantId::Integrity, sp.head_state_id, "",
                   std::format("Space key '{}' mismatches SpaceRecord.space_id '{}'", sid, sp.space_id));
        }
        if (sp.history.empty()) {
            record(InvariantId::Continuity, "", "",
                   std::format("Space '{}' has empty state history", sid));
            continue;
        }
        if (sp.history.back() != sp.head_state_id) {
            record(InvariantId::Continuity, sp.head_state_id, "",
                   std::format("Space '{}' head_state_id does not match last entry in history", sid));
        }
        for (std::size_t idx = 0; idx < sp.history.size(); ++idx) {
            const auto& h_stid = sp.history[idx];
            const auto st_it = state.states.find(h_stid);
            if (st_it == state.states.end() || !st_it->second) {
                record(InvariantId::Recoverability, h_stid, "",
                       std::format("History entry '{}' for space '{}' is missing", h_stid, sid));
                continue;
            }
            const auto& s = *st_it->second;
            if (s.space_id != sid) {
                record(InvariantId::Integrity, h_stid, "",
                       std::format("State '{}' in space '{}' belongs to '{}'", h_stid, sid, s.space_id));
            }
            if (s.revision != static_cast<std::uint64_t>(idx)) {
                record(InvariantId::Continuity, h_stid, "",
                       std::format("Expected revision {} in space '{}' trajectory, got {}",
                                   idx, sid, s.revision));
            }
        }
    }

    // 3. Per-state invariant checks
    for (const auto& [stid, s_ptr] : state.states) {
        if (!s_ptr) {
            continue;
        }
        const auto& s = *s_ptr;

        if (!is_valid_identifier(s.space_id)) {
            record(InvariantId::Integrity, stid, "", "Invalid space_id in RepresentationState");
        }
        if (!has_process_provenance(s.transition.provenance)) {
            record(InvariantId::Provenance, stid, "", "State transition missing required process provenance");
        }
        if (s.revision > 0 && s.parent_state_ids.empty()) {
            record(InvariantId::Continuity, stid, "", "Non-root revision must reference parent state(s)");
        }

        // Global ID uniqueness across all 6 resource tables
        std::flat_set<ResourceId> seen_ids;
        auto register_id = [&](const ResourceId& map_key, const ResourceId& item_id, bool is_identity) {
            if (map_key != item_id) {
                record(InvariantId::Integrity, stid, item_id,
                       std::format("Resource map key '{}' mismatches resource id '{}'", map_key, item_id));
            }
            if (!is_valid_identifier(item_id)) {
                record(InvariantId::Integrity, stid, item_id, "Invalid resource identifier");
            }
            if (!seen_ids.insert(item_id).second) {
                record(InvariantId::Integrity, stid, item_id, "Duplicate ResourceId across resource kinds");
                if (is_identity) {
                    record(InvariantId::Identity, stid, item_id, "Identity ResourceId collides with another resource");
                }
            }
        };

        for (const auto& [k, m] : s.materialities) {
            register_id(k, m.id, false);
            if (!is_non_empty_text(m.kind) || !is_non_empty_text(m.locator) || !is_non_empty_text(m.digest)) {
                record(InvariantId::Provenance, stid, m.id,
                       "Materiality must have non-empty kind, locator, and digest");
            }
            if (!is_non_empty_text(m.kind)) {
                record(InvariantId::Extensibility, stid, m.id, "Materiality kind must be non-empty");
            }
            if (!has_process_provenance(m.provenance)) {
                record(InvariantId::Provenance, stid, m.id, "Materiality missing process provenance");
            }
            for (const auto& ref_mid : m.provenance.materiality_ids) {
                if (!s.materialities.contains(ref_mid)) {
                    record(InvariantId::Provenance, stid, m.id,
                           std::format("Materiality references missing supporting materiality '{}'", ref_mid));
                }
            }
        }

        auto check_derived_provenance = [&](const ResourceId& rid, const Provenance& prov) {
            if (!has_process_provenance(prov)) {
                record(InvariantId::Provenance, stid, rid, "Resource missing required process provenance");
            }
            if (prov.materiality_ids.empty()) {
                record(InvariantId::Provenance, stid, rid,
                       "Constituted resource must reference at least one Materiality");
            }
            for (const auto& mid : prov.materiality_ids) {
                if (!s.materialities.contains(mid)) {
                    record(InvariantId::Provenance, stid, rid,
                           std::format("Referenced materiality '{}' does not exist in state", mid));
                }
            }
        };

        for (const auto& [k, id_res] : s.identities) {
            register_id(k, id_res.id, true);
            check_derived_provenance(id_res.id, id_res.provenance);
            if (id_res.context_id.has_value() && !s.contexts.contains(*id_res.context_id)) {
                record(InvariantId::Integrity, stid, id_res.id,
                       std::format("Identity references missing context '{}'", *id_res.context_id));
            }
        }

        for (const auto& [k, d] : s.descriptors) {
            register_id(k, d.id, false);
            check_derived_provenance(d.id, d.provenance);
            if (!is_non_empty_text(d.dimension)) {
                record(InvariantId::Extensibility, stid, d.id, "Descriptor dimension must be non-empty");
            }
            if (!s.has_resource(d.target_id)) {
                record(InvariantId::Integrity, stid, d.id,
                       std::format("Descriptor target '{}' does not exist in state", d.target_id));
            }
            if (d.target_id == d.id) {
                record(InvariantId::Integrity, stid, d.id, "Descriptor cannot target itself");
            }
            if (d.context_id.has_value() && !s.contexts.contains(*d.context_id)) {
                record(InvariantId::Integrity, stid, d.id,
                       std::format("Descriptor references missing context '{}'", *d.context_id));
            }
            if (d.supersedes.has_value()) {
                if (*d.supersedes == d.id) {
                    record(InvariantId::Integrity, stid, d.id, "Descriptor cannot supersede itself");
                } else if (!s.descriptors.contains(*d.supersedes)) {
                    record(InvariantId::Integrity, stid, d.id,
                           std::format("Superseded descriptor '{}' does not exist", *d.supersedes));
                } else if (has_supersedes_cycle(d.id, s.descriptors)) {
                    record(InvariantId::Integrity, stid, d.id, "Cycle detected in descriptor supersedes chain");
                }
            }
        }

        for (const auto& [k, r] : s.relations) {
            register_id(k, r.id, false);
            check_derived_provenance(r.id, r.provenance);
            if (!is_non_empty_text(r.kind)) {
                record(InvariantId::Extensibility, stid, r.id, "Relation kind must be non-empty");
            }
            if (!s.has_resource(r.source_id)) {
                record(InvariantId::Integrity, stid, r.id,
                       std::format("Relation source '{}' does not exist in state", r.source_id));
            }
            if (!s.has_resource(r.target_id)) {
                record(InvariantId::Integrity, stid, r.id,
                       std::format("Relation target '{}' does not exist in state", r.target_id));
            }
            if (r.context_id.has_value() && !s.contexts.contains(*r.context_id)) {
                record(InvariantId::Integrity, stid, r.id,
                       std::format("Relation references missing context '{}'", *r.context_id));
            }
            if (r.supersedes.has_value()) {
                if (*r.supersedes == r.id) {
                    record(InvariantId::Integrity, stid, r.id, "Relation cannot supersede itself");
                } else if (!s.relations.contains(*r.supersedes)) {
                    record(InvariantId::Integrity, stid, r.id,
                           std::format("Superseded relation '{}' does not exist", *r.supersedes));
                } else if (has_supersedes_cycle(r.id, s.relations)) {
                    record(InvariantId::Integrity, stid, r.id, "Cycle detected in relation supersedes chain");
                }
            }
        }

        for (const auto& [k, c] : s.contexts) {
            register_id(k, c.id, false);
            check_derived_provenance(c.id, c.provenance);
            if (!is_non_empty_text(c.kind)) {
                record(InvariantId::Extensibility, stid, c.id, "Context kind must be non-empty");
            }
            std::flat_set<ResourceId> seen_members;
            for (const auto& mid : c.member_ids) {
                if (!seen_members.insert(mid).second) {
                    record(InvariantId::Integrity, stid, c.id,
                           std::format("Duplicate member '{}' in context", mid));
                }
                if (mid == c.id) {
                    record(InvariantId::Integrity, stid, c.id, "Context cannot list itself as member");
                } else if (!s.has_resource(mid)) {
                    record(InvariantId::Integrity, stid, c.id,
                           std::format("Context member '{}' does not exist in state", mid));
                }
            }
        }

        for (const auto& [k, corr] : s.correspondences) {
            register_id(k, corr.id, false);
            check_derived_provenance(corr.id, corr.provenance);
            if (!is_non_empty_text(corr.kind)) {
                record(InvariantId::Extensibility, stid, corr.id, "Correspondence kind must be non-empty");
            }
            if (corr.left_state_id == corr.right_state_id) {
                record(InvariantId::Integrity, stid, corr.id,
                       "Correspondence must link resources across two distinct states");
            }
            const auto lit = state.states.find(corr.left_state_id);
            const auto rit = state.states.find(corr.right_state_id);
            if (lit == state.states.end() || !lit->second) {
                record(InvariantId::Integrity, stid, corr.id,
                       std::format("Correspondence left_state_id '{}' not found", corr.left_state_id));
            } else if (!lit->second->has_resource(corr.left_resource_id)) {
                record(InvariantId::Integrity, stid, corr.id,
                       std::format("Correspondence left_resource_id '{}' not found in '{}'",
                                   corr.left_resource_id, corr.left_state_id));
            }
            if (rit == state.states.end() || !rit->second) {
                record(InvariantId::Integrity, stid, corr.id,
                       std::format("Correspondence right_state_id '{}' not found", corr.right_state_id));
            } else if (!rit->second->has_resource(corr.right_resource_id)) {
                record(InvariantId::Integrity, stid, corr.id,
                       std::format("Correspondence right_resource_id '{}' not found in '{}'",
                                   corr.right_resource_id, corr.right_state_id));
            }
        }

        // Recoverability: every resource must carry at least one OriginContribution
        for (const auto& rid : seen_ids) {
            const auto oit = s.origins.find(rid);
            if (oit == s.origins.end() || oit->second.empty()) {
                record(InvariantId::Recoverability, stid, rid,
                       "Resource missing OriginContribution entry");
            }
        }

        // Continuity & Identity preservation across parent states
        for (const auto& pid : s.parent_state_ids) {
            const auto pit = state.states.find(pid);
            if (pit == state.states.end() || !pit->second) {
                record(InvariantId::Recoverability, stid, "",
                       std::format("Parent state '{}' is missing from store", pid));
                continue;
            }
            const auto& parent = *pit->second;
            if (parent.space_id == s.space_id && s.revision != parent.revision + 1) {
                record(InvariantId::Continuity, stid, "",
                       std::format("Same-space revision jump from {} to {}", parent.revision, s.revision));
            }
            for (const auto& [iid, _] : parent.identities) {
                if (!s.identities.contains(iid)) {
                    record(InvariantId::Identity, stid, iid,
                           std::format("Identity '{}' from parent '{}' lost in descendant state", iid, pid));
                }
            }
            for (const auto& prid : parent.all_resource_ids()) {
                if (!s.has_resource(prid)) {
                    record(InvariantId::Continuity, stid, prid,
                           std::format("Resource '{}' from parent '{}' erased in descendant state", prid, pid));
                }
            }
        }

        // Composition checks
        if (!s.constituent_states.empty()) {
            if (s.constituent_states.size() < 2) {
                record(InvariantId::Composition, stid, "",
                       "Composed state must combine at least 2 constituent states");
            }
            for (const auto& cid : s.constituent_states) {
                const auto cit = state.states.find(cid);
                if (cit == state.states.end() || !cit->second) {
                    record(InvariantId::Recoverability, stid, "",
                           std::format("Constituent state '{}' is missing from store", cid));
                    continue;
                }
                const auto& constituent = *cit->second;
                const OriginContribution expected_origin{constituent.space_id, constituent.state_id};
                const auto s_origins_it = [&](const ResourceId& rid) {
                    return s.origins.find(rid);
                };

                for (const auto& crid : constituent.all_resource_ids()) {
                    const auto c_kind = constituent.resource_kind(crid);
                    const auto s_kind = s.resource_kind(crid);
                    if (!s_kind.has_value() || s_kind != c_kind) {
                        record(InvariantId::Composition, stid, crid,
                               std::format("Resource '{}' from constituent '{}' missing or kind-changed in composition",
                                           crid, cid));
                        continue;
                    }
                    const auto c_prov = constituent.resource_provenance(crid);
                    const auto s_prov = s.resource_provenance(crid);
                    if (!c_prov || !s_prov || *c_prov != *s_prov) {
                        record(InvariantId::Composition, stid, crid,
                               std::format("Provenance of resource '{}' from constituent '{}' not preserved",
                                           crid, cid));
                    }
                    const auto oit = s_origins_it(crid);
                    if (oit == s.origins.end() || !contains_origin(oit->second, expected_origin)) {
                        record(InvariantId::Composition, stid, crid,
                               std::format("Missing origin contribution ({}, {}) for resource '{}'",
                                           expected_origin.space_id, expected_origin.state_id, crid));
                    }
                    if (const auto coit = constituent.origins.find(crid); coit != constituent.origins.end()) {
                        for (const auto& prior_origin : coit->second) {
                            if (oit == s.origins.end() || !contains_origin(oit->second, prior_origin)) {
                                record(InvariantId::Composition, stid, crid,
                                       std::format("Transitive origin ({}, {}) lost in composition",
                                                   prior_origin.space_id, prior_origin.state_id));
                            }
                        }
                    }
                }
            }
        }

        // Canonical digest check (Integrity) using explicit/resolved DigestScheme
        const auto expected_digest = compute_state_digest(s, state.digest_scheme);
        if (s.state_digest != expected_digest) {
            record(InvariantId::Integrity, stid, "",
                   std::format("State digest mismatch ({}): expected {}, got {}",
                               to_string(state.digest_scheme), expected_digest, s.state_digest));
        }
    }

    // 4. Predictability: contiguous transition log matching state snapshots
    if (state.next_transition_seq != static_cast<std::uint64_t>(state.transition_log.size()) + 1) {
        record(InvariantId::Predictability, "", "",
               "next_transition_seq does not equal transition_log.size() + 1");
    }
    for (std::size_t i = 0; i < state.transition_log.size(); ++i) {
        const auto& tr = state.transition_log[i];
        const auto expected_seq = static_cast<std::uint64_t>(i) + 1;
        if (tr.sequence != expected_seq) {
            record(InvariantId::Predictability, tr.resulting_state_id, "",
                   std::format("Transition log sequence gap: expected {}, got {}", expected_seq, tr.sequence));
        }
        const auto sit = state.states.find(tr.resulting_state_id);
        if (sit == state.states.end() || !sit->second) {
            record(InvariantId::Recoverability, tr.resulting_state_id, "",
                   std::format("Transition log entry #{} points to missing state '{}'",
                               tr.sequence, tr.resulting_state_id));
        } else {
            const auto& s = *sit->second;
            if (s.transition.sequence != tr.sequence || s.transition.operation != tr.operation) {
                record(InvariantId::Predictability, tr.resulting_state_id, "",
                       "Transition log entry mismatches snapshot transition record");
            }
        }
    }

    // 5. MigrationRecord verification (Continuity, Provenance, Integrity)
    std::flat_set<std::string> seen_migration_ids;
    for (const auto& mr : state.migrations) {
        if (!is_non_empty_text(mr.migration_id)) {
            record(InvariantId::Provenance, "", "", "MigrationRecord missing migration_id");
        } else if (!seen_migration_ids.insert(mr.migration_id).second) {
            record(InvariantId::Integrity, "", mr.migration_id,
                   std::format("Duplicate migration_id '{}'", mr.migration_id));
        }
        if (!is_non_empty_text(mr.source_store_sha256)) {
            record(InvariantId::Provenance, "", mr.migration_id,
                   "MigrationRecord missing source_store_sha256");
        }
        if (!has_process_provenance(mr.provenance)) {
            record(InvariantId::Provenance, "", mr.migration_id,
                   "MigrationRecord missing required process provenance");
        }
        const auto expected_mr_digest = compute_migration_header_digest(mr);
        if (mr.record_digest != expected_mr_digest) {
            record(InvariantId::Integrity, "", mr.migration_id,
                   std::format("MigrationRecord header digest mismatch: expected {}, got {}",
                               expected_mr_digest, mr.record_digest));
        }
        std::flat_set<StateId> seen_corr_states;
        for (const auto& corr : mr.state_correspondences) {
            if (!seen_corr_states.insert(corr.state_id).second) {
                record(InvariantId::Integrity, corr.state_id, mr.migration_id,
                       std::format("Duplicate state correspondence '{}' in migration '{}'",
                                   corr.state_id, mr.migration_id));
            }
            if (corr.original_sequence == 0) {
                record(InvariantId::Continuity, corr.state_id, mr.migration_id,
                       "StateDigestCorrespondence original_sequence must be >= 1");
            }
            const auto sit = state.states.find(corr.state_id);
            if (sit == state.states.end() || !sit->second) {
                record(InvariantId::Recoverability, corr.state_id, mr.migration_id,
                       std::format("Migration '{}' references missing state '{}'",
                                   mr.migration_id, corr.state_id));
                continue;
            }
            const auto& s = *sit->second;
            const auto recomputed_from =
                compute_state_digest(s, corr.from_digest_scheme, corr.original_sequence);
            if (recomputed_from != corr.from_digest) {
                record(InvariantId::Continuity, corr.state_id, mr.migration_id,
                       std::format("Legacy digest proof failed for '{}' (seq {}): expected {}, got {}",
                                   corr.state_id, corr.original_sequence, recomputed_from, corr.from_digest));
            }
            const auto recomputed_to =
                compute_state_digest(s, corr.to_digest_scheme, s.transition.sequence);
            if (recomputed_to != corr.to_digest || corr.to_digest != s.state_digest) {
                record(InvariantId::Continuity, corr.state_id, mr.migration_id,
                       std::format("Migrated digest proof failed for '{}': expected {}, got {}",
                                   corr.state_id, s.state_digest, corr.to_digest));
            }
        }
    }

    return report;
}

json::Value to_json(const InvariantReport& report) {
    json::Object summary_obj;
    for (const auto& [inv, passed] : report.summary) {
        summary_obj.emplace(std::string(to_string(inv)), json::Value{passed});
    }
    json::Array viols;
    viols.reserve(report.violations.size());
    for (const auto& v : report.violations) {
        json::Object vo;
        vo.emplace("invariant", std::string(to_string(v.invariant)));
        vo.emplace("message", v.message);
        vo.emplace("resource_id", v.resource_id);
        vo.emplace("state_id", v.state_id);
        viols.emplace_back(std::move(vo));
    }
    json::Object root;
    root.emplace("ok", report.ok());
    root.emplace("summary", json::Value{std::move(summary_obj)});
    root.emplace("violations", json::Value{std::move(viols)});
    return json::Value{std::move(root)};
}

}  // namespace rrsk

