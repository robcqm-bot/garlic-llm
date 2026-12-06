# P3-13 — Capas centrales en bucle, F0 en consola sin entrenar

Estado: **F0 implementada** (OK del propietario 2026-12-05), detrás de `GARLIC_EXPERIMENTAL_LOOP`; build `python build_chat.py --experimental LOOP`. Pendiente: medir en consola. Línea nueva de investigación, fuera del backlog v1.1.
Referencia externa: adaptador "Looped-Qwen4-35B-A3B" (repite las capas 12–27 de 40, T=2–3, con conectores entrenados;
benchmarks autoinformados con muestras pequeñas). Aquí solo se toma la idea, no el código ni los pesos.

## Pregunta de F0
¿Repetir un bloque de capas centrales del Qwen3.5-9B **sin entrenar nada** cambia la calidad en tareas verificables?
Lo esperable es que empeore: si empeora, F1 (entrenar conectores, requiere GPU de pago) es la única vía y se decide con
ese dato; si no empeora o mejora en alguna tarea, la línea gana prioridad.

## Diseño (mínimo, detrás de `GARLIC_EXPERIMENTAL_LOOP`, apagado por defecto)
- **Qué se repite**: capas `a..b` del 9B (32 capas, atención completa en 3, 7, …, 31). Propuesta inicial `12..23`
  (12 capas = 3 bloques de 3 DeltaNet + 1 atención, ~37 % del modelo, análogo al 40 % de la referencia).
  Tras la capa `b` en la pasada `p < T`, el flujo residual `x` vuelve a la capa `a` con la pasada `p+1`.
- **Estado por pasada** (sin esto el bucle no es fiel): cada capa en bucle necesita su propio estado por pasada —
  DeltaNet: conv + estado recurrente (`conv_n*12` B + 2 MiB); atención: su caché KV TurboQuant (~8.3 MiB por capa a 8K).
  Por pasada extra: 3×8.3 + 9×2.1 ≈ **44 MiB**; T=3 ≈ **88 MiB**.
- **De dónde sale la memoria**: del bloque `kv_hi` (posiciones 8192–16383, ~96 MiB, ya "prestable"). En modo bucle el
  contexto queda en 8192 (`ctx_limit`). No se toca la memoria de pesos.
- **Por petición**: campo `"loop": {"start": a, "end": b, "passes": T}` (T 1..3) en `/v1/chat/completions`; sin el
  flag compilado → 400. Con bucle: sin decodificación especulativa (el MTP asume el modelo sin bucle) y sin reutilizar
  prefijos (la clave de la caché de prompt incluye la configuración del bucle).
- **Rutas afectadas**: `step()` en `chat/engine.c` y `prefill()` en `chat/engine_prefill.inc` (bucle de capas con salto),
  asignación de estados en el arranque, `api_proto.c` (campo), `api_run.inc` (desactiva spec y caché de prefijo).
  No hay kernels nuevos.

## Evaluación (misma sesión de la app, intercalando T=1/2/3, greedy, seed fija)
- Razonamiento verificable: ~100 preguntas de GSM8K (test, licencia MIT) con respuesta numérica.
- Regresión de comportamiento: holdout RAG `tests/data/rag-heldout-s126.json` (16 + 2 abstenciones + 2 OOD).
- Coste: tok/s y TTFT por T; memoria usada en el arranque.
- Puerta F0 → F1: T=2 o T=3 no peor que T=1 en GSM8K (diferencia dentro del ruido o a favor) y sin caída en RAG/abstención.

## Riesgos
- Cambia el bucle de capas del motor (arquitectura): por eso flag apagado y build experimental aparte.
- Sin entrenamiento, lo más probable es degradación: es el dato que F0 busca, no un fallo.
- Regresión obligatoria antes y después; el build con el flag no se publica como versión normal.
