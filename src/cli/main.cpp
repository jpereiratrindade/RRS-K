#include "rrsk/bundle.hpp"
#include "rrsk/contract.hpp"
#include "rrsk/invariants.hpp"
#include "rrsk/json.hpp"
#include "rrsk/kernel.hpp"
#include "rrsk/mcp.hpp"
#include "rrsk/migration.hpp"
#include "rrsk/persistence.hpp"
#include "rrsk/rest.hpp"

#include <charconv>
#include <csignal>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace rrsk;

struct ParsedArgs {
    std::string command;
    std::map<std::string, std::vector<std::string>> flags;

    [[nodiscard]] std::optional<std::string> get_one(std::string_view key) const {
        const auto it = flags.find(std::string(key));
        if (it == flags.end() || it->second.empty()) {
            return std::nullopt;
        }
        return it->second.back();
    }

    [[nodiscard]] std::vector<std::string> get_csv_list(std::string_view key) const {
        std::vector<std::string> out;
        const auto it = flags.find(std::string(key));
        if (it == flags.end()) {
            return out;
        }
        for (const auto& entry : it->second) {
            std::size_t start = 0;
            while (start <= entry.size()) {
                const auto comma = entry.find(',', start);
                const auto token =
                    (comma == std::string::npos) ? entry.substr(start) : entry.substr(start, comma - start);
                if (!token.empty()) {
                    out.push_back(token);
                }
                if (comma == std::string::npos) {
                    break;
                }
                start = comma + 1;
            }
        }
        return out;
    }

    [[nodiscard]] json::Value get_metadata() const {
        json::Object meta;
        const auto it = flags.find("meta");
        if (it != flags.end()) {
            for (const auto& kv : it->second) {
                const auto eq = kv.find('=');
                if (eq != std::string::npos) {
                    meta.insert_or_assign(kv.substr(0, eq), json::Value{kv.substr(eq + 1)});
                }
            }
        }
        return json::Value{std::move(meta)};
    }
};

[[nodiscard]] std::expected<ParsedArgs, std::string> parse_cli(int argc, char* argv[]) {
    if (argc < 2) {
        return ParsedArgs{"help", {}};
    }
    ParsedArgs args;
    args.command = argv[1];
    if (args.command == "--version" || args.command == "-v") {
        args.command = "version";
        return args;
    }
    if (args.command == "--help" || args.command == "-h") {
        args.command = "help";
        return args;
    }

    for (int i = 2; i < argc; ++i) {
        const std::string_view tok = argv[i];
        if (!tok.starts_with("--")) {
            return std::unexpected(std::format("Unexpected positional argument '{}'", tok));
        }
        std::string key{tok.substr(2)};
        std::string val;
        if (const auto eq = key.find('='); eq != std::string::npos) {
            val = key.substr(eq + 1);
            key = key.substr(0, eq);
        } else {
            if (i + 1 >= argc) {
                return std::unexpected(std::format("Flag '--{}' requires a value", key));
            }
            val = argv[++i];
        }
        args.flags[key].push_back(std::move(val));
    }
    return args;
}

