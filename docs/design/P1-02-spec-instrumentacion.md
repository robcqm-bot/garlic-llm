# PR-05 — P1-02 Adaptive Speculative Decoding (parte 1): instrumentación — diseño para aprobación

Estado: **aprobado por el propietario (tal cual) · 2026-11-17 · corregido tras la auditoría (s005-bis, ver §7)**
Backlog v1.0 (P1-02 §4, PR-05/06)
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
| D4 | **Métricas nuevas en `/v1/stats`** (sólo cuando el request completó ≥ 1 ciclo especulativo): contadores `spec_cycles`, `spec_proposed`, `spec_gpu_verify_ms`, `spec_gpu_draft_ms` (totales entera en ms — la media por ciclo es ms/ciclos sobre cualquier tramo, sin ponderar un request de 1 ciclo igual a uno de 100); muestras `spec_acceptance_rate` (kept/proposed del request), `spec_accepted_prefix` y `spec_step_seconds` (duración de pared de cada ciclo completado, **en orden de ejecución** — el motor lleva anillos de los últimos 512 ciclos, así la ventana del consumidor lee lo que la corrida hizo, no un orden de emisión; hallazgo P1 del auditor: reinsertar un histograma agrupado por buckets reordena los ciclos y distorsiona el p95 cuando el request excede la ventana). `spec_kept` se omite: `api_spec_kept` ya cuenta lo mismo (D4-bis) | Son exactamente las filas de la tabla §4.2 que faltaban; la distribución de j en orden de ejecución es la entrada natural del controlador de PR-06 |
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
| 1 | Un request con spec (mock, internamente consistente: Σ j_seq == kept, j_n == ciclos del anillo) produce las claves nuevas con los números del mock | **Verificado en host**: `api_run_test` alimenta `spec_figures` y afirma las claves, la tasa y la distribución en el JSON de `api_tel` |
| 2 | El caso numérico del auditor: 600 ciclos que conservan 40 drafts tempranos y 560 tardíos (anillo = 512 duds → p95 0), y el mismo multiset con los drafts al final (anillo = 472 duds + 40 → p95 1) | **Verificado en host**: `test_spec_windows` afirma ambos p95 y que el conteo de muestras es 512 por request |
| 3 | Un request SIN spec deja las figuras del head EXACTAMENTE iguales (los contadores y el número de muestras no cambian; las claves persisten de los requests especulativos anteriores) | **Verificado en host**: spec → sin spec → spec, con snapshot del JSON antes/después |
| 4 | openapi documenta exactamente las claves emitidas | Mismo commit (D7) |
| 5 | Suite 5/5 verde (~435 → ~450 checks); ELF recompilado; `bench.py --selftest` intacto | Cierre del PR |
| 6 | Los números REALES (acceptance, costes GPU, latencia por bloque) en la consola | **Gate de hardware**: el bench del propietario con mtp.idx presente vs ausente (el A/B completo contra decode no especulativo es criterio de PR-06 §4.3; PR-05 sólo deja los números visibles). Para p50/p95 por condición: la ventana es de las últimas 512 muestras — generar ≥ 512 muestras dentro de la condición, o contabilizar la mezcla |

## 5. No-goals de este PR

Controlador adaptativo de K, histéresis y umbrales (PR-06); latencia inter-token fina por eventos SSE (**queda
pendiente y anotada: PR-05 mide la duración de cada bloque especulativo**, que es lo que la decisión de PR-06
necesita; la fina por SSE añadiría ruido de streaming sin cambiar decisiones); cambiar el formato de
`spec_stats` (línea de consola intacta); `spec_theta`/`spec_kmax` lógicas nuevas; el 4B (sin `GARLIC_SPEC`,
igual que hoy); nuevos endpoints.

## 7. Correcciones de la auditoría (s005-bis, 2026-11-17)

La auditoría externa (pasada directa) devolvió 2 P1 + 5 P2/P3 sobre este diseño; todos verificados contra el
código, todos reales, todos corregidos:
- **P1** el histograma perdía el orden de los ciclos (la emisión agrupada por buckets reordena la ventana cuando
  el request la excede) → anillos por ciclo en orden de ejecución dentro del motor (j y wall-ms), que es quien
  tiene el TSC; el caso numérico del auditor quedó como test (`test_spec_windows`).
- **P1** los costes GPU publicaban media-por-request como muestra única (ponderación ambigua) → totales en ms
  como contadores (`spec_gpu_verify_ms`/`spec_gpu_draft_ms`): la media por ciclo es Σms/Σciclos sobre cualquier
  tramo.
- **P2** `spec_kept` contradictorio entre D4 y la implementación → unificado en `api_spec_kept` (D4-bis).
- **P2** "sin spec no emite" era el criterio equivocado → el criterio es que contadores y muestras permanezcan
  IGUALES (criterio 3, test con snapshot).
- **P2** el timing lateral en `api_run.inc` cronometraba también los pasos de fallback del head (no especulativos)
  → eliminado: la duración por ciclo la mide el motor en su TSC, sólo de ciclos completados.
- **P2** la ventana de 512 mezcla condiciones si no se dimensión → anotado en el criterio 6 (Gate) y en el
  checklist de hardware.
- **P3** la reserva del histograma descrita de dos maneras → un anillo por ciclo, una sola descripción (§2/D4).

## 6. Plan de trabajo

1. `chat/engine.h`: `SPEC_KMAX`, `SpecFigures`, `spec_figures()`.
2. `chat/engine_spec.inc`: histograma de j (un `uint32_t` por ciclo) y `spec_figures()` (Compilado).
3. `chat/api_run.inc`: timing por bloque + emisión de las métricas antes del reset (Verificado vía mock).
4. `tests/api_run_test.c`: stub de `spec_figures` + asserts de las claves (camino spec y camino sin spec).
5. openapi + suite + ELF + bench selftest; auditoría cruzada (misma mecánica: API si hay cuota, o paquetes
   directos); arreglos verificados uno a uno; commit y sync.
