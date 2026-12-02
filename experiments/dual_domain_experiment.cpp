#include "rrsk/invariants.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/persistence.hpp"
#include "rrsk/sha256.hpp"

#include <cstdlib>
#include <filesystem>
#include <format>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace rrsk;

namespace {

[[nodiscard]] Provenance make_prov(
    std::vector<ResourceId> mats,
    std::string method,
    std::string elaborated_by,
    std::string authorized_by,
    std::string ts,
    std::string rationale = "") {
    return Provenance{
        std::move(mats),
        std::move(method),
        std::move(elaborated_by),
        std::move(authorized_by),
        std::move(rationale),
        std::move(ts),
        {},
    };
}

void require(bool cond, std::string_view msg) {
    if (!cond) {
        throw std::runtime_error(std::string(msg));
    }
}

TransitionOutcome apply_checked(KernelState& ks, const Operation& op, std::string_view label) {
    const auto pre = verify_invariants(ks);
    require(pre.ok(), std::format("Pre-condition invariant failed before '{}'", label));

    auto res = Kernel::apply(ks, op);
    if (!res) {
        throw std::runtime_error(std::format(
            "Operation '{}' unexpectedly failed [{}]: {}",
            label, to_string(res.error().code), res.error().message));
    }

    const auto post = verify_invariants(res->state);
    require(post.ok(), std::format("Post-condition invariant failed after '{}'", label));
    ks = res->state;
    return *res;
}

void expect_rejected(
    const KernelState& ks, const Operation& op, KernelErrorCode expected_code, std::string_view label) {
    const auto before_digest = ks.spaces.empty()
                                   ? std::string{}
                                   : ks.states.at(ks.spaces.begin()->second.head_state_id)->state_digest;
    const auto before_log_len = ks.transition_log.size();

    auto res = Kernel::apply(ks, op);
    require(!res.has_value(), std::format("Invalid operation '{}' was unexpectedly accepted", label));
    require(
        res.error().code == expected_code,
        std::format("Invalid operation '{}' returned wrong code: expected {}, got {}",
                    label, to_string(expected_code), to_string(res.error().code)));

    const auto after_digest = ks.spaces.empty()
                                  ? std::string{}
                                  : ks.states.at(ks.spaces.begin()->second.head_state_id)->state_digest;
    require(before_digest == after_digest && before_log_len == ks.transition_log.size(),
            std::format("State mutated after rejected operation '{}'", label));
}

void run_experiment_1_dual_transcripts() {
    std::cout << "=== Experiment 1: Conhecimento A + Conhecimento B -> Composicao AB ===\n";
    KernelState ks;

    // 1. Conhecimento A (materialidade + identidades + multiplicidade + revisao + relacao + contexto + contestacao)
    apply_checked(ks, CreateSpaceOp{
        "conhecimento_a",
        {{"dominio", "concepcao_epistemologica"}},
        make_prov({}, "elaboracao_fundadora", "pesquisa_a", "curadoria_rrsk", "2026-12-01T10:00:00Z")
    }, "create conhecimento_a");

    const auto mat_a = apply_checked(ks, RegisterMaterialityOp{
        "conhecimento_a",
        "mat_transcript_a",
        "transcricao_investigacao",
        "urn:rrsk:materialidade:transcricao_A",
        sha256_hex("Transcricao A: descoberta precede caracterizacao; estado e invariantes."),
        {},
        make_prov({}, "registro_documental", "arquivo_a", "curadoria_rrsk", "2026-12-01T10:01:00Z")
    }, "register mat_transcript_a").resource_id.value();

    const auto p_a = make_prov({mat_a}, "leitura_estruturada_a", "equipe_a", "curadoria_rrsk", "2026-12-01T10:02:00Z");

    const auto id_a_estado = apply_checked(ks, ConstituteIdentityOp{
        "conhecimento_a", "id_a_estado", std::nullopt, {}, p_a
    }, "constitute id_a_estado").resource_id.value();

    const auto id_a_operacao = apply_checked(ks, ConstituteIdentityOp{
        "conhecimento_a", "id_a_operacao", std::nullopt, {}, p_a
    }, "constitute id_a_operacao").resource_id.value();

    const auto id_a_invariante = apply_checked(ks, ConstituteIdentityOp{
        "conhecimento_a", "id_a_invariante", std::nullopt, {}, p_a
    }, "constitute id_a_invariante").resource_id.value();

    const auto d_a_label_1 = apply_checked(ks, CharacterizeOp{
        "conhecimento_a", "desc_a_label_1", id_a_estado, "label", "Estado A1",
        std::nullopt, std::nullopt, {}, p_a
    }, "characterize label 1").resource_id.value();

    apply_checked(ks, CharacterizeOp{
        "conhecimento_a", "desc_a_nat", id_a_estado, "natureza", "Snapshot imutavel verificavel",
        std::nullopt, std::nullopt, {}, p_a
    }, "characterize natureza");

    const auto d_a_obs = apply_checked(ks, CharacterizeOp{
        "conhecimento_a", "desc_a_obs", id_a_estado, "observacao_aberta", "Suficiente sem completude",
        std::nullopt, std::nullopt, {}, p_a
    }, "characterize observacao_aberta").resource_id.value();

    // Supersede label without losing id_a_estado continuity
    apply_checked(ks, CharacterizeOp{
        "conhecimento_a", "desc_a_label_2", id_a_estado, "label", "Estado da Representacao",
        std::nullopt, d_a_label_1, {}, p_a
    }, "supersede label");

    const auto rel_a = apply_checked(ks, RelateOp{
        "conhecimento_a", "rel_a_transforma", "transforma", id_a_operacao, id_a_estado,
        std::nullopt, std::nullopt, {}, p_a
    }, "relate transforma").resource_id.value();

    // Higher-order characterization over a relation
    apply_checked(ks, CharacterizeOp{
        "conhecimento_a", "desc_rel_a", rel_a, "garantia_operacional", "Atomicidade sob erro",
        std::nullopt, std::nullopt, {}, p_a
    }, "characterize relation");

    apply_checked(ks, DefineContextOp{
        "conhecimento_a", "ctx_a_nucleo", "recorte_fundacional",
        {id_a_estado, id_a_operacao, id_a_invariante, rel_a}, {}, p_a
    }, "define ctx_a_nucleo");

    // Contest a descriptor explicitly
    apply_checked(ks, TransitionStatusOp{
        "conhecimento_a", d_a_obs, AssertionStatus::Contested, p_a
    }, "contest d_a_obs");

    const auto head_a = Kernel::get_head_state(ks, "conhecimento_a").value();
    require(head_a->descriptors.at(d_a_label_1).status == AssertionStatus::Superseded,
            "Prior label descriptor must be Superseded");
    require(head_a->descriptors.at(d_a_obs).status == AssertionStatus::Contested,
            "Contested descriptor must be Contested");

    // 2. Conhecimento B (independente, reutiliza rotulo humano "Estado" sem colisao de ID)
    apply_checked(ks, CreateSpaceOp{
        "conhecimento_b",
        {{"dominio", "articulacao_espacos"}},
        make_prov({}, "elaboracao_paralela", "pesquisa_b", "curadoria_rrsk", "2026-12-01T11:00:00Z")
    }, "create conhecimento_b");

    const auto mat_b = apply_checked(ks, RegisterMaterialityOp{
        "conhecimento_b",
        "mat_transcript_b",
        "transcricao_investigacao",
        "urn:rrsk:materialidade:transcricao_B",
        sha256_hex("Transcricao B: composicao inter-espacial preservando singularidade."),
        {},
        make_prov({}, "registro_documental", "arquivo_b", "curadoria_rrsk", "2026-12-01T11:01:00Z")
    }, "register mat_transcript_b").resource_id.value();

    const auto p_b = make_prov({mat_b}, "leitura_estruturada_b", "equipe_b", "curadoria_rrsk", "2026-12-01T11:02:00Z");

    const auto id_b_estado = apply_checked(ks, ConstituteIdentityOp{
        "conhecimento_b", "id_b_estado", std::nullopt, {}, p_b
    }, "constitute id_b_estado").resource_id.value();

    const auto id_b_comp = apply_checked(ks, ConstituteIdentityOp{
        "conhecimento_b", "id_b_composicao", std::nullopt, {}, p_b
    }, "constitute id_b_composicao").resource_id.value();

    apply_checked(ks, CharacterizeOp{
        "conhecimento_b", "desc_b_label", id_b_estado, "label", "Estado",
        std::nullopt, std::nullopt, {}, p_b
    }, "characterize b label");

    apply_checked(ks, CharacterizeOp{
        "conhecimento_b", "desc_b_foco", id_b_comp, "foco", "Preservacao de singularidade e origens",
        std::nullopt, std::nullopt, {}, p_b
    }, "characterize b foco");

    apply_checked(ks, RelateOp{
        "conhecimento_b", "rel_b_articula", "articula", id_b_comp, id_b_estado,
        std::nullopt, std::nullopt, {}, p_b
    }, "relate b articula");

    apply_checked(ks, DefineContextOp{
        "conhecimento_b", "ctx_b_articulacao", "recorte_composicional",
        {id_b_estado, id_b_comp}, {}, p_b
    }, "define ctx_b_articulacao");

    const auto head_b = Kernel::get_head_state(ks, "conhecimento_b").value();

    // 3. Composicao AB + Correspondencias explicitas
    apply_checked(ks, ComposeSpacesOp{
        "composicao_ab",
        {head_a->state_id, head_b->state_id},
        {{"proposito", "articulacao_experimental_ab"}},
        make_prov({}, "composicao_controlada", "sintese_ab", "curadoria_rrsk", "2026-12-01T12:00:00Z")
    }, "compose composicao_ab");

    const auto p_ab = make_prov(
        {mat_a, mat_b}, "analise_comparativa", "sintese_ab", "curadoria_rrsk", "2026-12-01T12:05:00Z");

    const auto corr_estado = apply_checked(ks, CorrespondOp{
        "composicao_ab", "corr_ab_estado", "analogous_to",
        head_a->state_id, id_a_estado,
        head_b->state_id, id_b_estado,
        {}, p_ab
    }, "correspond corr_ab_estado").resource_id.value();

    apply_checked(ks, CharacterizeOp{
        "composicao_ab", "desc_corr_criterio", corr_estado, "criterio",
        "Convergencia estrutural entre concepcoes A e B", std::nullopt, std::nullopt, {}, p_ab
    }, "characterize correspondence");

    const auto head_ab = Kernel::get_head_state(ks, "composicao_ab").value();
    const auto proj_a = Kernel::project_constituent(ks, head_ab->state_id, "conhecimento_a").value();
    const auto proj_b = Kernel::project_constituent(ks, head_ab->state_id, "conhecimento_b").value();
    require(proj_a.size() == head_a->all_resource_ids().size(),
            "Projection of conhecimento_a must recover all resources from A");
    require(proj_b.size() == head_b->all_resource_ids().size(),
            "Projection of conhecimento_b must recover all resources from B");

    const auto trace = Kernel::trace_provenance(ks, head_ab->state_id, id_a_estado).value();
    require(trace.resolved_materialities.size() == 1 && trace.resolved_materialities[0].id == mat_a,
            "Provenance trace in composed space must resolve back to mat_transcript_a");

    // 4. Negative controls (invalid ops must fail atomically)
    expect_rejected(ks, ConstituteIdentityOp{
        "conhecimento_a", "id_sem_prov", std::nullopt, {}, Provenance{}
    }, KernelErrorCode::MissingProvenance, "missing provenance");

    expect_rejected(ks, CharacterizeOp{
        "conhecimento_a", "desc_dangling", "id_inexistente", "dim", "val",
        std::nullopt, std::nullopt, {}, p_a
    }, KernelErrorCode::ResourceNotFound, "dangling target");

    expect_rejected(ks, TransitionStatusOp{
        "conhecimento_a", mat_a, AssertionStatus::Retracted, p_a
    }, KernelErrorCode::ImmutableResource, "immutable materiality status transition");

    expect_rejected(ks, CorrespondOp{
        "composicao_ab", "corr_same_state", "same",
        head_a->state_id, id_a_estado, head_a->state_id, id_a_operacao, {}, p_ab
    }, KernelErrorCode::InvalidParameter, "same-state correspondence");

    expect_rejected(ks, CreateSpaceOp{
        "conhecimento_a", {}, p_a
    }, KernelErrorCode::SpaceAlreadyExists, "duplicate space");

    // 5. Persistence round-trip + deterministic replay
    const auto tmp_store = std::filesystem::temp_directory_path() / "rrsk_exp1_store.json";
    auto save_res = save_store(ks, tmp_store);
    require(save_res.has_value(), "save_store failed in Experiment 1");
    auto loaded = load_store(tmp_store);
    require(loaded.has_value(), "load_store failed in Experiment 1");
    require(Kernel::verify_replay_predictability(*loaded).value_or(false),
            "Deterministic replay failed in Experiment 1");

    std::error_code ec;
    std::filesystem::remove(tmp_store, ec);
    auto ndjson = tmp_store;
    ndjson.replace_extension(".transitions.ndjson");
    std::filesystem::remove(ndjson, ec);

    std::cout << std::format(
        "  OK: A={} ({} resources), B={} ({} resources), AB={} ({} resources), transitions={}\n",
        head_a->state_id, head_a->all_resource_ids().size(),
        head_b->state_id, head_b->all_resource_ids().size(),
        head_ab->state_id, head_ab->all_resource_ids().size(),
        ks.transition_log.size());
}

void run_experiment_2_domain_swap() {
    std::cout << "=== Experiment 2: Complete Domain Swap (Hidrologia + Ictiofauna) ===\n";
    KernelState ks;

    // Space 1: Bacia hidrografica
    apply_checked(ks, CreateSpaceOp{
        "bacia_hidrografica_norte",
        {{"dominio", "hidrologia"}},
        make_prov({}, "levantamento_hidrologico", "hidro_lab", "coord_bacia", "2026-12-01T14:00:00Z")
    }, "create bacia_hidrografica_norte");

    const auto mat_hidro = apply_checked(ks, RegisterMaterialityOp{
        "bacia_hidrografica_norte", "mat_hidro_01", "boletim_fluviometrico",
        "file:///campanhas/norte_2026.csv", sha256_hex("ponto,ph,vazao\nP1,6.8,14.2\n"), {},
        make_prov({}, "registro_campo", "hidro_lab", "coord_bacia", "2026-12-01T14:01:00Z")
    }, "register mat_hidro_01").resource_id.value();

    const auto ph = make_prov({mat_hidro}, "medicao_in_situ", "hidro_lab", "coord_bacia", "2026-12-01T14:02:00Z");
    const auto id_rio = apply_checked(ks, ConstituteIdentityOp{
        "bacia_hidrografica_norte", "id_rio_alpha", std::nullopt, {}, ph
    }, "constitute id_rio_alpha").resource_id.value();
    const auto id_ponto = apply_checked(ks, ConstituteIdentityOp{
        "bacia_hidrografica_norte", "id_ponto_1", std::nullopt, {}, ph
    }, "constitute id_ponto_1").resource_id.value();
    apply_checked(ks, CharacterizeOp{
        "bacia_hidrografica_norte", std::nullopt, id_ponto, "ph", "6.8", std::nullopt, std::nullopt, {}, ph
    }, "char ph");
    apply_checked(ks, CharacterizeOp{
        "bacia_hidrografica_norte", std::nullopt, id_ponto, "vazao_m3s", "14.2", std::nullopt, std::nullopt, {}, ph
    }, "char vazao");
    apply_checked(ks, RelateOp{
        "bacia_hidrografica_norte", std::nullopt, "drena_para", id_ponto, id_rio, std::nullopt, std::nullopt, {}, ph
    }, "rel drena_para");
    apply_checked(ks, DefineContextOp{
        "bacia_hidrografica_norte", "ctx_cheia", "periodo_hidrologico", {id_rio, id_ponto}, {}, ph
    }, "ctx cheia");

    // Space 2: Ictiofauna
    apply_checked(ks, CreateSpaceOp{
        "levantamento_ictiofauna_sul",
        {{"dominio", "ecologia_aquatica"}},
        make_prov({}, "coleta_biologica", "eco_equipe", "coord_bio", "2026-12-01T15:00:00Z")
    }, "create levantamento_ictiofauna_sul");

    const auto mat_bio = apply_checked(ks, RegisterMaterialityOp{
        "levantamento_ictiofauna_sul", "mat_bio_01", "caderno_campo",
        "file:///bio/ictio_sul.json", sha256_hex("Characidae sp.1 depth=1.4m"), {},
        make_prov({}, "registro_campo", "eco_equipe", "coord_bio", "2026-12-01T15:01:00Z")
    }, "register mat_bio_01").resource_id.value();

    const auto pb = make_prov({mat_bio}, "triagem_taxonomica", "eco_equipe", "coord_bio", "2026-12-01T15:02:00Z");
    const auto id_sp = apply_checked(ks, ConstituteIdentityOp{
        "levantamento_ictiofauna_sul", "id_especie_x", std::nullopt, {}, pb
    }, "constitute id_especie_x").resource_id.value();
    const auto id_bioto = apply_checked(ks, ConstituteIdentityOp{
        "levantamento_ictiofauna_sul", "id_biotopo_raso", std::nullopt, {}, pb
    }, "constitute id_biotopo_raso").resource_id.value();
    apply_checked(ks, CharacterizeOp{
        "levantamento_ictiofauna_sul", std::nullopt, id_sp, "taxon_provisorio", "Characidae sp.1",
        std::nullopt, std::nullopt, {}, pb
    }, "char taxon");
    apply_checked(ks, CharacterizeOp{
        "levantamento_ictiofauna_sul", std::nullopt, id_bioto, "profundidade_m", "1.4",
        std::nullopt, std::nullopt, {}, pb
    }, "char profundidade");
    apply_checked(ks, RelateOp{
        "levantamento_ictiofauna_sul", std::nullopt, "habita", id_sp, id_bioto,
        std::nullopt, std::nullopt, {}, pb
    }, "rel habita");

    const auto head_h = Kernel::get_head_state(ks, "bacia_hidrografica_norte").value();
    const auto head_b = Kernel::get_head_state(ks, "levantamento_ictiofauna_sul").value();

    apply_checked(ks, ComposeSpacesOp{
        "diagnostico_bacia_ab",
        {head_h->state_id, head_b->state_id},
        {{"dominio", "diagnostico_integrado"}},
        make_prov({}, "articulacao_interdisciplinar", "painel_bacia", "coord_geral", "2026-12-01T16:00:00Z")
    }, "compose diagnostico_bacia_ab");

    const auto pd = make_prov({mat_hidro, mat_bio}, "integracao_ecohidrologica", "painel_bacia", "coord_geral", "2026-12-01T16:05:00Z");
    apply_checked(ks, CorrespondOp{
        "diagnostico_bacia_ab", "corr_bioindicador", "bioindicador_em",
        head_b->state_id, id_sp, head_h->state_id, id_ponto, {}, pd
    }, "correspond bioindicador_em");

    const auto head_diag = Kernel::get_head_state(ks, "diagnostico_bacia_ab").value();
    require(Kernel::project_constituent(ks, head_diag->state_id, "bacia_hidrografica_norte").value().size() ==
                head_h->all_resource_ids().size(),
            "Domain swap hidro projection mismatch");
    require(Kernel::project_constituent(ks, head_diag->state_id, "levantamento_ictiofauna_sul").value().size() ==
                head_b->all_resource_ids().size(),
            "Domain swap bio projection mismatch");
    require(Kernel::verify_replay_predictability(ks).value_or(false),
            "Deterministic replay failed in Experiment 2");

    std::cout << std::format(
        "  OK: Hidro={}, Bio={}, Diagnostico={} ({} resources), replay=PASS\n",
        head_h->state_id, head_b->state_id, head_diag->state_id,
        head_diag->all_resource_ids().size());
}

}  // namespace

int main() {
    try {
        run_experiment_1_dual_transcripts();
        run_experiment_2_domain_swap();
        std::cout << "ALL EXPERIMENTS PASSED\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "EXPERIMENT FAILED: " << ex.what() << "\n";
        return 1;
    }
}

