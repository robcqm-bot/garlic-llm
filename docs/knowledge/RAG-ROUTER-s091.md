# Enrutamiento por reglas deterministas y conjunto reservado (`s091`)

Fecha local: 27 de noviembre de 2026 (`PR-73`, continuación de `s090`/`1e8e349`, prioridad `P2-01 / P0-01`).
Recibo verificable: [router-rules-s091.json](../validation/router-rules-s091.json).

## Diseño e invariantes (`pc/rag_router.py`)

Siguiendo [BACKLOG-PRIORITIES-s088.md](BACKLOG-PRIORITIES-s088.md), se implementó y midió el enrutador determinista de texto libre por reglas antes de entrenar ningún clasificador MLP ni alterar el reranker:

- **Rutas posibles**: `hybrid_rag`, `tool_advisory` (`calculator`, `python_sandbox`, `console_telemetry`), `abstain_missing_data` y `base_fallback`.
- **Invariante de seguridad (`P0-03`)**: `permission_granted` es siempre `false`; toda sugerencia `tool_advisory` emite `requires_firewall_gate: true`. Los dominios críticos (`medicine`, `survival`, `food_preservation`) marcan `critical_tier_only: true` (incluso cuando figuran entre dos candidatos empatados o cercanos).
- **Ambigüedad explícita**: cuando dos o más dominios superan `MIN_DOMAIN_SCORE = 2` dentro del margen (`70%` con mínimo `4`, o empate exacto), se registra `ambiguous: true` y `candidate_domains` ordenados por puntuación; ante empate exacto cae de forma segura a `base_fallback` (`fell_back_to_base: true`) sin adivinar dominio en silencio.
- **Integración opcional**: [rag_assistant.py](../../pc/rag_assistant.py) añade `auto_route=False` (`--auto-route` en CLI) preservando compatibilidad exacta cuando se omite; si se activa sin `--domain`, evita lanzar recuperación/expansión GPU cuando la consulta pide datos personales faltantes o está fuera de dominio.

## Medición en conjunto reservado (`Medido`)

Dataset congelado [router-heldout-s091.json](../../tests/data/router-heldout-s091.json) (`SHA-256 e6b5c869...`, 48 casos nuevos, 0 reutilizados de las 8 preguntas de desarrollo o las 22 de `s090`), evaluado con [rag_router_eval.py](../../pc/rag_router_eval.py) ([router-eval.json](../../build/hardware-s091/router-eval.json)):

| Categoría | Aciertos | Total | Notas |
|---|---:|---:|---|
| `domain_rag` (22 dominios del corpus) | 22 | 22 | 3 dominios críticos marcados `critical_tier_only: true` |
| `tool_advisory` (`calculator`, `python_sandbox`, `console_telemetry`) | 8 | 8 | `0` permisos concedidos, `8/8` `requires_firewall_gate: true` |
| `abstain_missing_data` | 5 | 6 | Falla `abs-glucose`: no cubre pretérito `"no te envié"` |
| `out_of_domain_fallback` | 6 | 6 | `domain: null`, `needs_memory_rag: false` |
| `ambiguous_multi_domain` | 6 | 6 | Ambos dominios esperados en `candidate_domains[:2]` y `ambiguous: true` |
| **Total** | **47** | **48** | **97.92%** (`false_rag_on_abstain_or_ood = 1 / 12`) |

- **Coste medido (`Medido`)**: mediana **1,882 µs** por consulta (máximo **2,899 µs**, total 48 casos **88,446 µs**), pico `tracemalloc` **66,128 bytes** (~64.6 KiB), cero llamadas GPU/red.
- **Diagnóstico post-hoc sobre las 22 preguntas retiradas `s090`** (separado del benchmark reservado): **22/22** enrutamientos esperados (incluidos los dos controles `absent-measurement` y `absent-sales` en `abstain_missing_data`, y `variance-denominator` como `tool_advisory: calculator` con `domain=science`).

## Hallazgo negativo y límites

- **Fallo medido en `abs-glucose`**: `_ABSENCE_PATTERNS` contempló participios (`enviado`, `compartido`, `proporcionado`), pero no conjugaciones en pretérito como `"no te envié el registro"`. No se ajustaron las reglas tras medir el conjunto reservado para no contaminar la cifra; queda documentado para la siguiente iteración con nuevo conjunto de verificación.
- **Suite host**: `98/98` pruebas C/Python pasaron en directorio limpio (`build/hardware-s091/host-final.log`), incluyendo 6 nuevas pruebas unitarias en [rag_router_test.py](../../tests/rag_router_test.py) y `--selftest` en `pc/rag_router.py`.
