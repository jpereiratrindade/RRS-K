# RRS-K v0.1.0 — Primitivas, Recursos, Invariantes e Contrato

## 1. Modelo de Transição de Estado

O núcleo opera como função pura e determinística sobre estados imutáveis compartilhados:

$$S_{n+1} = K(S_n, O, P)$$

- Se $O(P)$ satisfaz todas as pré-condições e o estado candidato $S_{n+1}$ satisfaz $\mathcal{I}(S_{n+1}) = \text{verdadeiro}$, a transição retorna o novo `KernelState` com `state_digest` SHA-256 canônico e registro no `transition_log`.
- Se qualquer pré-condição ou invariante falhar, `Kernel::apply` retorna `KernelError` e $S_n$ permanece integralmente preservado.

## 2. Os 6 Recursos Estruturais + Proveniência e Estado

1. **`Materiality`** (`id`, `kind`, `locator`, `digest`, `provenance`, `metadata`) — lastro material verificável.
2. **`Identity`** (`id`, `context_id?`, `status`, `provenance`, `metadata`) — identidade persistente independente de rótulos ou descritores.
3. **`Descriptor`** (`id`, `target_id`, `dimension`, `value`, `context_id?`, `supersedes?`, `status`, `provenance`, `metadata`) — caracterização aberta em qualquer dimensão; `target_id` pode referenciar qualquer recurso (exceto quando inválido estruturalmente).
4. **`Relation`** (`id`, `kind`, `source_id`, `target_id`, `context_id?`, `supersedes?`, `status`, `provenance`, `metadata`) — vínculo tipado aberto entre dois recursos do mesmo estado.
5. **`Context`** (`id`, `kind`, `member_ids[]`, `status`, `provenance`, `metadata`) — recorte contextual explícito sobre recursos existentes.
6. **`Correspondence`** (`id`, `kind`, `left_state_id`, `left_resource_id`, `right_state_id`, `right_resource_id`, `status`, `provenance`, `metadata`) — articulação explícita entre recursos pertencentes a estados distintos.

Acompanhados por:
- **`Provenance`**: `materiality_ids[]`, `method`, `elaborated_by`, `authorized_by`, `rationale_ref`, `timestamp`, `metadata`.
- **`RepresentationState`**: snapshot imutável identificado por `<space_id>@r<revision>`, com `parent_state_ids`, `constituent_states`, mapas dos 6 recursos, mapa `origins` (`OriginContribution{space_id, state_id}`), `transition` e `state_digest` (SHA-256).
- **`KernelState`**: registro global de espaços (`SpaceRecord`), snapshots (`states`) e `transition_log` ordenado.

## 3. As 9 Primitivas de Escrita

| Operação (`op`) | Efeito principal |
|---|---|
| `create_space` | Constitui um novo espaço de representação no estado inicial `r0`. |
| `register_materiality` | Registra uma materialidade de fundamentação no espaço alvo. |
| `constitute_identity` | Constitui uma identidade persistente ancorada em materialidade(s). |
| `characterize` | Associa um descritor aberto (`dimension`, `value`) a um recurso existente; opcionalmente marca um descritor anterior como `Superseded`. |
| `relate` | Estabelece uma relação aberta (`kind`) entre dois recursos do espaço; opcionalmente marca uma relação anterior como `Superseded`. |
| `define_context` | Define um contexto sobre um conjunto de recursos existentes no espaço. |
| `transition_status` | Altera o estado epistêmico (`Active`, `Superseded`, `Contested`, `Retracted`) de um recurso mutável (proibido para `Materiality`). |
| `compose_spaces` | Articula $\ge 2$ estados em um novo espaço composto `r0`, preservando identidades, proveniências, `origins` e detectando conflitos (`CompositionConflict`). |
| `correspond` | Registra correspondência explícita entre dois recursos de dois estados distintos em um espaço alvo. |

## 4. Os 9 Invariantes Executáveis (`verify_invariants`)

