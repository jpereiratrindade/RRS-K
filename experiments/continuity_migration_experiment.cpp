#include "rrsk/bundle.hpp"
#include "rrsk/contract.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/json.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/migration.hpp"
#include "rrsk/persistence.hpp"
#include "rrsk/sha256.hpp"

#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace rrsk;

namespace {

void require(bool cond, std::string_view msg) {
    if (!cond) {
        throw std::runtime_error(std::string(msg));
    }
}

std::string sha256_file(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    require(static_cast<bool>(in), std::format("Failed to open '{}' for hashing", p.string()));
    std::ostringstream ss;
    ss << in.rdbuf();
    return sha256_hex(ss.str());
}

}  // namespace

int main(int argc, char* argv[]) {
    std::filesystem::path source_store;
    std::filesystem::path source_ndjson;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--source-dir" && i + 1 < argc) {
            const std::filesystem::path dir{argv[++i]};
            source_store = dir / "store.json";
            source_ndjson = dir / "store.transitions.ndjson";
        } else if (arg == "--source-store" && i + 1 < argc) {
            source_store = argv[++i];
            source_ndjson = source_store;
            source_ndjson.replace_extension(".transitions.ndjson");
        }
    }
    if (source_store.empty()) {
        source_store = std::filesystem::path(RRSK_FIXTURES_DIR) / "legacy_v010_store.json";
        source_ndjson = std::filesystem::path(RRSK_FIXTURES_DIR) / "legacy_v010_store.transitions.ndjson";
    }

    const auto scratch = std::filesystem::temp_directory_path() / "rrsk_continuity_migration_exp";
    std::error_code ec;
    std::filesystem::remove_all(scratch, ec);
    std::filesystem::create_directories(scratch, ec);

    try {
        require(std::filesystem::exists(source_store),
                std::format("Source store '{}' not found", source_store.string()));

        // Criterion 10 (pre): record cryptographic hashes of original files
        const std::string pre_store_hash = sha256_file(source_store);
        const bool has_ndjson = std::filesystem::exists(source_ndjson);
        const std::string pre_ndjson_hash = has_ndjson ? sha256_file(source_ndjson) : "";

        // Criterion 1: Read and verify original v0.1.0 store without modification
        const auto orig_ks = load_store(source_store);
        require(orig_ks.has_value(),
                orig_ks ? "" : std::format("Failed to load legacy store: {}", orig_ks.error().message));
        require(orig_ks->store_format == kStoreFormatV1, "Source store must be rrsk-store/0.1");
        require(orig_ks->digest_scheme == DigestScheme::V1_SequenceBound,
                "Source store must resolve to rrsk-digest/0.1");
        require(verify_invariants(*orig_ks).ok(), "Original legacy store must pass all 9 invariants");
        require(Kernel::verify_replay_predictability(*orig_ks).value_or(false),
                "Original legacy store must pass V1 deterministic replay");

        // Ensure no silent conversion or mutation is allowed on legacy store
        const auto silent_write = contract::execute_json(
            *orig_ks,
            json::parse(R"({"contract":"rrsk/0.1","op":"create_space","params":{"space_id":"blocked","provenance":{"method":"x","elaborated_by":"a","authorized_by":"b","timestamp":"t"}}})").value());
        require(!silent_write.ok && silent_write.response.find("error")->find("code")->as_string() == "MIGRATION_REQUIRED",
                "Mutating legacy rrsk-store/0.1 without migration must return MIGRATION_REQUIRED");
        const auto silent_export = export_space_bundle(*orig_ks, orig_ks->spaces.begin()->first);
        require(!silent_export.has_value() && silent_export.error().code == KernelErrorCode::MigrationRequired,
                "Exporting SpaceBundle from legacy rrsk-store/0.1 must return MigrationRequired");

        std::cout << std::format(
            "=== Continuity & Migration Experiment ({}) ===\n"
            "  Source: {} spaces, {} states, {} transitions, scheme={}\n",
            source_store.string(), orig_ks->spaces.size(), orig_ks->states.size(),
            orig_ks->transition_log.size(), to_string(orig_ks->digest_scheme));

        // Criterion 2: Explicit migration to a new rrsk-store/0.2 store
        const auto migrated_path = scratch / "migrated_v02.json";
        Provenance mig_prov{
            {},
            "rrsk_store_migration_v1_to_v2",
            "experimento_continuidade",
            "curadoria_rrsk",
            "migracao_explicita_digest_intrinseco",
            "2026-12-01T23:45:00Z",
            {},
        };
        const auto mig_res = migrate_store_file(MigrationOptions{source_store, migrated_path, mig_prov});
        require(mig_res.has_value(),
                mig_res ? "" : std::format("Migration failed: {}", mig_res.error().message));

        const auto loaded_mig = load_store(migrated_path);
        require(loaded_mig.has_value(), "Reloading migrated store must succeed");
        require(loaded_mig->store_format == kStoreFormatV2, "Migrated store must be rrsk-store/0.2");
        require(loaded_mig->digest_scheme == DigestScheme::V2_Intrinsic,
                "Migrated store must use rrsk-digest/0.2");

        // Criteria 3 & 4: Exact preservation of transitions, states, and all resource collections
        require(loaded_mig->transition_log.size() == orig_ks->transition_log.size(),
                "Transition count must be preserved");
        require(loaded_mig->states.size() == orig_ks->states.size(),
                "State count must be preserved");
        require(loaded_mig->spaces == orig_ks->spaces, "Space records and heads must be preserved");

        for (const auto& [stid, orig_ptr] : orig_ks->states) {
            const auto& mig_ptr = loaded_mig->states.at(stid);
            require(orig_ptr->materialities == mig_ptr->materialities, "Materialities must match");
            require(orig_ptr->identities == mig_ptr->identities, "Identities must match");
            require(orig_ptr->descriptors == mig_ptr->descriptors, "Descriptors must match");
            require(orig_ptr->relations == mig_ptr->relations, "Relations must match");
            require(orig_ptr->contexts == mig_ptr->contexts, "Contexts must match");
            require(orig_ptr->correspondences == mig_ptr->correspondences, "Correspondences must match");
            require(orig_ptr->origins == mig_ptr->origins, "Origins must match");
            require(orig_ptr->metadata == mig_ptr->metadata, "Metadata must match");
        }

        // Criterion 5 & 6: Historical digest correspondences & full replay of migrated store
        require(loaded_mig->migrations.size() == 1, "Migrated store must carry 1 MigrationRecord");
        require(loaded_mig->migrations[0].state_correspondences.size() == orig_ks->states.size(),
                "MigrationRecord must cover every migrated state");
        require(loaded_mig->migrations[0].source_store_sha256 == pre_store_hash,
                "MigrationRecord source_store_sha256 must match original store file SHA-256");
        if (has_ndjson) {
            require(loaded_mig->migrations[0].source_transitions_sha256 == pre_ndjson_hash,
                    "MigrationRecord source_transitions_sha256 must match original NDJSON SHA-256");
        }
        require(verify_invariants(*loaded_mig).ok(), "Migrated store must pass all 9 invariants");
        require(Kernel::verify_replay_predictability(*loaded_mig).value_or(false),
                "Migrated store must pass full V2 deterministic replay");

        // Criteria 7 & 8: Export a migrated space and import into another store with shifted global sequence
        const SpaceId export_sp = loaded_mig->spaces.contains("espaco_ab")
                                      ? SpaceId{"espaco_ab"}
                                      : loaded_mig->spaces.rbegin()->first;
        const auto bundle = export_space_bundle(*loaded_mig, export_sp);
        require(bundle.has_value(),
                bundle ? "" : std::format("export_space_bundle failed: {}", bundle.error().message));
        require(!bundle->payload.migrations.empty(),
                "Exported SpaceBundle must carry scoped MigrationRecord proofs");

        KernelState dest_store;
        const Provenance p_dest{{}, "setup_destino", "dest_agent", "dest_auth", "", "2026-12-01T23:46:00Z", {}};
        dest_store = Kernel::apply(dest_store, CreateSpaceOp{"espaco_previo", {}, p_dest}).value().state;
        dest_store = Kernel::apply(dest_store, RegisterMaterialityOp{
            "espaco_previo", "mat_prev", "nota", "urn:prev:1", sha256_hex("prev"), {}, p_dest}).value().state;
        dest_store = Kernel::apply(dest_store, ConstituteIdentityOp{
            "espaco_previo", "id_prev", std::nullopt, {}, Provenance{{"mat_prev"}, "setup", "dest_agent", "dest_auth", "", "2026-12-01T23:46:01Z", {}}}).value().state;

        const auto imported = import_space_bundle(dest_store, *bundle);
        require(imported.has_value(),
                imported ? "" : std::format("import_space_bundle failed: {}", imported.error().message));
        require(verify_invariants(imported->state).ok(),
                "Destination store with shifted sequences must verify imported MigrationRecord proofs");
        require(!imported->state.migrations.empty(),
                "MigrationRecord must be recoverable in destination store after portability");

        // Criterion 9: Tamper rejection checks
        // 9a. Tampered from_digest in MigrationRecord
        {
            KernelState bad = imported->state;
            bad.migrations[0].state_correspondences[0].from_digest[0] =
                (bad.migrations[0].state_correspondences[0].from_digest[0] == 'a') ? 'b' : 'a';
            const auto rep = verify_invariants(bad);
            require(!rep.ok() && !rep.summary.at(InvariantId::Continuity),
                    "Tampered correspondence from_digest must be rejected");
        }
        // 9b. Tampered original_sequence in MigrationRecord
        {
            KernelState bad = imported->state;
            bad.migrations[0].state_correspondences[0].original_sequence += 99;
            const auto rep = verify_invariants(bad);
            require(!rep.ok() && !rep.summary.at(InvariantId::Continuity),
                    "Tampered original_sequence must be rejected");
        }
        // 9c. Tampered source_store_sha256 in MigrationRecord
        {
            KernelState bad = imported->state;
            bad.migrations[0].source_store_sha256[0] =
                (bad.migrations[0].source_store_sha256[0] == '0') ? '1' : '0';
            const auto rep = verify_invariants(bad);
            require(!rep.ok() && !rep.summary.at(InvariantId::Integrity),
                    "Tampered MigrationRecord header must be rejected");
        }
        // 9d. Tampered SpaceBundle rejected by verify_space_bundle
        {
            auto bad_bundle = *bundle;
            bad_bundle.payload.migrations[0].state_correspondences[0].to_digest = "tampered";
            require(!verify_space_bundle(bad_bundle).has_value(), "Tampered bundle must be rejected");
        }

        // Criterion 10 (post): Source files remained untouched bit-for-bit
        require(sha256_file(source_store) == pre_store_hash,
                "Source store.json hash changed during experiment!");
        if (has_ndjson) {
            require(sha256_file(source_ndjson) == pre_ndjson_hash,
                    "Source store.transitions.ndjson hash changed during experiment!");
        }

        std::cout << std::format(
            "  OK: Migrated {} states ({} transitions), exported '{}' ({} states in bundle) into shifted-sequence store (host seq offset +3), verified all 10 criteria.\n"
            "CONTINUITY AND MIGRATION EXPERIMENT PASSED\n",
            mig_res->states_migrated, mig_res->transitions_preserved,
            export_sp, bundle->payload.states.size());

        std::filesystem::remove_all(scratch, ec);
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "EXPERIMENT FAILED: " << ex.what() << "\n";
        std::filesystem::remove_all(scratch, ec);
        return 1;
    }
}