void print_help() {
    std::cout <<
R"(rrsk 0.2.1 — RRS-K Representation Kernel CLI (contract rrsk/0.1)

Usage:
  rrsk version | help
  rrsk init --store <path>
  rrsk exec --store <path> [--input <file.json | ->]
  rrsk list-spaces --store <path>
  rrsk inspect --store <path> (--state <state_id> | --space <space_id>)
  rrsk trajectory --store <path> --space <space_id>
  rrsk trace-provenance --store <path> --state <state_id> --resource <resource_id>
  rrsk project-constituent --store <path> --composed-state <state_id> --origin-space <space_id>
  rrsk verify --store <path>
  rrsk migrations --store <path>
  rrsk migrate-store --input <old_store.json> --output <new_store.json>
                     --elaborated-by <str> --authorized-by <str> --timestamp <str>
                     [--method <str>] [--rationale <str>]
  rrsk export-bundle --store <path> --space <space_id> --output <bundle.json>
  rrsk import-bundle --store <path> --input <bundle.json>
  rrsk mcp --store <path>
  rrsk serve --store <path> [--host 127.0.0.1] [--port 8080]

Write primitives (all share --store <path> and provenance flags):
  --method <str> --elaborated-by <str> --authorized-by <str> --timestamp <str>
  [--materialities m1,m2] [--rationale <str>] [--meta key=val]

  rrsk create-space --space <id> ...
  rrsk register-materiality --space <id> [--id <id>] --kind <k> --locator <loc> --digest <sha> ...
  rrsk constitute-identity --space <id> [--id <id>] [--context <ctx_id>] ...
  rrsk characterize --space <id> [--id <id>] --target <res_id> --dimension <dim> --value <val>
                    [--context <ctx_id>] [--supersedes <desc_id>] ...
  rrsk relate --space <id> [--id <id>] --kind <k> --source <res_id> --target <res_id>
              [--context <ctx_id>] [--supersedes <rel_id>] ...
  rrsk define-context --space <id> [--id <id>] --kind <k> --members r1,r2 ...
  rrsk transition-status --space <id> --target <res_id> --status <active|superseded|contested|retracted> ...
  rrsk compose --space <new_space_id> --constituents s1@rN,s2@rM ...
  rrsk correspond --space <id> [--id <id>] --kind <k> --left-state <s1> --left-resource <r1>
                  --right-state <s2> --right-resource <r2> ...
)";
}

[[nodiscard]] json::Value build_provenance_json(const ParsedArgs& args) {
    json::Array mats;
    for (const auto& m : args.get_csv_list("materialities")) {
        mats.emplace_back(m);
    }
    json::Object prov;
    prov.emplace("authorized_by", args.get_one("authorized-by").value_or(""));
    prov.emplace("elaborated_by", args.get_one("elaborated-by").value_or(""));
    prov.emplace("materiality_ids", json::Value{std::move(mats)});
    prov.emplace("metadata", json::Object{});
    prov.emplace("method", args.get_one("method").value_or(""));
    prov.emplace("rationale_ref", args.get_one("rationale").value_or(""));
    prov.emplace("timestamp", args.get_one("timestamp").value_or(""));
    return json::Value{std::move(prov)};
}

[[nodiscard]] json::Value string_array_json(const std::vector<std::string>& vec) {
    json::Array arr;
    for (const auto& s : vec) {
        arr.emplace_back(s);
    }
    return json::Value{std::move(arr)};
}

