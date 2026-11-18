# PR-05 — P1-02 Adaptive Speculative Decoding (parte 1): instrumentación — diseño para aprobación

Estado: **aprobado por el propietario (tal cual) · 2026-11-17** · Backlog v1.0 (P1-02 §4, PR-05/06)
Desviación menor al implementar: el contador `spec_kept` de D4 se omite — `api_spec_kept` ya cuenta exactamente
los drafts conservados (duplicado en la misma tabla); la tasa sigue calculándose con kept/proposed internamente.
La secuencia del backlog parte este P1 en dos: **PR-05 mide** ("medir antes de adaptar"), **PR-06 adapta** (el
controlador de K). Este documento es sólo la mitad de medir. El motor YA lleva contadores dentro
(`engine_spec.inc`: `cycles`, `proposed`, `kept`, `tokens`, `gpu_v`, `gpu_d`, `wall` desde el último reset, y la
línea `spec_stats` al cierre de cada respuesta) — lo que falta no es medir, es **exponerlo por la única
superficie de observabilidad del proyecto (`/v1/stats`) y completar la distribución que el backlog pide**.

---

## 1. Lo que existe y lo que falta (contra la tabla de métricas del backlog §4.2)

| Métrica del backlog | Hoy | Falta para PR-05 |
|---|---|---|
| Acceptance rate (kept/proposed) | Sumado en `Spec`, impreso en el log (`spec_stats`) | No llega a `/v1/stats`; sin distribución por request |
| Accepted prefix por bloque (j) | Sólo el SUMA (`kept`) — la distribución de j se pierde | Histograma de j por ciclo + muestras en telemetría |
| Draft cost / Verify cost | `gpu_d`/`gpu_v` (segundos GPU, totales desde reset) | Por ciclo y por request en `/v1/stats` |
| Effective tok/s | `api_tokens_per_second` ya lo mide a nivel API (Medido) | Nada — no duplicar |
| p95 inter-token latency | No existe | Latencia por BLOQUE especulativo (`spec_step_seconds`); la inter-token fina por SSE queda fuera (§5) |

## 2. Las decisiones (cada una con su porqué)

| # | Decisión | Motivo |
|---|---|---|
| D1 | **Push, no pull**: los contadores del motor llegan a `/v1/stats` a través de `api_tel` al cierre de cada request, bajo el `tel_lock` que ya existe | Una sola superficie de observabilidad y una sola historia de locks; el hilo del servidor nunca lee `g_spec` directo (otra lectura cross-thread sería el bug que el auditor de integración acaba de cobrarnos en otra forma) |
| D2 | **El reset existente ES el ciclo por request**: `api_chat_end` ya imprime y resetea las figuras del spec tras cada respuesta (chat y jobs de API) — `api_run.inc` lee las figuras justo antes de ese reset y las emite como deltas | Sin contadores nuevos ni doble contabilidad: el mismo window sirve al log de consola y al API |
| D3 | `engine.h` gana **`SpecFigures`** (struct plano por valor: cycles, proposed, kept, gpu_v, gpu_d, wall, y `j_hist[SPEC_KMAX + 1]`) + `spec_figures(SpecFigures*)`; `SPEC_KMAX` sube de `engine_spec.inc` a `engine.h` | Es el contrato del motor (el tope del draft ya se expone vía `spec_kmax`); por valor = el hilo del main captura una foto sin locks propios; el mock de `api_run_test` define el stub igual que ya hace con `engine_spec_step` |
| D4 | **Métricas nuevas en `/v1/stats`** (sólo cuando el request corrió ≥ 1 ciclo especulativo): contadores `spec_cycles`, `spec_proposed`, `spec_kept`; muestras `spec_acceptance_rate` (kept/proposed del request), `spec_accepted_prefix` (un record por cada ciclo del request con su j — la ventana de 512 construye la distribución entre requests), `spec_draft_seconds` y `spec_verify_seconds` (GPU por ciclo del request), `spec_step_seconds` (wall de cada llamada a `engine_spec_step`, Medido en `api_run.inc`) | Son exactamente las filas de la tabla §4.2 que faltaban; medias por ciclo comparan requests de distinta longitud; la distribución de j es la entrada natural del controlador de PR-06 |
| D5 | **`SPEC_KMAX` vive en `engine.h`** y `engine_spec.inc` hereda | El tope del draft es contrato (PR-06 lo hará configurable; PR-05 no lo toca) |
| D6 | `pc/bench.py` sin cambios de código: ya trae los deltas de `/v1/stats` por nombre, así que los contadores nuevos fluyen solos; las muestras (p50/p95) se leen de `/v1/stats` al final de la corrida | El bench ya imprime las figuras; duplicarlas en el reporte sería otro lugar que mantener |
| D7 | openapi: la descripción de `/v1/stats` gana las claves nuevas **en el mismo commit que las emite** (B17) | El contrato es deuda aunque diga "cuando los haya" |

