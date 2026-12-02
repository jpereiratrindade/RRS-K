# RRS-K — Kernel de Constituição de Espaços de Representação (v0.1.0)

Implementação experimental em **C++26** (`-std=c++26`, zero dependências externas além da biblioteca padrão C++) do kernel **RRS-K**, orientada pelos invariantes definidos em [docs/documento-fundador.md](docs/documento-fundador.md) e formalizados em [docs/primitivas-e-invariantes.md](docs/primitivas-e-invariantes.md).

## Estrutura

- `include/rrsk/` e `src/`: núcleo puro (`Kernel`), invariantes executáveis (`verify_invariants`), SHA-256 canônico, codec JSON estrito (RFC 8259), persistência atômica e contrato JSON versionado (`rrsk/0.1`).
- `src/cli/main.cpp`: interface CLI (`rrsk`) consumindo diretamente o contrato/núcleo.
- `experiments/dual_domain_experiment.cpp`: experimento com duas representações (`Conhecimento A` + `Conhecimento B` -> `Composição AB`) seguido de troca completa de domínio (bacia hidrográfica + ictiofauna).
- `tests/kernel_tests.cpp`: suíte de testes unitários e de invariantes sem dependências externas.

## Compilação e Execução

```bash
cmake -B build -G Ninja -DCMAKE_CXX_COMPILER=g++ -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

Executar o experimento diretamente:

```bash
./build/rrsk_dual_domain_experiment
```

Exemplo rápido com a CLI:

```bash
./build/rrsk init --store /tmp/rrsk_demo.json
./build/rrsk create-space --store /tmp/rrsk_demo.json --space espaco_a \
  --method investigacao_manual --elaborated-by pesquisa --authorized-by curadoria \
  --timestamp 2026-12-01T23:00:00Z
./build/rrsk verify --store /tmp/rrsk_demo.json
```