[[nodiscard]] std::expected<std::string, std::string> read_text_input(const std::optional<std::string>& path) {
    if (!path.has_value() || *path == "-") {
        std::ostringstream ss;
        ss << std::cin.rdbuf();
        return ss.str();
    }
    std::ifstream in(*path, std::ios::binary);
    if (!in) {
        return std::unexpected(std::format("Failed to open input file '{}'", *path));
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int run_contract_and_save(const std::filesystem::path& store_path, const json::Value& request) {
    auto ks = load_store(store_path);
    if (!ks) {
        std::cerr << std::format("Error [{}]: {}\n", to_string(ks.error().code), ks.error().message);
        return 1;
    }

    auto res = contract::execute_json(*ks, request);
    if (!res.ok) {
        std::cout << json::dump(res.response, true, 2) << "\n";
        return 1;
    }
    if (res.updated_state.has_value()) {
        if (auto saved = save_store(*res.updated_state, store_path); !saved) {
            std::cerr << std::format("Save error [{}]: {}\n",
                                     to_string(saved.error().code), saved.error().message);
            return 1;
        }
    }
    std::cout << json::dump(res.response, true, 2) << "\n";
    return 0;
}

}  // namespace

int main(int argc, char* argv[]) {
    auto parsed = parse_cli(argc, argv);
    if (!parsed) {
        std::cerr << "Argument error: " << parsed.error() << "\n";
        return 2;
    }
    const auto& args = *parsed;

    if (args.command == "help") {
        print_help();
        return 0;
    }
    if (args.command == "version") {
        std::cout << "rrsk 0.2.1 (contract " << contract::kContractVersion << ")\n";
        return 0;
    }

    if (args.command == "migrate-store") {
        const auto in_opt = args.get_one("input");
        const auto out_opt = args.get_one("output");
        if (!in_opt || !out_opt) {
            std::cerr << "migrate-store requires '--input <old.json>' and '--output <new.json>'\n";
            return 2;
        }
        Provenance p;
        p.method = args.get_one("method").value_or("rrsk_store_migration_v1_to_v2");
        p.elaborated_by = args.get_one("elaborated-by").value_or("");
        p.authorized_by = args.get_one("authorized-by").value_or("");
        p.rationale_ref = args.get_one("rationale").value_or("");
        p.timestamp = args.get_one("timestamp").value_or("");

        auto res = migrate_store_file(MigrationOptions{*in_opt, *out_opt, std::move(p)});
        if (!res) {
            std::cerr << std::format("Migration error [{}]: {}\n",
                                     to_string(res.error().code), res.error().message);
            return 1;
        }
        json::Object out;
        out.emplace("contract", std::string(contract::kContractVersion));
        out.emplace("digest_scheme", std::string(to_string(res->migrated_state.digest_scheme)));
        out.emplace("from_digest_scheme", std::string(to_string(res->record.from_digest_scheme)));
        out.emplace("from_format", res->record.from_format);
        out.emplace("migration_id", res->record.migration_id);
        out.emplace("ok", true);
        out.emplace("output", *out_opt);
        out.emplace("record_digest", res->record.record_digest);
        out.emplace("source_store_sha256", res->record.source_store_sha256);
        out.emplace("states_migrated", static_cast<std::int64_t>(res->states_migrated));
        out.emplace("store_format", res->migrated_state.store_format);
        out.emplace("transitions_preserved", static_cast<std::int64_t>(res->transitions_preserved));
        std::cout << json::dump(json::Value{std::move(out)}, true, 2) << "\n";
        return 0;
    }

    const auto store_opt = args.get_one("store");
    if (!store_opt.has_value()) {
        std::cerr << "Missing required flag '--store <path>'\n";
        return 2;
    }
    const std::filesystem::path store_path{*store_opt};

    if (args.command == "init") {
        if (std::filesystem::exists(store_path)) {
            std::cerr << std::format("Store '{}' already exists\n", store_path.string());
            return 1;
        }
        KernelState empty;
        if (auto saved = save_store(empty, store_path); !saved) {
            std::cerr << std::format("Init error [{}]: {}\n",
                                     to_string(saved.error().code), saved.error().message);
            return 1;
        }
        json::Object out;
        out.emplace("contract", std::string(contract::kContractVersion));
        out.emplace("initialized", true);
        out.emplace("store", store_path.string());
        std::cout << json::dump(json::Value{std::move(out)}, true, 2) << "\n";
        return 0;
    }

    if (args.command == "exec") {
        auto text = read_text_input(args.get_one("input"));
        if (!text) {
            std::cerr << text.error() << "\n";
            return 2;
        }
        auto jv = json::parse(*text);
        if (!jv) {
            std::cerr << "JSON parse error: " << jv.error() << "\n";
            return 2;
        }
        if (jv->is_object()) {
            return run_contract_and_save(store_path, *jv);
        }
        if (const auto* arr = jv->as_array()) {
            auto ks = load_store(store_path);
            if (!ks) {
                std::cerr << std::format("Error [{}]: {}\n",
                                         to_string(ks.error().code), ks.error().message);
                return 1;
            }
            KernelState working = *ks;
            bool mutated = false;
            json::Array results;
            for (const auto& req : *arr) {
                auto res = contract::execute_json(working, req);
                results.push_back(res.response);
                if (!res.ok) {
                    json::Object out;
                    out.emplace("contract", std::string(contract::kContractVersion));
                    out.emplace("ok", false);
                    out.emplace("results", json::Value{std::move(results)});
                    std::cout << json::dump(json::Value{std::move(out)}, true, 2) << "\n";
                    return 1;
                }
                if (res.updated_state.has_value()) {
                    working = std::move(*res.updated_state);
                    mutated = true;
                }
            }
            if (mutated) {
                if (auto saved = save_store(working, store_path); !saved) {
                    std::cerr << std::format("Save error [{}]: {}\n",
                                             to_string(saved.error().code), saved.error().message);
                    return 1;
                }
            }
            json::Object out;
            out.emplace("contract", std::string(contract::kContractVersion));
            out.emplace("ok", true);
            out.emplace("results", json::Value{std::move(results)});
            std::cout << json::dump(json::Value{std::move(out)}, true, 2) << "\n";
            return 0;
        }
        std::cerr << "exec input must be a JSON object or array of request objects\n";
        return 2;
    }

    if (args.command == "verify") {
        auto ks = load_store(store_path);
        if (!ks) {
            std::cerr << std::format("Error [{}]: {}\n",
                                     to_string(ks.error().code), ks.error().message);
            return 1;
        }
        const auto inv_report = verify_invariants(*ks);
        const auto replay = Kernel::verify_replay_predictability(*ks);

        json::Object out;
        out.emplace("contract", std::string(contract::kContractVersion));
        out.emplace("digest_scheme", std::string(to_string(ks->digest_scheme)));
        out.emplace("invariants", to_json(inv_report));
        out.emplace("migrations_count", static_cast<std::int64_t>(ks->migrations.size()));
        out.emplace("ok", inv_report.ok() && replay.has_value() && *replay);
        if (replay.has_value()) {
            out.emplace("replay_ok", *replay);
            out.emplace("transitions_replayed", static_cast<std::int64_t>(ks->transition_log.size()));
        } else {
            out.emplace("replay_ok", false);
            out.emplace("replay_error", replay.error().message);
        }
        out.emplace("store_format", ks->store_format);
        out.emplace(
            "verification_scope",
            "Cryptographic and structural consistency verified; external historical authenticity and institutional authorization depend on external custody/governance.");
        std::cout << json::dump(json::Value{std::move(out)}, true, 2) << "\n";
        return (inv_report.ok() && replay.has_value() && *replay) ? 0 : 1;
    }

    if (args.command == "migrations") {
        json::Object req;
        req.emplace("contract", std::string(contract::kContractVersion));
        req.emplace("op", "list_migrations");
        req.emplace("params", json::Object{});
        return run_contract_and_save(store_path, json::Value{std::move(req)});
    }

    if (args.command == "export-bundle") {
        const auto sp_opt = args.get_one("space");
        const auto out_opt = args.get_one("output");
        if (!sp_opt || !out_opt) {
            std::cerr << "export-bundle requires '--space <space_id>' and '--output <bundle.json>'\n";
            return 2;
        }
        auto ks = load_store(store_path);
        if (!ks) {
            std::cerr << std::format("Error [{}]: {}\n", to_string(ks.error().code), ks.error().message);
            return 1;
        }
        auto bundle = export_space_bundle(*ks, *sp_opt);
        if (!bundle) {
            std::cerr << std::format("Export error [{}]: {}\n",
                                     to_string(bundle.error().code), bundle.error().message);
            return 1;
        }
        if (auto saved = save_space_bundle(*bundle, *out_opt); !saved) {
            std::cerr << std::format("Save bundle error [{}]: {}\n",
                                     to_string(saved.error().code), saved.error().message);
            return 1;
        }
        json::Object out;
        out.emplace("bundle_digest", bundle->bundle_digest);
        out.emplace("contract", std::string(contract::kContractVersion));
        out.emplace("exported_head_state_id", bundle->exported_head_state_id);
        out.emplace("format", bundle->format);
        out.emplace("ok", true);
        out.emplace("output", *out_opt);
        out.emplace("root_space_id", bundle->root_space_id);
        out.emplace("spaces_in_closure", static_cast<std::int64_t>(bundle->payload.spaces.size()));
        out.emplace("transitions_in_closure", static_cast<std::int64_t>(bundle->payload.transition_log.size()));
        std::cout << json::dump(json::Value{std::move(out)}, true, 2) << "\n";
        return 0;
    }

    if (args.command == "import-bundle") {
        const auto in_opt = args.get_one("input");
        if (!in_opt) {
            std::cerr << "import-bundle requires '--input <bundle.json>'\n";
            return 2;
        }
        auto ks = load_store(store_path);
        if (!ks) {
            std::cerr << std::format("Error [{}]: {}\n", to_string(ks.error().code), ks.error().message);
            return 1;
        }
        auto bundle = load_space_bundle(*in_opt);
        if (!bundle) {
            std::cerr << std::format("Load bundle error [{}]: {}\n",
                                     to_string(bundle.error().code), bundle.error().message);
            return 1;
        }
        auto imported = import_space_bundle(*ks, *bundle);
        if (!imported) {
            std::cerr << std::format("Import error [{}]: {}\n",
                                     to_string(imported.error().code), imported.error().message);
            return 1;
        }
        if (auto saved = save_store(imported->state, store_path); !saved) {
            std::cerr << std::format("Save error [{}]: {}\n",
                                     to_string(saved.error().code), saved.error().message);
            return 1;
        }
        json::Object out;
        out.emplace("applied_transitions", static_cast<std::int64_t>(imported->applied_transitions));
        out.emplace("contract", std::string(contract::kContractVersion));
        out.emplace("head_state_id", imported->head_state_id);
        out.emplace("ok", true);
        out.emplace("root_space_id", imported->root_space_id);
        out.emplace(
            "skipped_identical_states", static_cast<std::int64_t>(imported->skipped_identical_states));
        out.emplace("state_digest", imported->state.states.at(imported->head_state_id)->state_digest);
        std::cout << json::dump(json::Value{std::move(out)}, true, 2) << "\n";
        return 0;
    }

    if (args.command == "mcp") {
        if (!std::filesystem::exists(store_path)) {
            std::cerr << std::format("Store '{}' does not exist (run 'rrsk init' first)\n",
                                     store_path.string());
            return 1;
        }
        mcp::McpServer server(store_path);
        return server.run_stdio(std::cin, std::cout);
    }

    if (args.command == "serve") {
        if (!std::filesystem::exists(store_path)) {
            std::cerr << std::format("Store '{}' does not exist (run 'rrsk init' first)\n",
                                     store_path.string());
            return 1;
        }
        const std::string host = args.get_one("host").value_or("127.0.0.1");
        std::uint16_t port = 8080;
        if (const auto port_str = args.get_one("port")) {
            const auto [ptr, ec] = std::from_chars(
                port_str->data(), port_str->data() + port_str->size(), port);
            if (ec != std::errc{} || ptr != port_str->data() + port_str->size()) {
                std::cerr << std::format("Invalid --port '{}'\n", *port_str);
                return 2;
            }
        }
        static rest::RestServer* g_server = nullptr;
        rest::RestServer server(store_path);
        auto bound = server.start(host, port);
        if (!bound) {
            std::cerr << std::format("Server start error [{}]: {}\n",
                                     to_string(bound.error().code), bound.error().message);
            return 1;
        }
        g_server = &server;
        auto stop_handler = +[](int) {
            if (g_server) {
                g_server->request_stop();
            }
        };
        std::signal(SIGINT, stop_handler);
        std::signal(SIGTERM, stop_handler);
        std::cerr << std::format(
            "rrsk REST API ({}) listening on http://{}:{} (store: {})\n",
            contract::kContractVersion, host, *bound, store_path.string());
        server.serve_loop();
        g_server = nullptr;
        return 0;
    }

    auto make_req = [&](std::string_view op, json::Object params) {
        json::Object req;
        req.emplace("contract", std::string(contract::kContractVersion));
        req.emplace("op", std::string(op));
        req.emplace("params", json::Value{std::move(params)});
        return json::Value{std::move(req)};
    };

    if (args.command == "list-spaces") {
        return run_contract_and_save(store_path, make_req("list_spaces", {}));
    }

    if (args.command == "inspect") {
        json::Object p;
        if (auto s = args.get_one("state")) p.emplace("state_id", *s);
        if (auto sp = args.get_one("space")) p.emplace("space_id", *sp);
        return run_contract_and_save(store_path, make_req("get_state", std::move(p)));
    }

    if (args.command == "trajectory") {
        json::Object p;
        if (auto sp = args.get_one("space")) p.emplace("space_id", *sp);
        return run_contract_and_save(store_path, make_req("get_trajectory", std::move(p)));
    }

    if (args.command == "trace-provenance") {
        json::Object p;
        if (auto s = args.get_one("state")) p.emplace("state_id", *s);
        if (auto r = args.get_one("resource")) p.emplace("resource_id", *r);
        return run_contract_and_save(store_path, make_req("trace_provenance", std::move(p)));
    }

    if (args.command == "project-constituent") {
        json::Object p;
        if (auto s = args.get_one("composed-state")) p.emplace("composed_state_id", *s);
        if (auto sp = args.get_one("origin-space")) p.emplace("origin_space_id", *sp);
        return run_contract_and_save(store_path, make_req("project_constituent", std::move(p)));
    }

    // Write subcommands
    json::Object params;
    params.emplace("provenance", build_provenance_json(args));
    params.emplace("metadata", args.get_metadata());

    if (args.command == "create-space") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        return run_contract_and_save(store_path, make_req("create_space", std::move(params)));
    }
    if (args.command == "register-materiality") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        if (auto id = args.get_one("id")) params.emplace("id", *id);
        if (auto k = args.get_one("kind")) params.emplace("kind", *k);
        if (auto l = args.get_one("locator")) params.emplace("locator", *l);
        if (auto d = args.get_one("digest")) params.emplace("digest", *d);
        return run_contract_and_save(store_path, make_req("register_materiality", std::move(params)));
    }
    if (args.command == "constitute-identity") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        if (auto id = args.get_one("id")) params.emplace("id", *id);
        if (auto ctx = args.get_one("context")) params.emplace("context_id", *ctx);
        return run_contract_and_save(store_path, make_req("constitute_identity", std::move(params)));
    }
    if (args.command == "characterize") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        if (auto id = args.get_one("id")) params.emplace("id", *id);
        if (auto t = args.get_one("target")) params.emplace("target_id", *t);
        if (auto dim = args.get_one("dimension")) params.emplace("dimension", *dim);
        if (auto val = args.get_one("value")) params.emplace("value", *val);
        if (auto ctx = args.get_one("context")) params.emplace("context_id", *ctx);
        if (auto sup = args.get_one("supersedes")) params.emplace("supersedes", *sup);
        return run_contract_and_save(store_path, make_req("characterize", std::move(params)));
    }
    if (args.command == "relate") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        if (auto id = args.get_one("id")) params.emplace("id", *id);
        if (auto k = args.get_one("kind")) params.emplace("kind", *k);
        if (auto src = args.get_one("source")) params.emplace("source_id", *src);
        if (auto tgt = args.get_one("target")) params.emplace("target_id", *tgt);
        if (auto ctx = args.get_one("context")) params.emplace("context_id", *ctx);
        if (auto sup = args.get_one("supersedes")) params.emplace("supersedes", *sup);
        return run_contract_and_save(store_path, make_req("relate", std::move(params)));
    }
    if (args.command == "define-context") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        if (auto id = args.get_one("id")) params.emplace("id", *id);
        if (auto k = args.get_one("kind")) params.emplace("kind", *k);
        params.emplace("member_ids", string_array_json(args.get_csv_list("members")));
        return run_contract_and_save(store_path, make_req("define_context", std::move(params)));
    }
    if (args.command == "transition-status") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        if (auto t = args.get_one("target")) params.emplace("target_id", *t);
        if (auto st = args.get_one("status")) params.emplace("new_status", *st);
        return run_contract_and_save(store_path, make_req("transition_status", std::move(params)));
    }
    if (args.command == "compose") {
        if (auto sp = args.get_one("space")) params.emplace("new_space_id", *sp);
        else if (auto sp2 = args.get_one("new-space")) params.emplace("new_space_id", *sp2);
        params.emplace("constituent_state_ids", string_array_json(args.get_csv_list("constituents")));
        return run_contract_and_save(store_path, make_req("compose_spaces", std::move(params)));
    }
    if (args.command == "correspond") {
        if (auto sp = args.get_one("space")) params.emplace("space_id", *sp);
        if (auto id = args.get_one("id")) params.emplace("id", *id);
        if (auto k = args.get_one("kind")) params.emplace("kind", *k);
        if (auto ls = args.get_one("left-state")) params.emplace("left_state_id", *ls);
        if (auto lr = args.get_one("left-resource")) params.emplace("left_resource_id", *lr);
        if (auto rs = args.get_one("right-state")) params.emplace("right_state_id", *rs);
        if (auto rr = args.get_one("right-resource")) params.emplace("right_resource_id", *rr);
        return run_contract_and_save(store_path, make_req("correspond", std::move(params)));
    }

    std::cerr << std::format("Unknown command '{}'. Run 'rrsk help' for usage.\n", args.command);
    return 2;
}