## 3. Cómo fluye (un request con spec activo)

1. `api_run.inc` mide `now()` alrededor de cada llamada a `engine_spec_step` → `telemetry_record("spec_step_seconds", dt)` (por bloque, Medido).
2. Antes del reset (`api_chat_end`), `spec_figures(&f)` da la foto del request: `telemetry_add` de los contadores (deltas) y `telemetry_record` de la tasa y los costes por ciclo, más los j del histograma uno a uno.
3. Sin ciclos especulativos en el request (prompt corto, fallback, spec apagado) → **ninguna clave nueva se emite** (las métricas con nada desde el reset ya se omiten: la regla de `telemetry_json`).

## 4. Criterios de aceptación de PR-05

| # | Criterio | Dónde queda |
|---|---|---|
| 1 | Un request con spec (mock) produce las claves nuevas con los números del mock: cycles/proposed/kept contadores, acceptance_rate = kept/proposed, la distribución de j, step_seconds por bloque | **Verificado en host**: `api_run_test` extiende su mock con `spec_figures` y asserts de las claves en el JSON de `api_tel`; el camino sin spec sigue sin emitirlas |
| 2 | La matemática de agregación (deltas, tasa, coste por ciclo) es portable y testada; el motor sólo cuenta y fotografía | `api_run.inc` + el stub; `engine_spec.inc` queda Compilado |
| 3 | openapi documenta exactamente las claves emitidas | Mismo commit (D7) |
| 4 | Suite 5/5 verde (~435 → ~450 checks); ELF recompilado; `bench.py --selftest` intacto | Cierre del PR |
| 5 | Los números REALES (acceptance, costes GPU, latencia por bloque) en la consola | **Gate de hardware**: el bench del propietario con mtp.idx presente vs ausente (el A/B completo contra decode no especulativo es criterio de PR-06 §4.3; PR-05 sólo deja los números visibles) |

## 5. No-goals de este PR

Controlador adaptativo de K, histéresis y umbrales (PR-06); latencia inter-token fina por eventos SSE (la de
bloque cubre la decisión de PR-06; la fina añadiría ruido de streaming sin cambiar decisiones); cambiar el
formato de `spec_stats` (línea de consola intacta); `spec_theta`/`spec_kmax` lógicas nuevas; el 4B (sin
`GARLIC_SPEC`, igual que hoy); nuevos endpoints.

## 6. Plan de trabajo

1. `chat/engine.h`: `SPEC_KMAX`, `SpecFigures`, `spec_figures()`.
2. `chat/engine_spec.inc`: histograma de j (un `uint32_t` por ciclo) y `spec_figures()` (Compilado).
3. `chat/api_run.inc`: timing por bloque + emisión de las métricas antes del reset (Verificado vía mock).
4. `tests/api_run_test.c`: stub de `spec_figures` + asserts de las claves (camino spec y camino sin spec).
5. openapi + suite + ELF + bench selftest; auditoría cruzada (misma mecánica: API si hay cuota, o paquetes
   directos); arreglos verificados uno a uno; commit y sync.
