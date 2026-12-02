#include "rrsk/contract.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/json.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/persistence.hpp"
#include "rrsk/sha256.hpp"

#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace rrsk;

namespace {

void check(bool cond, std::string_view msg) {
    if (!cond) {
        throw std::runtime_error(std::string(msg));
    }
}

Provenance prov(
    std::vector<ResourceId> mats, std::string ts = "2026-12-01T00:00:00Z") {
    return Provenance{std::move(mats), "test_method", "tester", "authorizer", "ref", std::move(ts), {}};
}

KernelState must_apply(const KernelState& ks, const Operation& op) {
    auto res = Kernel::apply(ks, op);
    if (!res) {
        throw std::runtime_error(std::format(
            "must_apply failed [{}]: {}", to_string(res.error().code), res.error().message));
    }
    return res->state;
}

void test_sha256_vectors() {
    check(sha256_hex("") ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "SHA-256 empty string mismatch");
    check(sha256_hex("abc") ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "SHA-256 'abc' mismatch");
    check(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "SHA-256 448-bit vector mismatch");
}

void test_json_codec() {
    const std::string raw = R"({"z": [1, true, null, "hi\n\"u\u0041\uD83D\uDE00"], "a": -42})";
    auto parsed = json::parse(raw);
    check(parsed.has_value(), "JSON parse failed on valid input");
    const auto dumped = json::dump(*parsed, false);
    check(dumped.find("\"a\":-42") < dumped.find("\"z\":"), "JSON object keys must serialize sorted");
    auto reparsed = json::parse(dumped);
    check(reparsed.has_value() && *reparsed == *parsed, "JSON round-trip mismatch");

    check(!json::parse("{\"a\": 1} trailing").has_value(), "Trailing characters must fail");
    check(!json::parse("{\"a\": 01}").has_value(), "Leading zero must fail");
    check(!json::parse("{\"a\": 1.5}").has_value(), "Float must fail");
    check(!json::parse("{\"a\": \"\\uD800\"}").has_value(), "Lone high surrogate must fail");
}

