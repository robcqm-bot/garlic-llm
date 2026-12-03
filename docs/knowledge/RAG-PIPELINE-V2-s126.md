# Endurecimiento del pipeline RAG v2 y validación ciega en PS4 `1.77` (`s126`)

Fecha local: 2026-12-03 · Base `544364d`, consola `1.77` (`Qwen3.5-9B`, sin LoRA, `fixed`).
Recibo verificable: [native9b-holdout-s126.json](../validation/native9b-holdout-s126.json).

## 1. Diagnóstico previo (`Medido (s090 PS4)`)

Análisis de las 22 corridas RAG de `build/hardware-s090/gpu-heldout/calls/` (`Qwen3.5-9B`, `1.60`, `fixed`):

| Etapa | Llamadas | Mediana wall | Suma wall | Mediana prompt tokens | Mediana completion tokens | Mediana payload |
|---|---:|---:|---:|---:|---:|---:|
| `expansion` | 22 | **3.78 s** | 87.1 s | 114 | 78 | 444 B |
| `rerank` | 22 | **40.02 s** | 898.1 s | **2,892** | **9** | 11,498 B *(13,187.5 B en `benchmark_compact_rerank`)* |
| `answer` (`rag`) | 22 | **16.28 s** | 376.8 s | 891 | 166 | 3,670 B |

1. **No eliminar la expansión GPU**: solo cuesta `3.78 s` de mediana (~6.4% del total), pero sin ella BM25 con la pregunta original en español (`q0`) solo recuperó `11/20` pasajes oro en `s090` frente a `19/20` con expansión bilingüe + fusión léxica `s095`.
2. **El costo de GPU estaba en el `rerank`**: consumía `40.02 s` de mediana (~65% del total) por prefillar ~2,892 tokens de 8 pasajes completos para emitir ~9 tokens.
3. **Fallos de respuesta de `s090`**: `variance-denominator` (ya resuelto en `s094` vía `tool:calculator`), `color-attributes` (omitió definir *tono* antes del `?` bajo límite de `180` palabras) y `zelda-origins` (mezcló filas vecinas de tabla).

## 2. Cambios implementados (`s126`)

1. **Rerank compacto centrado en consulta (`--compact-rerank`)** en [pc/rag_fusion_diag.py](../../pc/rag_fusion_diag.py) y [pc/rag_assistant.py](../../pc/rag_assistant.py):
   - `extract_rerank_snippet(text, queries, max_chars=520)` selecciona la ventana de `520` caracteres con mayor coincidencia de tokens normalizados (reparando *kerning* PDF al puntuar y conservando tildes originales).
   - `pack_context` sigue pasando al modelo de respuesta los pasajes **íntegros** seleccionados.
2. **Endurecimiento de `ANSWER_SYSTEM`** en [pc/rag_assistant.py](../../pc/rag_assistant.py):
   - Cubrir todas las partes e incisos (incluidas cláusulas previas al `?`), tope elevado a `260` palabras, usar explícitamente los datos numéricos entregados en la pregunta junto con las fórmulas de los documentos, y no mezclar filas/encabezados vecinos en listas o tablas.
3. **Campaña v2 para PS4 `1.77`** en [pc/rag_holdout.py](../../pc/rag_holdout.py):
   - Añade `--expected-version`, `--lexical-fusion`, `--compact-rerank`, `--auto-route`, `--firewall-policy` y `--principal` (cuando `auto_route=True`, pasa `domain=None` al brazo `rag`).
4. **Nuevo conjunto reservado disyunto** [tests/data/rag-heldout-s126.json](../../tests/data/rag-heldout-s126.json):
   - `20` casos inéditos (`16` verificables en `16` dominios + `2` controles de abstención + `2` OOD), `0` solapamiento con los `121` IDs y `51` `gold_keys` de `s090`–`s095`.

## 3. Comparación en hardware real: `s090` (v1) vs `s126` (v2, `Medido (PS4 1.77)`)

