# PR-04 — P1-01 LoRA parte 2: activación atómica, refcount, descarga y kernel del delta — diseño para aprobación

Estado: **aprobado por el propietario (tal cual, con D9 incluido) · 2026-11-17** · Backlog v1.0 (P1-01 §3, PR-04)
Continúa `P1-01-lora-hot-swap.md` (PR-03, implementado y auditado en s003): lo que allí quedó "En PR-04" es
este documento. Criterios del backlog: activación atómica en frontera de generación, refcount con descarga
diferida, 100 ciclos sin crecimiento, fallback al base, y el kernel que aplica el delta en el camino de mat-vec.

---

## 1. Las decisiones (cada una con su porqué)

| # | Decisión | Motivo |
|---|---|---|
| D1 | **Un adaptador activo global en v1**; sin aislamiento por usuario y sin fingirlo | El backlog §3.1 lo permite explícitamente ("v1 puede permitir un adaptador activo global… no debe fingir aislamiento si los buffers son compartidos"); los buffers del motor (`x`, `xn`, `attn`…) son únicos |
| D2 | **La activación es publicar un puntero + su plan, y solo ocurre en frontera de generación** (entre `engine_run`s, nunca dentro) | Es la definición de "atómico" de este motor: un solo puntero leído por el loop de decode; una generación en curso no puede ver dos adaptadores |
| D3 | **Refcount por generación**: comenzar una generación retiene el activo (`refs++`); terminarla libera (`refs--`). `deactivate` solo marca `retiring`; la memoria se devuelve cuando `refs == 0` | Criterio backlog §3.1 "descarga diferida": nunca invalidar pesos que una inferencia activa está leyendo |
| D4 | **Arena de LoRA con free-list** (reservada del Garlic una vez al arranque; staging/unload recicla bloques con coalescencia) | El `engine_alloc` del motor es un bump sin free; el criterio §3.4 de 100 ciclos **sin crecimiento monotónico** exige reutilizar. La arena es C portable, testeada en host |
| D5 | **El delta lee x en fp32** (`xn`, `attn`, `hmlp`, `pf_h` — los buffers previos a la cuantización) y **A/B en fp16 del staging**, acumulando fp32 en la salida `y` | El camino q4s cuantiza x a int8 solo dentro de `swar_mm` (`k_qx8` → `x8`/`dx8`); el fp32 ya está en Garlic. Más simple y exacto que de-cuantizar int8 en el kernel |
| D6 | **Dos kernels GPU nuevos** (`lora_mv` decode 1 fila, `lora_mvr` prefill por lotes hasta PF_ROWS filas), y **un kernel de referencia CPU portable** (`lora_delta_ref`) que fija la semántica en los tests | El núcleo portable + carcasa consola: la matemática se pina en host; el kernel GPU la refleja (compilado en kernels.bin, **Gate en hardware**) |
| D7 | **Plan de delta construido al activar** (`lora_plan_build`): por capa y matriz, punteros A/B ya dentro del `.bin` del staging, cotas de fila contra los tensores reales del motor | Cierra el "PR-04 binds them to the engine's real tensors" que `lora.h` dejó abierto (wqkv/w_in solo iban "por estructura" en PR-03) |
| D8 | **Fallback por construcción**: toda la validación (manifest, huella, hash, plan, memoria) es **pre-publicación**; si falla, el activo anterior queda intacto y el motor sigue en base | Criterio backlog §3.1 "un fallo no debe dejar el motor parcialmente actualizado": con publicación de puntero no existe estado intermedio |
| D9 | **API de control**: `GET /v1/lora` (estado del registro), `POST /v1/lora/activate {name}`, `POST /v1/lora/deactivate` — misma autenticación que el resto; el efecto de activate es **en la siguiente frontera** | El hot-swap exige un disparador en runtime (los archivos en /data hoy solo se leen al arranque, `main.c`); openapi documenta solo lo que el código emite (lección B17) |
| D10 | Telemetría que el código **emite ya**: `lora_activated`, `lora_retired`, `lora_freed` en `/v1/stats`; el nombre del activo en `GET /v1/lora`. p50/p95 de carga/activación y tok/s con/sin LoRA: **Gate de hardware** | Sin un reloj Medido en consola, promedios en el host no son evidencia; nada se documenta que no se emita (B17) |

## 2. Ciclo de vida y frontera

Estados del registry (`lora.h`): `absent → loading → ready → **active** → **retiring** → absent` (`failed` como hoy).
Dos estados nuevos y dos campos por entrada (`refs`, y el plan cacheado).

