# RRS-K — Kernel de Constituição de Espaços de Representação (v0.2.0)

Implementação experimental em **C++26** (`-std=c++26`, zero dependências externas além da biblioteca padrão C++) do kernel **RRS-K**, orientada pelos invariantes definidos em [docs/documento-fundador.md](docs/documento-fundador.md) e formalizados em [docs/primitivas-e-invariantes.md](docs/primitivas-e-invariantes.md).

## Estrutura

- `include/rrsk/` e `src/`: núcleo puro (`Kernel`), invariantes executáveis (`verify_invariants`), SHA-256 canônico, codec JSON estrito (RFC 8259), persistência atômica, contrato JSON versionado (`rrsk/0.1`), portabilidade autônoma de espaços (`SpaceBundle`), servidor MCP JSON-RPC 2.0 stdio (`McpServer`) e servidor REST HTTP/1.1 (`RestServer`).
- `src/cli/main.cpp`: interface CLI (`rrsk`) consumindo diretamente o contrato/núcleo, além dos modos `mcp`, `serve`, `export-bundle` e `import-bundle`.
- `experiments/dual_domain_experiment.cpp`: experimento com duas representações (`Conhecimento A` + `Conhecimento B` -> `Composição AB`) seguido de troca completa de domínio (bacia hidrográfica + ictiofauna).
- `experiments/autonomy_and_portability_experiment.cpp`: experimento ponta a ponta de autonomia, portabilidade entre 4 stores independentes via `SpaceBundle`, REST API ao vivo e servidor MCP.
- `tests/kernel_tests.cpp`: suíte de testes unitários e de invariantes sem dependências externas.

## Compilação e Execução

```bash
cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Executar os experimentos diretamente:

```bash
./build/rrsk_dual_domain_experiment
./build/rrsk_autonomy_portability_experiment
```

## CLI, Portabilidade, REST API e MCP

```bash
# Inicialização e criação de espaço
./build/rrsk init --store /tmp/rrsk_demo.json
./build/rrsk create-space --store /tmp/rrsk_demo.json --space espaco_a \
  --method investigacao_manual --elaborated-by pesquisa --authorized-by curadoria \
  --timestamp 2026-12-01T23:00:00Z
./build/rrsk verify --store /tmp/rrsk_demo.json

# Exportação e importação autônoma de espaços (SpaceBundle)
./build/rrsk export-bundle --store /tmp/rrsk_demo.json --space espaco_a --output /tmp/espaco_a.bundle.json
./build/rrsk import-bundle --store /tmp/rrsk_outro_store.json --input /tmp/espaco_a.bundle.json

# Servidor REST API HTTP/1.1 (/v0.1/*)
./build/rrsk serve --store /tmp/rrsk_demo.json --host 127.0.0.1 --port 8080

# Servidor MCP (JSON-RPC 2.0 sobre stdio)
./build/rrsk mcp --store /tmp/rrsk_demo.json
```