Corrida ciega completa sobre `192.168.137.2:8080` (`API 1.77`, `Qwen3.5-9B`, `LoRA = null`, `fixed`, `boot_tsc = 4882764867116` constante en las **90 solicitudes GPU**: `15` expansiones, `15` reranks compactos, `60` respuestas; `60/60 stop`, `restoration: verified`, corpus `s083-knowledge-v3.sqlite` WAL `0` B y `artifact.zim` sin cambios):

| Métrica | `s090` (v1, PS4 `1.60`) | `s126` (v2, PS4 `1.77`, conjunto inédito) | Cambio |
|---|---:|---:|---|
| Exactitud `rag` (verificables) | 15 / 20 (75.0%) | **15 / 16 (93.75%)** | +18.75 pp |
| `rag` con soporte completo (`grounded_correct`) | 10 / 20 (50.0%) | **13 / 16 (81.25%)** *(14/16 con evidencia completa en respuesta; 1 cita secundaria `[S2]` no soportada en `complete-protein-soy`)* | +31.25 pp |
| `base` estricto (sin citas fabricadas) / solo contenido | 9 / 20 | **3 / 16** estricto (`8 / 16` por contenido; `9` casos fabricaron `[S*]`) | `rag` logra **+12 mejoras pareadas, 0 regresiones** |
| Controles sin datos / OOD | 2 / 2 (`base` y `rag`) | **4 / 4** (`base`, `rag`, `oracle`) | Router saltó RAG en `4/4` controles |
| `oracle` (diagnóstico) | 19 / 20 (95.0%) | 15 / 16 (93.75%) | Único fallo `oracle`: `hammurabi-social-classes` (pronombre `"este último"` ambiguo) |
| Pérdidas en fusión (`fusion_pool_loss`) | **6 / 20** | **0 / 16** | Eliminado (`0` pérdidas cuando el router apunta al corpus) |
| Pérdidas en `compact_rerank` | 0 / 20 | **0 / 16** (`14/14` casos recuperados conservados) | Paridad `100%` en selección |
| Fallos de respuesta con evidencia entregada | **3 / 20** | **0 / 14** *(facts 100% cubiertos; 1 cita secundaria `[S2]` irrelevante)* | Resueltas subpartes, fórmulas con datos propios y listas |
| Mediana **rerank GPU** | **40.02 s** (`2,892` ptok) | **17.515 s** (`1,278` ptok, `5,469 B`) | **-56.2%** (`22.5 s` ahorrados; predicción `Calculado`: `17.4 s`) |
| Mediana **RAG global** (todos los casos) | **59.273 s** (`sum = 1382.5 s`) | **44.906 s** (`sum = 753.8 s`; `48.52 s` con búsqueda, `9.44 s` saltados por router) | **-24.2%** mediana / **-45.5%** tiempo total en 20 casos |

## 4. Hallazgos honestos y límites residuales (`Medido`)

1. **Dos desvíos del router determinista (`retrieval_pool_miss`)**:
   - `hammurabi-social-classes`: `"Código"` activó la regla de `programming` en lugar de `history` (falló en los 3 brazos; `oracle` falló por ambigüedad pronominal `"este último"`).
   - `molecular-empirical-formula`: `rag_router.py` lo envió a `base_fallback` (`needs_rag = False`), aunque respondió bien (`C6H12O6`) sin citas fabricadas (`correct_without_full_evidence`).
2. **Cita secundaria no soportada (`complete-protein-soy`)**: `[S1]` contiene y respalda los 3 hechos (`100%`), pero el modelo añadió `[S2]` tras un inciso sobre cereales apuntando a un fragmento no relacionado (`Kf44b689a8558df24`). El evaluador lo descontó estrictamente de `grounded_correct` (`13/16` en lugar de `14/16`).
3. **Suite host**: `python tests/run.py --build-dir build/hardware-s126/host-suite-final` → **`107/107 tests passed`**, más `--selftest` PASS en `rag_fusion_diag.py`, `rag_router.py` y `rag_tools.py`.