La frontera en `api_run.inc` (el sitio exacto de hoy: cada request entra por `engine_reset` + prefill y sale tras
su loop de decode):

1. `lora_generation_begin(&lora_reg)` → publica en el `Engine` el activo retiene (`eng.lora_plan`, `refs++`).
2. La generación corre entera con ese plan (decode y prefill por lotes leen el mismo puntero).
3. `lora_generation_end(&lora_reg)` → `refs--`; si era `retiring` y llegó a 0, la arena recibe el bloque y la
   entrada pasa a `absent`.

`activate` en runtime (hilo de control): valida y hace staging **antes** de publicar; si el staging falla, el
activo actual no se toca (D8). No hay cancelación de una carga en v1: el staging es síncrono y acotado
(memcpy de ≤ 64 MiB), no-goal documentado.

## 3. La arena (el requisito escondido de los 100 ciclos)

`LoraArena`: base + tamaño fijos (el presupuesto LoRA de `main.c`, hoy `LORA_BUDGET`, reservado **una vez** de
`engine_alloc` al arranque), free-list de bloques de 256 B con coalescencia de vecinos, `first-fit`, y
`high_water` expuesto. La API actual del registry crece un `free_fn` opcional: sin él, `deactivate` se niega con
motivo ("no allocator to free") en vez de fugar en silencio. Test de host: 100 ciclos stage→activate→retire→free
con high-water plano y sin corrupción de vecinos (patrones de bytes en cada bloque).

## 4. El plan y el kernel del delta

**Plan** (`LoraPlan`, cacheado por entrada): por cada capa `i` y clase de matriz (`wgu`, `wdown`, `wo`, `wout`,
`wqkv`, `w_in`), puntero al bloque `(A fp16 rank×d_in, B fp16 d_out×rank)` de esa capa dentro del `mem` del
staging, o NULL (capa sin bloque → esa capa queda en base). `lora_plan_build` recibe una vista plana de los
tensores del motor (dims por matriz, `layer_base`, `full_mask` — la llena `main.c` desde el `Engine`; nada de
`engine.h` dentro de `lora.h`) y verifica por finito lo que PR-03 dejó por estructura: filas de wqkv contra
`n_heads·head_dim + 2·n_kv·head_dim + gate`, w_in contra el in_proj de DeltaNet, y que la unión de filas de los
targets de una matriz no se pise ni deje huecos no intencionados.

**Kernel de referencia CPU** (`lora_delta_ref`, en `lora.c`): `y[i] += Σ_r B[i][r]·(Σ_c A[r][c]·x[c])` con
acumulación fp32 y A/B leídas como fp16→fp32; los conjuntos fusionados por su B **block-diagonal** (el hallazgo
de la auditoría de s003: cada miembro solo toca sus filas). Es lo que los tests pinan y lo que el kernel GPU
debe reproducir dentro de tolerancia (el orden de suma difiere; la igualdad bit a bit no es el criterio).

**Kernels GPU** (nuevo `shaders/lora.h`, incluido por `chat_lab.cl`; `export_kernels_9b.py` regenera
`kernels.bin` con el zig del toolchain): un workgroup por matriz adaptada — los `rank` dots de A·x en memoria
local, luego cada hilo acumula sus filas de B en `y`. Decode: 1 fila; prefill por lotes: hasta PF_ROWS.
`engine.c` despacha solo donde el plan tiene bloque; **sin plan el coste es una comparación de puntero por
capa** (Hipótesis: ruido; el coste real con LoRA activo es Objetivo ≤ 10 % de regresión en decode, criterio
§3.4 del backlog — **Gate en hardware** con el bench del propietario).

## 5. Criterios de aceptación de PR-04

| # | Criterio (backlog §3.4/§3.5) | Dónde queda |
|---|---|---|
| 1 | 100 ciclos carga/activación/descarga sin crash, corrupción ni crecimiento | **Verificado en host**: test de la arena + ciclo completo (high-water plano) |
| 2 | El cambio solo en frontera; la generación en curso mantiene su adaptador | **Verificado en host**: gen en curso con A mientras `activate B`; el delta de la gen sigue siendo A; la siguiente generación usa B |
| 3 | Rechazo (hash/arquitectura/base) antes de tocar el activo | Ya en PR-03; test nuevo: `activate` fallido deja `active` y `refs` intactos |
| 4 | Descarga pedida durante generación activa → liberación diferida | **Verificado en host**: `deactivate` con `refs > 0` → `retiring`, memoria viva; al cerrar la gen se libera |
| 5 | Dos sesiones que alternan adaptadores sin contaminación | v1 global (D1): la alternancia está serializada por frontera — test de la secuencia A→B→A por frontera |
| 6 | Registro de p50/p95, pico y retenida de memoria, tok/s ± LoRA | Contadores que se emiten (D10) + **Gate de hardware** (bench del propietario, §C.2 de continuidad) |
| 7 | Suite verde: `tests/run.py` 5/5 con los checks nuevos (~329 → ~430), `import_lora.py --selftest` PASS, `build_chat.py` verde (PKG) | Cierre del PR |

