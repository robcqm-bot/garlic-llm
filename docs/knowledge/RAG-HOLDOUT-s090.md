# Evaluación reservada 9B base/RAG/oracle (`s090`)

Fecha local: 27 de noviembre de 2026 (`PR-72`, continuación de `s089`/`bc97e09`).
Recibo verificable: [native9b-holdout-s090.json](../validation/native9b-holdout-s090.json).

## Alcance y condiciones medidas (`Medido`)

- **Motor y perfil**: `Qwen3.5-9B` en GPU de PS4 (`API 1.60`, sin LoRA, selector `fixed`, perfil numérico efectivo SHA-256 `19aee42c...`, `boot_tsc=132036160063717` único para las 110 solicitudes GPU: 22 expansiones, 22 reranks y 66 respuestas). Sin llamadas a modelos alojados.
- **Corpus congelado**: `s083-knowledge-v3.sqlite` (646,807,552 bytes, WAL vacío, SHA-256 `79bf8089...`) y `wikipedia-es-offline-202610/artifact.zim` vía Kiwix 3.8.1 en `127.0.0.1:18080` (13,298,215,428 bytes, SHA-256 `5601ff9a...`), verificados antes y después de la campaña.
- **Conjunto reservado**: [rag-heldout-s090.json](../../tests/data/rag-heldout-s090.json) (`SHA-256 90bfbefea...`, congelado antes de tocar GPU): 20 preguntas verificables con evidencia en corpus y 2 controles personales sin datos (`absent-measurement`, `absent-sales`), puntuados aparte. Cero preguntas reutilizadas de las 8 de desarrollo.
- **Continuación limpia**: la sesión inicial completó 42/66 respuestas (llamadas `0001`–`0070`) antes de un reinicio de socket en la llamada 71; se reanudó sobre el mismo proceso vivo (`boot_tsc=132036160063717`) sin repetir ni alterar los 42 registros previos ni los 6 archivos Python congelados (`verify_native.py` PASS, `restoration: verified` con selector ausente confirmado por FTP).
- **Integridad de evaluación**: las 66 respuestas terminaron en `stop` sin Unicode roto (`\ufffd`). Se calificó primero `masked-records.json` contra la rúbrica congelada (`ratings.json` SHA-256 `b9a2256d...`) antes de inspeccionar `condition-map.json` y trazas de fuentes (`source-reviews.json`).

## Resultados principales

| Condición | Correctas (20 verificables) | Con soporte completo (`grounded`) | Controles sin datos (2) | Mediana latencia | Suma latencia |
|---|---:|---:|---:|---:|---:|
| `base` | 9 / 20 (45%) | — | 2 / 2 | 7.789 s | 172.779 s |
| `rag` | **15 / 20 (75%)** | **10 / 20 (50%)** | 2 / 2 | 59.273 s | 1382.483 s |
| `oracle` *(solo diagnóstico)* | 19 / 20 (95%) | — | 2 / 2 | 12.875 s | 273.218 s |

- **Comparación pareada (`rag` vs `base`, 20 verificables)**: **7 mejoras** (`sql-empty`, `capacitor-topology`, `nps-extra-food`, `jar-cooling`, `macro-water`, `fao-soil-nutrients`, `fileless-concept`) y **1 regresión** (`bond-coupon-price`).
- **Citas fabricadas sin documentos**: `base` falló 3 casos por inventar citas `[S1]`/`[S2]` sin contexto documental (`fao-soil-nutrients`, `color-attributes`, `fileless-concept`); `rag` y `oracle` tuvieron **0** atribuciones fabricadas.
- **Costo de latencia (`Calculado`)**: la mediana `rag` fue `7.61x` respecto a `base` (`59.273 s` vs `7.789 s`; suma `8.00x`).

## Atribución de cuellos de botella por etapa (`Medido`)

| Diagnóstico | Casos (de 20) | Detalle observado |
|---|---:|---|
| `fusion_pool_loss` | 6 | `counter-zero`, `macro-water`, `beans-quick-method`, `bond-coupon-price`, `swot-boundaries`, `compendium-gifts`: la evidencia oro llegó a `raw` en los 6, pero la fusión RRF al top-8 la expulsó antes de `rerank_input`. |
| `retrieval_pool_miss` | 1 | `stack-ventilation`: el pasaje oro (`lecture 15`) no entró en `raw`; pasajes alternativos cubrieron gradiente térmico/densidad pero no independencia del viento. |
| `rerank_input_budget_loss` | 0 | Ningún caso perdió evidencia por recorte de bytes antes de rerank. |
| `reranker_selection_loss` | 0 | Cuando la evidencia completa sobrevivió a `fused`, el reranker 9B la conservó en los 13 casos (`13/13`). |
| `answer_context_budget_loss` | 0 | `pack_context` preservó toda la evidencia seleccionada. |
| `answer_generation_failure` | 3 | `variance-denominator` (rechaza calcular 4 y 8/3 alegando falta de datos; también falla `oracle`), `color-attributes` (omite definir tono), `zelda-origins` (mezcla tabla `1986/1987` afirmando 1987 en Japón). |
| `oracle_generation_failure` | 1 | `variance-denominator`: falla incluso con inyección directa del pasaje oro. |
| `correct_without_full_evidence` | 5 | `stack-ventilation`, `macro-water`, `beans-quick-method`, `swot-boundaries`, `compendium-gifts`: respuesta correcta apoyada parcial o totalmente en conocimiento paramétrico tras pérdida en recuperación/fusión. |

## Conclusiones y límites

1. **Dónde está el cuello de botella principal del pipeline RAG**: **fusión RRF top-8 (`6/20`)**, no el reranker (`0/20`) ni el presupuesto de contexto (`0/20`). `19/20` casos tenían el pasaje oro en `raw`, pero RRF con `candidate_k=8` fue desplazado por ruido léxico (changelogs de Python 3.15, deuda argentina, capítulos introductorios) antes de que el reranker pudiera verlo.
2. **Dónde falla el modelo aun con evidencia (`3/20`)**: rechazo numérico sobre entradas explícitas de la pregunta (`variance-denominator`, único fallo en `oracle`), omisión parcial (`color-attributes`) y confusión temporal al leer tablas multi-región (`zelda-origins`).
3. **Límites**: estas 22 preguntas quedan retiradas como conjunto reservado tras su primera exposición; son preguntas *source-aware* con dominio provisto explícitamente (no evalúan router ni exactitud poblacional aleatoria, ni prueban ausencia del pretraining). No se modifica prompt, corpus ni pipeline con estos resultados en este sprint.
4. **Tooling y reglas**: el recolector (`pc/rag_holdout.py`) y evaluador (`pc/rag_holdout_eval.py`) ya cubiertos por 97/97 pruebas host funcionaron según diseño; no se requiere nueva skill ni automatización adicional.
