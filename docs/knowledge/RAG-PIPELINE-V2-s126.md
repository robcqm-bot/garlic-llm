# Endurecimiento del pipeline RAG v2 y conjunto reservado `s126`

Fecha local: 2026-12-03 · Continuación sobre `main` (`c4dc3df`), consola objetivo `1.77`.

## 1. Diagnóstico por etapa sobre trazas reales (`Medido (s090 PS4)`)

Análisis de las 22 corridas RAG de `build/hardware-s090/gpu-heldout/calls/` (`Qwen3.5-9B`, `1.60`, `fixed`):

| Etapa | Llamadas | Mediana wall | Suma wall | Mediana prompt tokens | Mediana completion tokens | Mediana payload |
|---|---:|---:|---:|---:|---:|---:|
| `expansion` | 22 | **3.78 s** | 87.1 s | 114 | 78 | 444 B |
| `rerank` | 22 | **40.02 s** | 898.1 s | **2,892** | **9** | 11,498 B *(13,187.5 B en `benchmark_compact_rerank`)* |
| `answer` (`rag`) | 22 | **16.28 s** | 376.8 s | 891 | 166 | 3,670 B |

Hallazgos medidos que guiaron los cambios de `s126`:

1. **No eliminar la expansión GPU**: solo cuesta **3.78 s** de mediana (~6.4% del total), pero sin ella BM25 con la pregunta original en español (`q0`) solo recuperó `11/20` pasajes oro en `s090` (`7/20` en top-4) frente a `19/20` con expansión bilingüe + fusión léxica `s095`.
2. **El costo de GPU está en el `rerank`**: consume **40.02 s** de mediana (~65% del total) porque prefilla ~2,892 tokens de 8 pasajes completos solo para emitir ~9 tokens de selección.
3. **Los 3 fallos de generación de `s090`**:
   - `variance-denominator`: ya resuelto en vivo en `s094` vía `tool:calculator` bajo firewall *fail-closed* ([RAG-LIVE-s094.md](RAG-LIVE-s094.md)); además el prompt de respuesta no instruía usar datos entregados por el usuario en la pregunta.
   - `color-attributes`: omitió definir *tono* (cláusula previa al signo `?`) bajo el tope de `180` palabras.
   - `zelda-origins`: mezcló fechas de filas vecinas de una tabla (`1986` / `1987`).

## 2. Cambios implementados (`s126`)

1. **Rerank compacto centrado en consulta (`--compact-rerank`)** en [pc/rag_fusion_diag.py](../../pc/rag_fusion_diag.py) y [pc/rag_assistant.py](../../pc/rag_assistant.py):
   - `extract_rerank_snippet(text, queries, max_chars=520)` selecciona la ventana de `520` caracteres con mayor coincidencia de tokens normalizados (reparando *kerning* PDF al puntuar, conservando tildes originales en el texto mostrado al modelo).
   - El prompt de respuesta (`pack_context`) sigue recibiendo los pasajes **íntegros** seleccionados.
2. **Endurecimiento de `ANSWER_SYSTEM`** en [pc/rag_assistant.py](../../pc/rag_assistant.py):
   - Exige responder todas las partes e incisos (incluidas definiciones/comparaciones previas al `?`), eleva el tope a `260` palabras, exige usar los datos numéricos entregados en la propia pregunta junto con las fórmulas de los documentos, y prohíbe mezclar filas/encabezados vecinos en listas o tablas. Conserva intactas las reglas de datos no confiables, citas `[S*]` y marca histórica.
3. **Campaña v2 para PS4 `1.77`** en [pc/rag_holdout.py](../../pc/rag_holdout.py):
   - Añade `--expected-version`, `--lexical-fusion`, `--compact-rerank`, `--auto-route`, `--firewall-policy` y `--principal` (con defaults compatibles hacia atrás).
   - Cuando `auto_route=True`, pasa `domain=None` en el brazo `rag` para activar `route_query()` sin alterar el brazo de control `base`.
4. **Nuevo conjunto reservado disyunto** [tests/data/rag-heldout-s126.json](../../tests/data/rag-heldout-s126.json):
   - `20` casos inéditos (`16` verificables en `16` dominios del corpus congelado + `2` controles de abstención + `2` controles fuera de dominio), `0` solapamiento con los `121` IDs y `51` `gold_keys` de `s090`–`s095`.

