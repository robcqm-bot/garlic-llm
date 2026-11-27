# s091 — router determinista por reglas y evaluación reservada (`P2-01 / P0-01`)

Fecha local: 27 de noviembre de 2026. Predecesor: `s090`/`1e8e349`. `PR-73` local.
Informes: `docs/knowledge/RAG-ROUTER-s091.md`, `docs/validation/router-rules-s091.json`.
Estado: `RULE_ROUTER_EVALUATED_ON_RESERVED_SET`.

## Completado (`Medido`)

- **Router por reglas (`pc/rag_router.py`)**: clasifica texto libre en `hybrid_rag` (22 dominios no históricos de `s083-knowledge-v3.sqlite`, con `critical_tier_only` en `medicine`/`survival`/`food_preservation`), `tool_advisory` (`calculator`, `python_sandbox`, `console_telemetry`, siempre `requires_firewall_gate: true` y `permission_granted: false`), `abstain_missing_data` y `base_fallback` (fuera de dominio o empate ambiguo).
- **Integración opcional (`pc/rag_assistant.py`)**: parámetro `auto_route=False` (`--auto-route`), manteniendo 100% intacto el comportamiento por defecto; cuando se activa sin dominio explícito, omite llamadas GPU de expansión/rerank en `abstain_missing_data` y `base_fallback`.
- **Evaluación reservada (`pc/rag_router_eval.py`, `tests/data/router-heldout-s091.json`, 48 casos nuevos)**:
  - **47/48 (97.92%)**: `domain_rag` 22/22, `tool_advisory` 8/8, `abstain_missing_data` 5/6, `out_of_domain_fallback` 6/6, `ambiguous_multi_domain` 6/6.
  - `false_rag_on_abstain_or_ood`: 1/12 (`abs-glucose`, por no coincidir el pretérito `"no te envié"` con `_ABSENCE_PATTERNS`).
  - `permission_grants`: 0; `firewall_violations`: 0.
  - Latencia mediana **1,882 µs** (máx **2,899 µs**); pico `tracemalloc` **66,128 bytes**.
- **Diagnóstico post-hoc en las 22 preguntas retiradas de `s090`**: `22/22` (`build/hardware-s091/s090-routing-diagnostic.json`, separado del conjunto reservado).
- **Suite host completa**: `98/98` (`build/hardware-s091/host-final.log`), incluyendo `tests/rag_router_test.py` (`6/6`) y `python -m pc.rag_router --selftest`.

## Aprendizaje, tools y siguiente trabajo

- **Fallo documentado sin sobreajuste**: las conjugaciones en pretérito (`"no te envié"`) faltan en `_ABSENCE_PATTERNS`; no se retocaron tras ver el resultado del benchmark reservado.
- **Tools deterministas añadidos**: `pc/rag_router.py` (`--selftest` incluido) y `pc/rag_router_eval.py` con pruebas automatizadas en `tests/rag_router_test.py`; no se requiere nueva skill.
- **Siguiente trabajo**: (1) en recuperación RAG (`s090`), mitigar `fusion_pool_loss` previo al rerank (p. ej. ampliar `candidate_k` o ponderación RRF por consulta/idioma antes del corte top-8); (2) integrar herramientas deterministas (`P2-03` / `P2-04`: calculadora/Python/telemetría tras firewall + Sidecar) y comparar `base` vs `base+BM25` vs `base+herramientas` con preguntas nuevas reservadas; (3) solo después valorar MLP si supera a las reglas sobre un nuevo conjunto reservado.
- **Restricciones vigentes**: corpus congelado; no tocar `docs/audit-2026-11-21/` ni claves; no CLOSE/INSTALL/LAUNCH/CLEAN/9090/push. Commit local `main` solamente.
