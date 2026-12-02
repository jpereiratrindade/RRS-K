# Migração, Versionamento e Continuidade Criptográfica (v0.2.1)

## 1. Origem da Incompatibilidade Entre v0.1.0 e v0.2.0

Na versão **0.1.0**, `canonical_state_payload` incluía `transition.sequence` (a posição global da operação no acervo hospedeiro) no cálculo do `state_digest` SHA-256.  
Na versão **0.2.0**, para viabilizar a portabilidade autônoma de espaços entre acervos (`SpaceBundle`), `transition.sequence` foi removido de `canonical_state_payload`, tornando o `state_digest` intrínseco ao espaço — porém mantendo o identificador `"format": "rrsk-store/0.1"`.

Como consequência, acervos legados da v0.1.0 passaram a falhar na verificação de integridade ao serem carregados pela v0.2.0.

## 2. Versionamento Explícito de Formatos e Esquemas de Digest

| Formato (`format`) | Esquema de Digest (`digest_scheme`) | Significado | Operações permitidas |
|---|---|---|---|
| `rrsk-store/0.1` | `rrsk-digest/0.1` (legado v0.1.0) | Digest dependente de `transition.sequence` | Leitura, inspeção, `verify`, `verify_replay`, `migrate-store` (mutações/exportações retornam `MIGRATION_REQUIRED`) |
| `rrsk-store/0.1` | `rrsk-digest/0.2` (transicional v0.2.0) | Digest intrínseco sem campo explícito `digest_scheme` | Leitura, inspeção, `verify`, `verify_replay`, `migrate-store` |
| `rrsk-store/0.2` | `rrsk-digest/0.2` (explícito v0.2.1+) | Digest intrínseco versionado + `migrations[]` | Todas as operações, exportação/importação de `SpaceBundle`, REST, MCP e CLI |

Acervos `rrsk-store/0.1` que misturem estados `0.1` e `0.2` são rejeitados com `INVARIANT_VIOLATION`. Nenhuma conversão silenciosa é realizada.

## 3. Prova Portável de Migração (`MigrationRecord`)

A migração explícita (`rrsk migrate-store`) nunca altera o acervo original nem seu diário `.transitions.ndjson`:

1. Verifica todos os invariantes e o replay completo do acervo de origem sob seu esquema nativo (e valida o `.transitions.ndjson` complementar, quando presente).
2. Registra `source_store_sha256` e `source_transitions_sha256` sobre os bytes originais.
3. Reconstitui o novo acervo em `rrsk-store/0.2` / `rrsk-digest/0.2`, verificando igualdade estrutural integral de todos os recursos e transições.
4. Grava em `migrations[]` um `MigrationRecord` contendo, para cada estado, um `StateDigestCorrespondence` com:
   - `state_id`
   - `original_sequence` (posição global no acervo de origem)
   - `from_digest_scheme` e `from_digest`
   - `to_digest_scheme` e `to_digest`
   - `record_digest` (SHA-256 sobre os metadados imutáveis e `provenance` do cabeçalho da migração)

Ao exportar um `SpaceBundle`, o kernel recorta apenas as correspondências pertencentes aos estados exportados, preservando `migration_id`, `record_digest`, `provenance`, `source_store_sha256` e `original_sequence`. Ao importar o bundle em outro acervo com sequência global deslocada, `verify_invariants` recomputa `from_digest` utilizando `original_sequence` — mantendo a prova criptográfica verificável após a portabilidade.

## 4. Limite Epistemológico: Consistência vs. Autenticidade Histórica

A verificação executável comprova **consistência criptográfica e estrutural** entre estados, digests legados sob `original_sequence` e registros de migração. Ela **não** substitui a custódia externa nem garante por si só autenticidade histórica ou legitimidade institucional das assinaturas/identificadores declarados em `provenance` (`elaborated_by`, `authorized_by`). Conforme o Documento Fundador, o `MigrationRecord` pertence à camada de envelope/persistência e **não** é registrado como transição de conhecimento no `transition_log`.