## 3. Evidencia separada

### `Medido (host)`
- **Benchmark `compact_rerank` (`max_chars=520`) sobre los 22 registros de `s090`** (`pc/rag_fusion_diag.py --compact-rerank-bench`):
  - Bytes originales: mediana `13,187.5 B`, suma `258,879 B`.
  - Bytes compactos: mediana `5,724.5 B`, suma `122,282 B` (**`-52.76%`**, razón de mediana **`0.4341x`**).
  - Retención de términos de consulta en los `21` pasajes oro: **`250 / 270` (`92.59%`)**.
- **Fusión léxica**: replay `s090` `19/20` (`0` regresiones); `s093` SQLite `16/16`.
- **Preflight del dataset `s126` (`tests/data/rag-heldout-s126.json`) sin iterar ni sobreajustar sobre él**:
  - `rag_holdout.validate_dataset()`: **PASS** (`20` casos, `16` `gold_keys`, `index_sha256=79bf8089...`, `zim_sha256=5601ff9a...`, WAL `0` bytes).
  - Router determinista (`pc/rag_router.py`): `16/20` exacto, **`4/4` controles sin RAG**. Desvíos honestos observados: `hammurabi-social-classes` → `programming` (por `"código"`), `molecular-empirical-formula` → `base_fallback` (`needs_rag=False`).
  - BM25 con solo `q0` (sin expansión GPU): `9/16` en top-8 con dominio explícito (`8/16` con dominio ruteado), confirmando la necesidad de mantener la expansión bilingüe GPU.
- **Suite host completa**: `python tests/run.py --build-dir build/hardware-s126/host-suite-final` → **`107/107 tests passed`** (`10` en `rag_assistant_test.py`, `7` en `rag_holdout_test.py`) + `--selftest` PASS en `rag_fusion_diag.py`, `rag_router.py` y `rag_tools.py`.

### `Medido (PS4 1.77 preflight)`
- Consola `192.168.137.2:8080` verificada en `1.77`, `Qwen3.5-9B`, `lora.active=None`, `effective_profile_sha256=19aee42c...`.
- `rag_holdout.py --expected-version 1.77 --lexical-fusion --compact-rerank --auto-route` completó preflight, `simple-vs-compound-interest base stop` (`0001.json`) y `expansion` (`0002.json`), y abortó en la llamada 3 (`rerank`) con `HTTP 503 busy` por cliente concurrente local ajeno (`run_mswe_garlic.py`, PID 5884/12580).
- Limpieza verificada: `kiwix-serve.exe` detenido, `/data/garlic_bench_mode.txt` restaurado (`restoration: "verified"`), traza archivada en `build/hardware-s126/aborted-503-concurrent-client/`.

### `Calculado`
- Latencia estimada de rerank en PS4 con `--compact-rerank`: `40.02 s * 0.4341 ≈ 17.4 s` (~22.6 s menos por consulta RAG).

### `Pendiente (PS4 1.77 exclusiva y libre)`
Ejecutar cuando ningún otro cliente esté enviando peticiones a `192.168.137.2:8080`:

```powershell
# 1. En una terminal aparte, levantar Kiwix offline en loopback:
& 'E:\GarlicKnowledge\tools\kiwix-tools-3.8.1\kiwix-serve.exe' --address 127.0.0.1 --port 18080 'E:\GarlicKnowledge\sources\wikipedia-es-offline-202610\artifact.zim'

# 2. En la copia de trabajo, correr campaña ciega RAG v2:
Set-Location 'G:\Dev\Projects\GarlicLLM\garlic-llm'
python pc/rag_holdout.py `
  --index E:/GarlicKnowledge/experiments/s083-knowledge-v3.sqlite `
  --zim E:/GarlicKnowledge/sources/wikipedia-es-offline-202610/artifact.zim `
  --dataset tests/data/rag-heldout-s126.json `
  --kiwix-config build/hardware-s090/kiwix-config.json `
  --native-receipt docs/validation/native9b-boot-s089.json `
  --key-file build/hardware-s057/api-key.txt `
  --out build/hardware-s126/gpu-heldout `
  --expected-version 1.77 `
  --lexical-fusion `
  --compact-rerank `
  --auto-route
```

Al finalizar, cerrar `kiwix-serve.exe` y apagar el servidor FTP de GoldHEN en la consola.