1. **Identidade (`identity`)**: toda `Identity` presente em qualquer estado pai permanece presente com o mesmo `ResourceId` em todo estado descendente.
2. **Multiplicidade (`multiplicity`)**: múltiplos descritores podem coexistir sobre o mesmo `(target_id, dimension)` sem perda ou colisão de `ResourceId`.
3. **Extensibilidade (`extensibility`)**: `dimension` e `kind` são cadeias abertas não vazias, sem enumeração temática fechada no kernel.
4. **Integridade (`integrity`)**: unicidade global de `ResourceId` por estado, validade referencial interna e entre estados (`Correspondence`), aciclicidade de `supersedes` e do grafo de estados, e igualdade exata de `compute_state_digest(s) == s.state_digest`.
5. **Proveniência (`provenance`)**: todo processo e transição possui `method`, `elaborated_by`, `authorized_by` e `timestamp` não vazios; `Materiality` possui `kind`, `locator`, `digest`; recursos derivados possuem `materiality_ids` não vazio e integralmente resolúvel em `s.materialities`.
6. **Continuidade (`continuity`)**: histórico por espaço inicia em `r0`, incrementa de 1 em 1 até `head_state_id`, preserva todos os recursos de todos os estados pais nos descendentes e garante `child.revision == parent.revision + 1` para pais do mesmo `space_id`.
7. **Composição (`composition`)**: estados compostos (`constituent_states.size() >= 2`) preservam todos os recursos, proveniências e `OriginContribution` de cada constituinte.
8. **Recuperabilidade (`recoverability`)**: toda referência em `spaces`, `history`, `head_state_id`, `parent_state_ids`, `constituent_states` e `transition_log` resolve para um snapshot existente e não nulo, com `origins` presente para todo recurso.
9. **Previsibilidade (`predictability`)**: sequência contígua `1..N` no `transition_log` e equivalência exata bit a bit de todos os `state_digest` sob reexecução completa (`verify_replay_predictability`).

## 5. Contrato JSON Versionado (`rrsk/0.1`) e Interfaces de Consumo

Requisição:
```json
{
  "contract": "rrsk/0.1",
  "op": "<nome_da_operacao>",
  "params": { ... }
}
```

Resposta:
```json
{
  "contract": "rrsk/0.1",
  "ok": true,
  "op": "<nome_da_operacao>",
  "result": { ... }
}
```
Em caso de erro, `"ok": false` e `"error": {"code": "...", "message": "...", "detail": "..."}`.

Todas as interfaces de consumo delegam diretamente para `rrsk::contract::execute_json`, sem duplicação da lógica do kernel:
- **CLI (`rrsk`)**: subcomandos diretos, `exec`, `export-bundle`, `import-bundle`, `mcp` e `serve`.
- **REST API (`rrsk serve`)**: servidor HTTP/1.1 em `/v0.1/*` (`/health`, `/v0.1/exec`, `/v0.1/spaces`, `/v0.1/spaces/{id}/bundle`, `/v0.1/compose`, `/v0.1/bundles/import`, `/v0.1/states/{id}`, `/v0.1/verify`).
- **MCP (`rrsk mcp`)**: servidor JSON-RPC 2.0 sobre stdio expondo 18 tools (`rrsk_*`) e recursos dinâmicos `rrsk://spaces/<id>[/trajectory|/bundle]`.

## 6. Autonomia e Portabilidade Individual de Espaços (`rrsk-space-bundle/0.1`)

Em acervos `rrsk-store/0.2` (`rrsk-digest/0.2`), o `state_digest` de cada `RepresentationState` é calculado sobre o payload intrínseco do espaço (excluindo o `sequence` global do store hospedeiro). Isso permite exportar qualquer espaço com seu fechamento causal transitivo em um `SpaceBundle` autônomo (`export_space_bundle`), verificar sua integridade, reexecução determinística e eventuais provas de migração (`verify_space_bundle`) e importá-lo atomicamente em outro store independente (`import_space_bundle`) preservando idênticos digests SHA-256. Para compatibilidade e migração explícita de acervos legados `rrsk-store/0.1`, consulte [docs/migracao-e-continuidade.md](migracao-e-continuidade.md).

## 7. Nota sobre Verificação Técnica vs. Avaliação Experimental

Os testes automatizados verificam a conformidade técnica das primitivas, dos invariantes, da persistência, da portabilidade de bundles e dos adaptadores REST/MCP/CLI. A suficiência científica e epistemológica das hipóteses **H01–H04** e das propriedades de autonomia e disponibilização dinâmica permanece objeto de exame experimental contínuo sobre domínios diversos (a exemplo de `experiments/dual_domain_experiment.cpp` e `experiments/autonomy_and_portability_experiment.cpp`).