void test_primitives_happy_path() {
    KernelState ks;
    ks = must_apply(ks, CreateSpaceOp{"sp1", {{"env", "test"}}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{
        "sp1", "m1", "doc", "urn:doc:1", sha256_hex("doc1"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"sp1", "id1", std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, ConstituteIdentityOp{"sp1", "id2", std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp1", "d1", "id1", "role", "subject", std::nullopt, std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, RelateOp{
        "sp1", "r1", "links_to", "id1", "id2", std::nullopt, std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp1", "d_rel", "r1", "strength", "high", std::nullopt, std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, DefineContextOp{
        "sp1", "c1", "scope", {"id1", "id2", "r1"}, {}, prov({"m1"})});
    ks = must_apply(ks, TransitionStatusOp{"sp1", "d1", AssertionStatus::Contested, prov({})});

    ks = must_apply(ks, CreateSpaceOp{"sp2", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{
        "sp2", "m2", "doc", "urn:doc:2", sha256_hex("doc2"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"sp2", "id3", std::nullopt, {}, prov({"m2"})});

    const auto s1 = Kernel::get_head_state(ks, "sp1").value();
    const auto s2 = Kernel::get_head_state(ks, "sp2").value();

    ks = must_apply(ks, CorrespondOp{
        "sp2", "corr1", "maps_to", s1->state_id, "r1", s2->state_id, "id3", {}, prov({"m2"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp2", "d_corr", "corr1", "confidence", "provisional", std::nullopt, std::nullopt, {}, prov({"m2"})});

    check(verify_invariants(ks).ok(), "All invariants must hold after happy path");
}

void test_identity_continuity_under_rename() {
    KernelState ks;
    ks = must_apply(ks, CreateSpaceOp{"sp", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{
        "sp", "m1", "note", "urn:1", sha256_hex("1"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"sp", "ent_1", std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp", "lbl_1", "ent_1", "label", "Original", std::nullopt, std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp", "lbl_2", "ent_1", "label", "Renamed", std::nullopt, "lbl_1", {}, prov({"m1"})});

    const auto head = Kernel::get_head_state(ks, "sp").value();
    check(head->identities.contains("ent_1"), "Identity ID must remain unchanged after rename");
    check(head->descriptors.at("lbl_1").status == AssertionStatus::Superseded,
          "Old label must be Superseded");
    check(head->descriptors.at("lbl_2").status == AssertionStatus::Active,
          "New label must be Active");
    check(Kernel::get_trajectory(ks, "sp").value().size() == 5, "Trajectory must preserve all revisions");
}

void test_multiplicity_and_extensibility() {
    KernelState ks;
    ks = must_apply(ks, CreateSpaceOp{"sp", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{
        "sp", "m1", "sensor", "urn:s", sha256_hex("s"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"sp", "e1", std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp", "d1", "e1", "arbitrary_dim", "val_one", std::nullopt, std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp", "d2", "e1", "arbitrary_dim", "val_two", std::nullopt, std::nullopt, {}, prov({"m1"})});
    ks = must_apply(ks, CharacterizeOp{
        "sp", "d3", "e1", "another_open_dim", "val_three", std::nullopt, std::nullopt, {}, prov({"m1"})});

    const auto head = Kernel::get_head_state(ks, "sp").value();
    check(head->descriptors.size() == 3, "Multiple descriptors on same dimension must coexist");
    check(verify_invariants(ks).ok(), "Multiplicity and extensibility invariants must pass");
}

void test_invalid_operations_atomic() {
    KernelState ks;
    ks = must_apply(ks, CreateSpaceOp{"sp", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{
        "sp", "m1", "doc", "urn:1", sha256_hex("1"), {}, prov({})});
    const auto head_before = Kernel::get_head_state(ks, "sp").value();

    auto assert_fail = [&](const Operation& op, KernelErrorCode code, std::string_view label) {
        auto r = Kernel::apply(ks, op);
        check(!r.has_value(), std::format("Expected failure for {}", label));
        check(r.error().code == code, std::format("Wrong error code for {}", label));
        check(Kernel::get_head_state(ks, "sp").value()->state_digest == head_before->state_digest,
              "State digest must remain untouched on error");
    };

    assert_fail(CreateSpaceOp{"bad space", {}, prov({})}, KernelErrorCode::InvalidIdentifier, "bad space id");
    assert_fail(CreateSpaceOp{"sp", {}, prov({})}, KernelErrorCode::SpaceAlreadyExists, "dup space");
    assert_fail(RegisterMaterialityOp{"missing", "m2", "doc", "u", "d", {}, prov({})}, KernelErrorCode::SpaceNotFound, "missing space");
    assert_fail(ConstituteIdentityOp{"sp", "id1", std::nullopt, {}, prov({})}, KernelErrorCode::MissingProvenance, "no materiality");
    assert_fail(ConstituteIdentityOp{"sp", "id1", std::nullopt, {}, prov({"no_mat"})}, KernelErrorCode::ResourceNotFound, "missing materiality");
    assert_fail(CharacterizeOp{"sp", "d1", "no_target", "k", "v", std::nullopt, std::nullopt, {}, prov({"m1"})}, KernelErrorCode::ResourceNotFound, "missing target");
    assert_fail(RelateOp{"sp", "r1", "k", "m1", "no_target", std::nullopt, std::nullopt, {}, prov({"m1"})}, KernelErrorCode::ResourceNotFound, "missing rel target");
    assert_fail(DefineContextOp{"sp", "c1", "k", {"m1", "m1"}, {}, prov({"m1"})}, KernelErrorCode::InvalidParameter, "dup context member");
    assert_fail(TransitionStatusOp{"sp", "m1", AssertionStatus::Retracted, prov({})}, KernelErrorCode::ImmutableResource, "immutable materiality");
    assert_fail(ComposeSpacesOp{"comp", {"sp@r1"}, {}, prov({})}, KernelErrorCode::InvalidParameter, "single constituent");
    assert_fail(CorrespondOp{"sp", "corr", "eq", "sp@r1", "m1", "sp@r1", "m1", {}, prov({"m1"})}, KernelErrorCode::InvalidParameter, "same state corr");
}

void test_invariant_checker_catches_corruption() {
    KernelState base;
    base = must_apply(base, CreateSpaceOp{"sp", {}, prov({})});
    base = must_apply(base, RegisterMaterialityOp{
        "sp", "m1", "doc", "urn:1", sha256_hex("1"), {}, prov({})});
    base = must_apply(base, ConstituteIdentityOp{"sp", "id1", std::nullopt, {}, prov({"m1"})});
    base = must_apply(base, CharacterizeOp{
        "sp", "d1", "id1", "dim", "v1", std::nullopt, std::nullopt, {}, prov({"m1"})});

    // 1. Tamper digest (Integrity)
    {
        KernelState bad = base;
        auto cloned = *bad.states.at("sp@r3");
        cloned.state_digest = "0000";
        bad.states.insert_or_assign("sp@r3", std::make_shared<const RepresentationState>(cloned));
        const auto rep = verify_invariants(bad);
        check(!rep.ok() && !rep.summary.at(InvariantId::Integrity), "Must catch tampered digest");
    }

    // 2. Erase identity in child state (Identity + Continuity)
    {
        KernelState bad = base;
        auto cloned = *bad.states.at("sp@r3");
        cloned.identities.erase("id1");
        cloned.descriptors.erase("d1");
        cloned.state_digest = compute_state_digest(cloned);
        bad.states.insert_or_assign("sp@r3", std::make_shared<const RepresentationState>(cloned));
        const auto rep = verify_invariants(bad);
        check(!rep.ok() && !rep.summary.at(InvariantId::Identity) && !rep.summary.at(InvariantId::Continuity),
              "Must catch erased identity/continuity");
    }

    // 3. Supersede cycle (Integrity)
    {
        KernelState bad = base;
        auto cloned = *bad.states.at("sp@r3");
        cloned.descriptors.at("d1").supersedes = "d1";
        cloned.state_digest = compute_state_digest(cloned);
        bad.states.insert_or_assign("sp@r3", std::make_shared<const RepresentationState>(cloned));
        const auto rep = verify_invariants(bad);
        check(!rep.ok() && !rep.summary.at(InvariantId::Integrity), "Must catch self-supersedes");
    }

    // 4. Missing materiality in provenance (Provenance)
    {
        KernelState bad = base;
        auto cloned = *bad.states.at("sp@r3");
        cloned.descriptors.at("d1").provenance.materiality_ids.clear();
        cloned.state_digest = compute_state_digest(cloned);
        bad.states.insert_or_assign("sp@r3", std::make_shared<const RepresentationState>(cloned));
        const auto rep = verify_invariants(bad);
        check(!rep.ok() && !rep.summary.at(InvariantId::Provenance), "Must catch empty materiality_ids");
    }

    // 5. Missing origin contribution (Recoverability)
    {
        KernelState bad = base;
        auto cloned = *bad.states.at("sp@r3");
        cloned.origins.erase("d1");
        cloned.state_digest = compute_state_digest(cloned);
        bad.states.insert_or_assign("sp@r3", std::make_shared<const RepresentationState>(cloned));
        const auto rep = verify_invariants(bad);
        check(!rep.ok() && !rep.summary.at(InvariantId::Recoverability), "Must catch missing origin");
    }

    // 6. Missing state in store (Recoverability)
    {
        KernelState bad = base;
        bad.states.erase("sp@r1");
        const auto rep = verify_invariants(bad);
        check(!rep.ok() && !rep.summary.at(InvariantId::Recoverability), "Must catch missing state snapshot");
    }
}

void test_recursive_composition_and_conflict() {
    KernelState ks;
    ks = must_apply(ks, CreateSpaceOp{"a", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{"a", "ma", "doc", "urn:a", sha256_hex("a"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"a", "ida", std::nullopt, {}, prov({"ma"})});

    ks = must_apply(ks, CreateSpaceOp{"b", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{"b", "mb", "doc", "urn:b", sha256_hex("b"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"b", "idb", std::nullopt, {}, prov({"mb"})});

    ks = must_apply(ks, CreateSpaceOp{"c", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{"c", "mc", "doc", "urn:c", sha256_hex("c"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"c", "idc", std::nullopt, {}, prov({"mc"})});

    ks = must_apply(ks, ComposeSpacesOp{"ab", {"a@r2", "b@r2"}, {}, prov({})});
    ks = must_apply(ks, CharacterizeOp{
        "ab", "dab", "ida", "merged_note", "from_ab", std::nullopt, std::nullopt, {}, prov({"ma"})});
    ks = must_apply(ks, ComposeSpacesOp{"abc", {"ab@r1", "c@r2"}, {}, prov({})});

    check(verify_invariants(ks).ok(), "Recursive composition ABC must preserve all invariants");
    const auto proj_a = Kernel::project_constituent(ks, "abc@r0", "a").value();
    check(proj_a.size() == 2 && proj_a[0] == "ida" && proj_a[1] == "ma",
          "Transitive origin projection of 'a' inside 'abc@r0' must recover ida and ma");

    // Conflict test: two spaces with same ResourceId 'shared_id' but differing provenance
    KernelState conflict_ks;
    conflict_ks = must_apply(conflict_ks, CreateSpaceOp{"x", {}, prov({})});
    conflict_ks = must_apply(conflict_ks, RegisterMaterialityOp{"x", "shared", "doc", "urn:x", sha256_hex("x"), {}, prov({})});
    conflict_ks = must_apply(conflict_ks, CreateSpaceOp{"y", {}, prov({})});
    conflict_ks = must_apply(conflict_ks, RegisterMaterialityOp{"y", "shared", "doc", "urn:y", sha256_hex("y"), {}, prov({})});

    auto res = Kernel::apply(conflict_ks, ComposeSpacesOp{"xy", {"x@r1", "y@r1"}, {}, prov({})});
    check(!res.has_value() && res.error().code == KernelErrorCode::CompositionConflict,
          "Conflicting resource definitions across spaces must return CompositionConflict");
}

void test_persistence_and_tamper_detection() {
    KernelState ks;
    ks = must_apply(ks, CreateSpaceOp{"sp", {}, prov({})});
    ks = must_apply(ks, RegisterMaterialityOp{"sp", "m1", "doc", "urn:1", sha256_hex("1"), {}, prov({})});
    ks = must_apply(ks, ConstituteIdentityOp{"sp", "id1", std::nullopt, {}, prov({"m1"})});

    const auto path = std::filesystem::temp_directory_path() / "rrsk_test_store.json";
    auto ndjson = path;
    ndjson.replace_extension(".transitions.ndjson");

    check(save_store(ks, path).has_value(), "save_store must succeed");
    auto loaded = load_store(path);
    check(loaded.has_value(), "load_store must succeed");
    check(loaded->states.at("sp@r2")->state_digest == ks.states.at("sp@r2")->state_digest,
          "Reloaded state digest must match");

    // Tamper with saved file
    {
        std::ifstream in(path);
        std::ostringstream ss;
        ss << in.rdbuf();
        auto content = ss.str();
        const auto pos = content.find("urn:1");
        check(pos != std::string::npos, "Expected locator in saved JSON");
        content.replace(pos, 5, "urn:9");
        std::ofstream out(path, std::ios::trunc);
        out << content;
    }

    auto tampered = load_store(path);
    check(!tampered.has_value() && tampered.error().code == KernelErrorCode::InvariantViolation,
          "Tampered store must fail load_store with InvariantViolation");

    std::error_code ec;
    std::filesystem::remove(path, ec);
    std::filesystem::remove(ndjson, ec);
}

void test_deterministic_replay() {
    auto build = []() {
        KernelState ks;
        ks = must_apply(ks, CreateSpaceOp{"sp", {}, prov({})});
        ks = must_apply(ks, RegisterMaterialityOp{"sp", "m1", "doc", "urn:1", sha256_hex("1"), {}, prov({})});
        ks = must_apply(ks, ConstituteIdentityOp{"sp", std::nullopt, std::nullopt, {}, prov({"m1"})});
        ks = must_apply(ks, CharacterizeOp{
            "sp", std::nullopt, "sp:id_1", "dim", "val", std::nullopt, std::nullopt, {}, prov({"m1"})});
        return ks;
    };

    const auto ks1 = build();
    const auto ks2 = build();
    check(ks1.states.at("sp@r3")->state_digest == ks2.states.at("sp@r3")->state_digest,
          "Independent executions with identical inputs must yield identical digests");
    check(Kernel::verify_replay_predictability(ks1).value_or(false),
          "verify_replay_predictability must return true");
}

void test_contract_v01() {
    KernelState ks;
    const auto req1 = json::parse(R"({
        "contract": "rrsk/0.1",
        "op": "create_space",
        "params": {
            "space_id": "cspace",
            "provenance": {
                "method": "api",
                "elaborated_by": "client",
                "authorized_by": "auth",
                "timestamp": "2026-12-01T00:00:00Z"
            }
        }
    })").value();

    auto r1 = contract::execute_json(ks, req1);
    check(r1.ok && r1.updated_state.has_value(), "Contract create_space must succeed");
    ks = *r1.updated_state;

    const auto req_read = json::parse(R"({"contract": "rrsk/0.1", "op": "list_spaces"})").value();
    auto r_list = contract::execute_json(ks, req_read);
    check(r_list.ok && !r_list.updated_state.has_value(), "Contract list_spaces must succeed");

    const auto bad_ver = json::parse(R"({"contract": "rrsk/9.9", "op": "list_spaces"})").value();
    auto r_bad = contract::execute_json(ks, bad_ver);
    check(!r_bad.ok, "Unsupported contract version must fail");

    const auto unknown_op = json::parse(R"({"contract": "rrsk/0.1", "op": "does_not_exist", "params": {"provenance": {"method":"a","elaborated_by":"b","authorized_by":"c","timestamp":"t"}}})").value();
    auto r_unk = contract::execute_json(ks, unknown_op);
    check(!r_unk.ok, "Unknown op must fail");
}

}  // namespace

int main() {
    struct TestCase {
        std::string_view name;
        void (*fn)();
    };

    const TestCase cases[] = {
        {"sha256_vectors", test_sha256_vectors},
        {"json_codec", test_json_codec},
        {"primitives_happy_path", test_primitives_happy_path},
        {"identity_continuity_under_rename", test_identity_continuity_under_rename},
        {"multiplicity_and_extensibility", test_multiplicity_and_extensibility},
        {"invalid_operations_atomic", test_invalid_operations_atomic},
        {"invariant_checker_catches_corruption", test_invariant_checker_catches_corruption},
        {"recursive_composition_and_conflict", test_recursive_composition_and_conflict},
        {"persistence_and_tamper_detection", test_persistence_and_tamper_detection},
        {"deterministic_replay", test_deterministic_replay},
        {"contract_v01", test_contract_v01},
    };

    int failures = 0;
    for (const auto& tc : cases) {
        try {
            tc.fn();
            std::cout << std::format("[PASS] {}\n", tc.name);
        } catch (const std::exception& ex) {
            ++failures;
            std::cerr << std::format("[FAIL] {}: {}\n", tc.name, ex.what());
        }
    }

    std::cout << std::format("Summary: {}/{} passed\n",
                             std::size(cases) - static_cast<std::size_t>(failures),
                             std::size(cases));
    return failures == 0 ? 0 : 1;
}