## 6. No-goals de este PR

Aislamiento por sesión/usuario (llega con P2-06), varios adaptadores activos o merge de pesos, entrenamiento,
UI en consola, cancelación de staging en curso, métricas p50/p95 en `/v1/stats` (Gate de hardware primero,
y entonces se documentan en openapi en el mismo commit que las emita), y cualquier endpoint que escriba en
/data (instalar un adaptador sigue siendo copiar los dos archivos, como la clave de API).

## 7. Plan de trabajo (orden de implementación)

1. `chat/lora.h/.c` parte 2: arena, estados/refs, `lora_plan_build` + vista plana, `lora_delta_ref`.
2. `tests/lora_test.c`: +~100 checks (arena y 100 ciclos; refcount/frontera; fallback; plan y cotas;
   referencia del delta con block-diagonal; alternancia A→B→A).
3. `chat/main.c`: arena sobre `engine_alloc(LORA_BUDGET)` al arranque, `free_fn`, vista de tensores, endpoints.
4. `chat/api.c`: dispatch de `GET /v1/lora` y los dos POST (auth existente); `openapi.json` solo con lo emitido.
5. `shaders/lora.h` + `engine.c`: kernels y despacho en `step()` y en el prefill por lotes; regenerar kernels.bin.
6. Suite verde + PKG; auditoría cruzada (a quien el propietario elija; arreglo vigente: `gpt-6-luna` hasta
   agotar); arreglos verificados uno a uno; commit y sync.

## 8. Perfil de producción 1.48 — IMPLEMENTADO Y COMPILADO EN HOST, hardware pendiente (2026-11-22)

Lo que sigue reconcilia este diseño con lo que el código emite en s058. Historia intacta: el presupuesto
64 MiB (4B) sigue **Calculado** y el opt-in 1.47 **Medido**; ninguno se presenta como producción actual.

**Perfiles.** `LORA_DEFAULT_MIB`: 16 MiB en 9B, 64 MiB en 4B (4B sin medir). El arranque acepta override de
`/data/garlic_lora_arena_mib.txt`: 0/16/32/64 con blancos ASCII; inválido/ilegible **deshabilita LoRA**
(nunca pide un pool mayor); `0` conserva la base de la app (sin arena). `policy_budget` es lo solicitado y
`budget` la capacidad efectiva (`0` si la reserva falla) — ambos en `GET /v1/lora` con `used` y
`arena_high_water`. El marcador de byte exacto `1` (`garlic_lora_validate.txt`) sigue siendo el probe opt-in
de 16 MiB; la producción no lo necesita.

**Frontera.** Cada generación captura el plan con refcount y reset recurrente al generar; una base posterior
vuelve al modo de decodificación configurado (no registro). Con LoRA activo la API fuerza NORMAL K0: fixed/adaptive se rechazan
(503 `lora_spec_unvalidated`) antes de tocar el chat. UI y LoRA×MTP sin validar.

**Contadores.** `api_lora_decode_dispatches`/`api_lora_prefill_dispatches` cuentan **llamadas planificadas**
de kernels de fila única (`lora_mv`) vs multirrow (`lora_mvr`): NO GPU completada ni equivalencia perfecta
con fases semánticas (un prefill de cola de 1 token usa fila única). Parada natural y restauración real
requieren el Gate en PS4: no medidas hoy. La voz de modelos residentes no prueba voz activa ni estabilidad
100 ciclos, calidad ni rendimiento. El PKG 1.48 local tiene su hash en
`docs/validation/lora-production-1.48-host.json`: **no instalado
aún**; la cuarentena CLOSE/INSTALL/LAUNCH/CLEAN queda intacta.

**Checklist del próximo Gate (hardware, manual del propietario):** instalar el PKG; verificar el hash del
paquete instalado y SFO/OpenAPI en 1.48; API idle; marcador del probe ausente; `budget`/`policy_budget`
16 MiB y `used` 0; ciclo base→adapter→base sin especulación; cleanup verificado.
