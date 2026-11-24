# todo+s060.md — continuidad autoritativa (Wave 1 cerrada; Wave 2 P1-03 PR-07a1.2b + PR-07a3)
2026-11-22 America/Hermosillo. Sucede s059. Privado. **EN CURSO**.
Objetivo completo intacto: completar Garlic LLM según backlog/Gates o agotar cuota real ZCode Starter.
GLM-5.3-Flash Starter (`-Plan start`) implementa y corrige; Antigravity instruye, verifica, prueba e integra.
Sin error `1005` (`QUOTA`) ni `3012` (`BLOCKED`) observado; sin degradación silenciosa ni avance sin Gates.

## C. Completado y verificado en Wave 1 (commits locales en `main`)
- `d31414f` — `lora: add bounded 100-cycle reuse driver with strict arena checks` (`pc/validate_lora_generation.py`, `tests/validate_lora_generation_test.py`, `docs/LORA-REUSE-DRIVER.md`):
  - Reap y verificación de `fix-a` (63 PASS) + implementación/verificación de `fix-b` (`--cycles 1..100`, igualdad exacta `hw == baseline` en primera activación, forma exacta de entrada activa con `type(...) is int` rechazando bools en `refs`/`reserved`, checkpoint completo en GET final antes de `complete=true`, `403` checkpoints para 100 ciclos, `memory_evidence.state` honesto). 69 tests PASS en host.
- `9263438` — `kvcache: add 382B block header codec and level-2 prefix identity` (`PR-07a1.2a`: `chat/kvcache.h`, `chat/kvcache.c`, `tests/kvcache_test.c`):
  - Layout little-endian byte-exacto de 382 bytes (`KvBlockHeader`, `header_sha256` sobre `[0,350)`), aritmética `u64` para span `[0, UINT32_MAX]`, validaciones fail-closed (`flags==0`, `theta_canonical`, `full_mask`, bounds) y `kv_prefix_id` streaming sin malloc (`§3` nivel 2).
  - Vectores independientes Python (`build/hardware-s060/kv-a12a/gen_header_vectors.py`) cotejados byte-a-byte (`382 B` header + `32 B` root + `32 B` child), compilación `zig cc -std=c99 -Wall -Wextra -Werror` con 0 warnings y **`844 checks, 0 failed`** (`686 + 158`).
- `b0791f3` — `lora: sync reuse driver on /health idle boundary for 1.49` (`pc/validate_lora_generation.py`, `tests/validate_lora_generation_test.py`, `docs/LORA-REUSE-DRIVER.md`):
  - `wait_until_idle` acotado (`IDLE_WAIT_SECONDS=5.0`, `IDLE_POLL_SECONDS=0.05`, solo GET `/health`, nunca reintenta POSTs fallidos) en 5 fronteras tras POSTs y entrada a limpieza, más `idle_wait_polls` y 3 unit tests nuevos.
  - Verificación en host: **`72/72 tests PASS`** (`10.107 s`); `tests/run.py` desde raíz de `garlic-llm`: **`32/33 PASS`** (único fallo ambiental: `Permission denied` al escribir `build/api_run_test.exe`; misma fuente compilada por Antigravity a `build/hardware-s060/api_run_test_verify.exe`: **`1030 checks, 0 failed`**).

## D. Hallazgo real en hardware PS4 1.49, recuperación y Gates abiertos
- **Corrida hardware `reuse_100_attempt1` (`build/hardware-s060/reuse-100-149.json`)**:
  - Sobre paquete `1.49` (`SHA256 306fd694...812e20`) completó ciclo 1 `base_before`, activación `chart-qa-real`, negativa `503 lora_spec_unvalidated` y fase `adapter` (`32` prefill / `16` decode dispatches); luego `POST /v1/lora/deactivate` falló con `HTTP 503 busy` y `finally` difirió limpieza (`complete=false`).
  - **Causa raíz confirmada en fuente** (`chat/api_run.inc:397`, `chat/main.c:78-83,1991-2008`, `chat/api.c:186`): el servidor envía `HTTP/1.1 200 OK` (`Content-Length`) antes de dos llamadas síncronas `say()`/`fsync(LOG_FILE)` y antes de que `api_done()` limpie `busy=0`. Queda en cola para fix C en futuras builds `1.50+` (prohibido mutar `1.49` en consola sin instalación manual).
- **Recuperación limpia de consola (`build/hardware-s060/recovery-post-busy.json`)**:
  - Antes de desconectarse la consola: `POST /v1/lora/deactivate` OK, `/v1/lora` verificado limpio (`active=null`, `used=0`, `entries=[]`, `16 MiB`), `/data/chart-qa-real.lora.bin`, `.json` y `/data/garlic_bench_mode.txt` verificados byte-a-byte y borrados por FTP, `/health` en `idle`.
- **Precheck para `v2` (`192.168.137.2:8080/2121`)**: `TimeoutError` / `WinError 10061` (PS4 apagada/reposo). **`100ciclosPS4` permanece `PENDING`** hasta que la consola vuelva a estar en línea (driver `v2` `b0791f3` listo; no bloquear el resto del backlog).
- **Gates abiertos sin cambio**: `100ciclosPS4`, calidad held-out (incompatibilidad tarea `chartQA` vs texto), `LoRA x MTP`, UI/voz con LoRA, performance, perfil `4B 64 MiB`, durabilidad FS y runtime `P1-03` (`§5.6`), y `P1-04`/`P1-05` hardware.
- Exclusiones intactas: `docs/audit-2026-11-21/` excluido; `D:\` USB ausente (no recrear); sin `git push`; cuarentena `CLOSE/INSTALL/LAUNCH/CLEAN`/`9090` respetada; sin campaña `186450`.

## H. Lecciones aprendidas y evaluación de skills/tools (Wave 1)
1. **Límite de 32,000 tokens de salida por turno en `GLM-5.3-Flash` Starter**: pedir en un solo despacho cabecera + código C + generador Python + suite de tests (o 3 archivos grandes con tests mock) dispara `finish=length` (`32000` output tokens, exit `49` `INCOMPLETE`). Regla operativa: **micro-tareas de 1–2 archivos o una sola responsabilidad** (separar siempre implementación C de vectores/tests).
2. **Mangling de comillas Windows PowerShell 5.1 → `pwsh.exe -File`**: pasar `-Prompt $texto` con comillas embebidas entre procesos rompe el binding posicional y contamina `$ZcodeExe` (`despachar.ps1:150`). Solución verificada: invocar `pwsh -NoProfile -Command "... -Prompt (Get-Content -Raw -Encoding UTF8 '<archivo>'); exit $LASTEXITCODE"` para leer el prompt in-process dentro de `pwsh`.
   - **Mejora recomendada de herramienta (pendiente de aprobación del usuario):** añadir parámetro opt-in `-PromptFile <ruta>` a `~/.agents/skills/despacho-agentes-planes/scripts/despachar.ps1` (+ test unitario) y documentar la regla de micro-corte 32k en `despacho-agentes-planes/SKILL.md`.
3. **CWD de `tests/run.py`**: la tabla `TESTS` ejecuta binarios C sin `cwd=ROOT` (a diferencia de `PYTHON_TESTS`); invocar `python tests/run.py` fuera de `garlic-llm/` hace fallar `api_server_test.c:510` (`API_KEY_FILE` relativo). Ejecutar siempre desde la raíz de `garlic-llm/` (candidato a fix de 1 línea en `tests/run.py` o nota en `garlic-llm-sesion/SKILL.md`).
4. **Deriva `agent_kit/skills/` vs `~/.agents/skills/`**: difieren 4 archivos (`despacho-agentes-planes/{SKILL.md,references/mecanismo.md,scripts/despachar.ps1}` y `garlic-llm-sesion/SKILL.md`) y faltan los 2 tests en `agent_kit`; no se editan sin `"adelante"` del propietario; no hace falta skill nueva.

## G. Wave 2 activa (disjunta en `GLM-5.3-Flash` Starter)
- **Track 1 (`PR-07a1.2b`)**: descriptores tipados de layout (`KV_LAYER_LAYOUT_SIZE=44`, 4 familias) + `kv_block_expected_body_len` overflow-safe `u64` + `kv_block_validate` (cotejo completo contra `KvCompatView` fiable y checksum de cuerpo, cubriendo `H1/H3/H4` incl. cabecera falsificada con checksums recalculados) en `chat/kvcache.{h,c}` y `tests/kvcache_test.c`.
- **Track 2 (`PR-07a3`)**: nuevo módulo portable `chat/kvcache_journal.{h,c}` + `tests/kvcache_journal_test.c` (`KvFsOps`/`KvLeaseOps`, manifests versionados `GVKM`, puntero atómico `current`, journal `GVKJ` `BEGIN/COMMIT`, corte post-swap/pre-COMMIT sin reetiquetar, error duro sin fallback en `current` corrupto, GC respetando ancestros y pins `H7/H9`).
- Siguiente tras Wave 2: `PR-07a2` (registro de bloques/refs/COW/principal/lease/`kv_hi` `H2/H5/H6/H8/H10`), fix C `chat/api.{c,h}`/`api_run.inc` para orden `busy=0` post-respuesta, `P1-04` (`PR-09`), `P1-05` (`PR-10`), y reintento hardware `100ciclosPS4` en cuanto `192.168.137.2` responda.


---

## Cierre Wave 2B (`PR-07a1.2b` + `PR-07a3`)

Wave 2B completada íntegramente bajo delegación estricta a ZCode Starter (`GLM-5.3-Flash`, `-Plan start`), sin degradar en ningún punto a cuota individual ni a Antigravity como implementador, y verificada de forma independiente por Antigravity.

### Commits locales en `main`
- **`8ccf033`** — `PR-07a1.2b: KvLayerLayout codec, body length math and kv_block_validate`
  - Archivos: [chat/kvcache.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/kvcache.h), [chat/kvcache.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/kvcache.c), [tests/kvcache_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/kvcache_test.c).
  - Cobertura: códigos de estado `-21..-14`, registro fijo de layout `GVLD` v1 (`44 B` LE) con validación cerrada por familia (`DENSE`, `V_INT8`, `TQ4`, `RECURRENT`), `kv_block_expected_body_len` según `P1-03` §2 (incluyendo escala `fp32` `4 B` en `V_INT8`, bloque completo `tq_block_pos` + `160 B` tabla en `TQ4` con `KV_BLOCK_ERR_SPAN`, `align256` en recurrent, binding `layer_kind ↔ family` y protección overflow `u64`), `kv_block_validate` (normalización/validación `theta_bits`, identidad nivel 1, 16 campos duplicados de `KvCompatView`, prefijo nivel 2 opcional, layout por capa, `body_len`, `backend_cap`, `body_sha` condicional) y matriz H1/H3/H4 de pruebas (incluyendo ataque de header falsificado con 16 mutaciones).
  - Verificación independiente (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`1515 checks, 0 failed`** (`exit 0`).
- **`998c658`** — `PR-07a3: portable KV cache journal, recovery and orphan GC`
  - Archivos: [chat/kvcache_journal.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/kvcache_journal.h), [chat/kvcache_journal.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/kvcache_journal.c), [tests/kvcache_journal_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/kvcache_journal_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura: manifiestos `GVKM` v1 y records `GVKJ` (`BEGIN`/`COMMIT`), publicación atómica §7 con pre-validación de hashes, re-lectura SHA-256 de bloques y limpieza de `lease` en toda salida, recuperación idempotente H7 (matriz `k=0..15` de crashes en todos los puntos de corte, reparación post-swap/pre-COMMIT sin revertir `current` ni re-etiquetar `BEGIN`s viejos, cola truncada no fatal en `journal.log`, fallo duro `CORRUPT`/`BLOCK_HASH` en corrupción de `current`/manifiesto/bloques) y GC H9 (`current` + `max_ancestors` + `block_is_pinned`, limpieza de huérfanos y `*.tmp`/`current.tmp` sin tocar `current` ni `journal.log`).
  - Verificación independiente (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`327 checks, 0 failed`** (`exit 0`).

### Suite completa `python tests/run.py`
- Ejecutada desde `G:\Dev\Projects\GarlicLLM\garlic-llm`: **`33/34 tests passed`** (`kvcache_test.c`: `1515 checks, 0 failed`; `kvcache_journal_test.c`: `327 checks, 0 failed`; todas las suites Python `PASS`).
- Único fallo en `run.py`: bloqueo preexistente de Windows (`Permission denied`) al sobrescribir `build/api_run_test.exe`.
- Re-verificación independiente de `tests/api_run_test.c` compilada con `-std=gnu99 -Wall -Wextra -g` (mismos flags de `tests/run.py`) hacia `build/hardware-s060/api_run_test_verify.exe`: **`1030 checks, 0 failed`** (`exit 0`).

### Lecciones aprendidas en Wave 2B (operación ZCode Starter + Windows)
1. **Bug de comillas dobles en `despachar.ps1:88`**: la expresión `($_ -replace '(\\*)"','"$1$1\"')` inyecta una comilla suelta al principio del reemplazo y trunca cualquier `-Prompt` pasado a `zcode.exe` en la primera `"`. Regla operativa aplicada con 100% de éxito: **cero comillas dobles `"`** en todo prompt (validado con `assert '"' not in text` antes de lanzar).
2. **Punto dulce de granularidad en `GLM-5.3-Flash` (~150–220 líneas por despacho)**: los despachos monolíticos de suites grandes dispararon salidas `49` (`INCOMPLETO`, límite de 32k tokens por turno) o `44` (`TIMEOUT` 900s), mientras que todo micro-despacho de 1 archivo / 1 preocupación (`~120–220` líneas nuevas) terminó en `1.5–4.5 min` con `exit 0`. Para crear test harnesses grandes conviene separar primero el harness (`Mock*` + smoke), luego codecs/guards, luego H7 y luego H9.
3. **Structs grandes de prueba en Windows (stack de 1 MB)**: `MockFs` (`48 × 65 KB` ≈ `3 MB`) nunca debe instanciarse como variable automática en stack dentro de un test en Windows; cualquier snapshot/copia debe ser `static`.

### Propuesta de mejora a skills (sin modificar `~/.agents/skills/` sin autorización)
- En `despacho-agentes-planes/scripts/despachar.ps1` (línea 88): corregir el escape de comillas (`$1$1\"` sin `"` inicial) o añadir paso de prompt por archivo temporal/stdin, y registrar como regla del skill partir tareas de generación de tests C nuevos en bloques <= 200 líneas. Pendiente de `"adelante"` explícito del usuario antes de mutar `~/.agents/skills/`.

### Siguiente ola (Wave 3)
- Planificar `Wave 3`: `PR-07a2` (nivel-2 prefix chain / registry / bindings si aplica al contrato P1-03), fix de carrera `/v1/lora/deactivate` `503 busy` en `chat/api.c`/`chat/main.c` (`api_done()` tras `say()`/`fsync()`), `P1-04` / `P1-05` según backlog, y retomar Gate PS4 `100ciclosPS4` cuando la PS4 esté en línea.


---

## Cierre Wave 3 (`PR-07a2` + `PR-09`)

Wave 3 completada íntegramente bajo delegación estricta a ZCode Starter (`GLM-5.3-Flash`, `-Plan start`, `9/9` micro-despachos con `exit 0` al primer intento y cero fallos `QUOTA`/`BLOCKED`/`UNAUTHORIZED`), verificada e integrada por Antigravity en `main` (sin `git push`).

### Commits locales en `main`
- **`148313c`** — `PR-07a2: KV cache block registry with H2/H5/H6/H8/H10`
  - Archivos: [chat/kvcache_registry.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/kvcache_registry.h), [chat/kvcache_registry.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/kvcache_registry.c), [tests/kvcache_registry_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/kvcache_registry_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura (`P1-03` §5, §6, §8 — cierra la matriz host completa `H1–H10`):
    * **H2**: autenticación de llamador de confianza (`authenticated != 0` + ID seguro), aislamiento de lectura/listado/borrado por principal y rechazo anti-suplantación (`claimed_meta_principal`) con `0` bytes filtrados y buffer centinela intacto.
    * **H5**: evicción LRU bajo presupuesto acotado preservando bloques con `live_pins > 0`, difiriendo `on_free` cuando `durable_refs > 0`, y cerrando saturación con `KV_REG_ERR_BUDGET` sin corrupción ni deadlock.
    * **H6**: pines vivos compartibles de lectura, inmutabilidad (`KV_REG_ERR_IMMUTABLE`) al compartir o tomar referencia duradera, liberación física única tardía cuando `live_pins == 0 && durable_refs == 0`, y bifurcación COW de cola parcial (`kv_reg_cow_fork_tail` con `kv_prefix_id` directo y blindaje contra auto-evicción de `src`).
    * **H8**: disciplina exclusiva de `lease` y negativa cerrada `KV_REG_ERR_GPU_PENDING` sin auto-reintento en los 14 puntos mutantes/de servicio con balance exacto `acquire == release`.
    * **H10**: registro de préstamo `kv_hi`, `kv_reg_lend_return` que no altera validez por sí solo, detección semiabierta `kv_reg_notify_overlap_write` (acotada por `layout` + rango e invalidación conservadora cuando no es demostrable) y negativa cerrada de `kv_reg_lend_release_verified` sin prueba de reconstrucción (`content_rebuilt_verified != 0`).
  - Verificación independiente (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`kvcache_registry_test: 0 check(s) failed`** (`exit 0`).
- **`1f01df4`** — `PR-09: portable P1-04 3-state thermal governor and Experimento B logger`
  - Archivos: [chat/thermal_gov.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/thermal_gov.h), [chat/thermal_gov.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/thermal_gov.c), [tests/thermal_gov_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/thermal_gov_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura (`P1-04` / Experimento B): máquina de 3 estados (`NORMAL`, `PREVENTIVE`, `PROTECT`) sin asumir API térmica real de PS4, umbrales empíricos ni control de ventilador; reloj monotónico, escalamiento inmediato por temperatura o `hw_throttle_flag`, histéresis + `min_hold_ms` anti-oscilación con bajada de a un estado, fallback conservador por errores de sensor y formateador JSONL acotado (`THERMAL_ERR_BOUNDS`).
  - Verificación independiente (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`175 checks, 0 failed`** (`exit 0`).

### Suite completa `python tests/run.py`
- Ejecutada desde `G:\Dev\Projects\GarlicLLM\garlic-llm`: **`35/36 tests passed`** (`kvcache_registry_test.c`: `0 check(s) failed`; `thermal_gov_test.c`: `175 checks, 0 failed`; `kvcache_test.c`: `1515 checks, 0 failed`; `kvcache_journal_test.c`: `327 checks, 0 failed`; todas las suites Python `PASS`).
- Único fallo en `run.py`: bloqueo preexistente de Windows (`Permission denied`) al sobrescribir `build/api_run_test.exe`.
- Re-verificación independiente de `tests/api_run_test.c` compilada con `-std=gnu99 -Wall -Wextra -g` hacia `build/hardware-s060/api_run_test_verify_w3.exe`: **`1030 checks, 0 failed`** (`exit 0`).

### Lecciones operativas confirmadas en Wave 3
1. **Regla cero-comillas dobles + <= 220 líneas nuevas por micro-despacho**: mantuvo `100%` (`9/9`) de tasa de éxito al primer intento en `GLM-5.3-Flash` (`24s`–`4m36s`), evitando los topes de `32K` (`49`) y `900s` (`44`).
2. **Serialización de ediciones en archivos compartidos (`tests/run.py`)**: mantener `tests/run.py` bajo un solo track a la vez evitó conflictos de merge/parches entre tracks paralelos.
3. **Alojamiento `static` para `KvReg` (~580 KB) en pruebas Windows**: imprescindible junto con la lección de `MockFs` (~3 MB) para no desbordar el stack de `1 MB`.

### Siguiente ola (Wave 4)
- Evaluar en planificación: `PR-10` (`P1-05` Canal Háptico-Semántico DS4 portable: máquina de eventos discretos + 3 intensidades + codificación de barra de luz de estados verificables sin asumir confianza inferida), `P1-01`/`PR-04` fix de carrera `503 busy` en `/v1/lora/deactivate` (`chat/api.c` / `chat/main.c`), `PR-06` (`P1-02` controlador adaptativo `K` + fallback si no está cerrado en host), o `PR-11`/`PR-12` (`P2-01..P2-03`), y reintentar Gate PS4 `100ciclosPS4` solo cuando la PS4 esté encendida.


---

## Cierre Wave 4 (`PR-10` + `PR-12`)

Wave 4 completada íntegramente bajo delegación estricta a ZCode Starter (`GLM-5.3-Flash`, `-Plan start`, cero caídas de cuota `1005`/`3012` y cero comillas truncadas), revisada línea a línea, verificada y comiteada localmente por Antigravity en `main`.

### Commits locales en `main`
- **`37b96ce`** — `PR-10: portable P1-05 DS4 semantic feedback and verifiable lightbar states`
  - Archivos: [chat/ds4_feedback.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ds4_feedback.h), [chat/ds4_feedback.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ds4_feedback.c), [tests/ds4_feedback_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/ds4_feedback_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura (`P1-05` / Experimento C): máquina discreta de eventos (`IDLE`, `GEN_START`, `TOOL_RUN`, `CONFIRM_REQ`, `ERROR`, `GEN_DONE`), barra de luz determinista con prioridad verificable (`ERROR > CONFIRM_REQ > TOOL_RUN > GENERATING > IDLE_PRIVATE/PUBLIC`) sin asumir confianza inferida, tres intensidades durante generación (`LOW/MEDIUM/HIGH`), límite `max_motor`, autostop garantizado en `ds4_fb_tick` con propagación de `DS4_ERR_DEVICE`, `ds4_fb_silence` y rechazo de reloj hacia atrás.
  - Verificación independiente (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`ds4_feedback_test: checks=173 failed=0`** (`exit 0`). APIs reales de hardware PS4 permanecen `PENDING` hasta hardware.
- **`e66e752`** — `PR-12: firewall-gated P2-03 tool runtime with redaction, quotas and audit`
  - Archivos: [chat/tool_runtime.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/tool_runtime.h), [chat/tool_runtime.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/tool_runtime.c), [tests/tool_runtime_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/tool_runtime_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura (`P2-03`): registro cerrado (`TOOL_MAX_TOOLS=32`), validación estricta de principal autenticado y nombres seguros `[a-z0-9._-]`, compuerta obligatoria por `Fw` (`fw_check` con esquema `tool:<nombre>`) con auditoría JSONL en toda decisión allow/deny, confirmación explícita (`requires_confirm` / `TOOL_ERR_CONFIRM_REQUIRED`), cuotas por herramienta (`max_calls` / `TOOL_ERR_QUOTA`) y redacción fail-closed bidireccional (`fw_redact_ex` en entrada antes de llamar handler y en salida poniendo en cero `out_buf` ante `TOOL_ERR_REDACT_OVERFLOW`).
  - Verificación independiente (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`checks=325 failed=0`** (`exit 0`).

### Suite completa `python tests/run.py`
- Ejecutada desde `G:\Dev\Projects\GarlicLLM\garlic-llm`: **`37/38 tests passed`** (`ds4_feedback_test.c`: `173 checks, 0 failed`; `tool_runtime_test.c`: `325 checks, 0 failed`; todas las suites C restantes y las `12` suites Python `PASS`).
- Único fallo ambiental conocido: bloqueo preexistente de Windows (`Permission denied`) al sobrescribir `build/api_run_test.exe`.
- Re-verificación independiente de `tests/api_run_test.c` compilada con `-std=gnu99 -Wall -Wextra -g` hacia `build/hardware-s060/api_run_test_verify_w4.exe`: **`1030 checks, 0 failed`** (`exit 0`).

### Lecciones aprendidas en Wave 4
1. **CWD y propagación de errores en PowerShell de verificación**: los comandos PowerShell de verificación deben iniciar explícitamente con `$ErrorActionPreference = 'Stop'` y `Set-Location 'G:\Dev\Projects\GarlicLLM\garlic-llm'` y comprobar `$LASTEXITCODE` tras cada compilación/test/git; sin `$ErrorActionPreference = 'Stop'`, un `CommandNotFoundException` (como ejecutar `.\toolchain\zig\zig.exe` desde el directorio padre `g:\Dev\Projects\GarlicLLM`) puede devolver exit code `0`.

### Siguiente ola (Wave 5)
- **Track 1 (`PR-11`, `P2-01/P2-02`)**: memoria persistente aislada por usuario y RAG híbrido local (`chat/memory_rag.{h,c}`, `tests/memory_rag_test.c`, formato `GMDB` v1 + SHA-256).
- **Track 2 (`PR-15`, `P2-07`)**: Background Scheduler con consola encendida y créditos térmicos integrado con `ThermalState` (`chat/bg_sched.{h,c}`, `tests/bg_sched_test.c`).
- Hardware Gates (`100ciclosPS4`, `/v1/lora/deactivate` `1.50+`, Experimentos B/C/D) permanecen pendientes de PS4 física en línea.


---

## Wave 5 (Parcial) — Detención exacta por cuota ZCode Starter agotada (`providerCode: 1005`)

- **Evento de parada**: al lanzar `garlic-p201-tests-p1` (`tests/memory_rag_test.c` parte 1) en ZCode Starter (`-Plan start`, `GLM-5.3-Flash`), ZCode devolvió `PROVIDER_BUSINESS_ERROR` con `providerCode: 1005`, `providerId: 'start'`, `providerMessage: 'exceed quota limit'` (`[despacho] CUOTA AGOTADA en plan 'start'`, log completo en [zcode-p201-tests-p1.log](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/zcode-p201-tests-p1.log)).
- **Regla respetada**: ejecución detenida de inmediato sin degradación silenciosa a Antigravity ni a otros planes; cero archivos en `chat/`, `tests/` o `pc/` editados por Antigravity.

### Estado verificado de Wave 5 pendiente de decisión / integración
1. **Track 2 (`PR-15` / `P2-07` — Background Scheduler con consola encendida y créditos térmicos)** — implementado por `GLM-5.3-Flash` y verificado antes del `1005`:
   - Archivos (sin comitear aún): [chat/bg_sched.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/bg_sched.h) (168 líneas), [chat/bg_sched.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/bg_sched.c) (386 líneas, incluyendo fix `uint64_t room` contra truncación/underflow en línea 235), [tests/bg_sched_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/bg_sched_test.c) (463 líneas).
   - Verificación independiente (`-std=c99 -Wall -Wextra -Werror`, enlazando `chat/bg_sched.c` + `chat/thermal_gov.c`): `0` warnings, **`checks=290 failed=0`** (`exit 0`).
   - Único pendiente de `PR-15`: insertar 1 línea en [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py) y hacer `git commit` local.
2. **Track 1 (`PR-11` / `P2-01`+`P2-02` — Memoria persistente aislada por usuario y RAG híbrido local)** — módulo C completo y compilado sin tests ejecutables antes del `1005`:
   - Archivos (sin comitear aún): [chat/memory_rag.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/memory_rag.h) (169 líneas), [chat/memory_rag.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/memory_rag.c) (991 líneas: CRUD/upsert/TTL/GC/aislamiento estricto + búsqueda híbrida `mem_search` con peso denso `alpha` + códec binario `GMDB` v1 LE + SHA-256 en dos pasadas incluyendo fix línea 912 `allow_empty=1`).
   - Verificación independiente (`-std=c99 -Wall -Wextra -Werror -g -I chat -c`): `0` warnings (`exit 0`).
   - Pendiente de `PR-11`: generar [tests/memory_rag_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/memory_rag_test.c) (`p201-tests-p1` + `p201-tests-p2`), compilar/ejecutar contra `chat/memory_rag.c` + `chat/sha256.c`, registrar en `tests/run.py` y comitear.

### Lecciones nuevas (Wave 5) y propuesta de skills/tools
1. **Revisión aritmética de acumulación de tiempo sin signo (`chat/bg_sched.c:233-242`)**: comparar saturación restando `(max_credits - (uint32_t)gain)` trunca ganancias > `UINT32_MAX` y hace underflow si `gain > max_credits`. Patrón seguro adoptado: calcular `room = (uint64_t)(max_credits - current)` y comparar `gain >= room` en 64 bits antes de castear.
2. **Coherencia `allow_empty` entre escritura y deserialización (`chat/memory_rag.c:912`)**: todo campo opcional en `mem_put` (`key` vacía/NULL) debe mantener exactamente la misma bandera `allow_empty = 1` en Pass 1 de `mem_deserialize`.
3. **Bug observado en salida numérica de `despachar.ps1` sobre `1005`**: aunque [zcode-p201-tests-p1.log](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/zcode-p201-tests-p1.log) muestra `[despacho] CUOTA AGOTADA en plan 'start'` (`providerCode: 1005`), el envoltorio PowerShell devolvió código `1` en lugar de `42`. Regla de monitoreo mantenida: inspeccionar siempre el texto del `.log` en cualquier salida distinta de `0` buscando `providerCode: 1005` / `CUOTA AGOTADA` además del código numérico.
4. **Skills/tools**: no hace falta crear skills nuevas; permanecen pendientes de `"adelante"` del propietario los ajustes propuestos a `~/.agents/skills/despacho-agentes-planes/scripts/despachar.ps1` (escape de comillas `-Prompt` en línea 88 y propagación exacta de código `42` en `1005`, o soporte `-PromptFile`).


---

## Cierre Wave 5 (`PR-15` + `PR-11`) y transición a ejecución directa

Tras la parada verificada en `1005` y la comprobación de red sobre `192.168.137.2` (ping `<1 ms`, puertos `2121`/`8080` rechazados `[WinError 10061]`), el usuario autorizó continuar el proyecto sin depender de ZCode hasta nuevo aviso; se completaron las pruebas faltantes, la integración en `tests/run.py` y el cierre de Wave 5 con los mismos gates y compilación `-Wall -Wextra -Werror`.

### Commits locales en `main`
- **`c59e0d6`** — `PR-15: portable P2-07 console-on background scheduler with thermal credits`
  - Archivos: [chat/bg_sched.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/bg_sched.h), [chat/bg_sched.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/bg_sched.c), [tests/bg_sched_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/bg_sched_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`, enlazando `chat/thermal_gov.c`): `0` warnings, **`checks=290 failed=0`** (`exit 0`).
- **`3d487cf`** — `PR-11: portable P2-01/P2-02 user-isolated persistent memory and hybrid RAG`
  - Archivos: [chat/memory_rag.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/memory_rag.h), [chat/memory_rag.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/memory_rag.c), [tests/memory_rag_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/memory_rag_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`, enlazando `chat/sha256.c`): `0` warnings, **`checks=369 failed=0`** (`exit 0`).

### Suite completa `python tests/run.py`
- Ejecutada desde `G:\Dev\Projects\GarlicLLM\garlic-llm`: **`39/40 tests passed`** (`bg_sched_test.c`: `290 checks, 0 failed`; `memory_rag_test.c`: `369 checks, 0 failed`; todas las suites C restantes y las `12` suites Python `PASS`).
- Único fallo ambiental conocido: bloqueo preexistente de Windows (`Permission denied`) sobre `build/api_run_test.exe`; re-verificada aparte en `build/hardware-s060/api_run_test_verify_w5.exe` con **`1030 checks, 0 failed`** (`exit 0`).
- Lección de diseño de pruebas (`tests/memory_rag_test.c`): `mem_put` reclama slots expirados antes de insertar; por ello, las pruebas que verifican `MemSearchStats.expired_skipped` dentro de `mem_search` deben insertar la entrada con TTL después de las inserciones anteriores al instante de búsqueda.

### Siguiente ola (Wave 6 — ejecución directa)
- **`PR-14` (`P2-06`)**: Modo Sofá Multiusuario (`chat/sofa_mode.{h,c}`, `tests/sofa_mode_test.c`) integrado con `Ds4Feedback` y gate honesto de audio privado (`Experimento D5`).
- **`PR-16` (`P2-09`)**: Auditor CPU asimétrico (`chat/cpu_auditor.{h,c}`, `tests/cpu_auditor_test.c`) sobre `Firewall` con gate síncrono estricto para acciones críticas y cola asíncrona acotada por presupuesto µs.
- **`PR-17` (`P2-08`)**: Snapshots y bifurcación COW de Viaje en el Tiempo sobre `KvReg` (`chat/time_travel.{h,c}`, `tests/time_travel_test.c`) respetando §5.5 sin prometer determinismo bit a bit de kernels GCN.


---

## Cierre Wave 6 (`PR-14` + `PR-16` + `PR-17`)

Wave 6 completada directamente tras autorización del usuario (`sin depender de ZCode hasta nuevo aviso`), compilando todos los módulos nuevos con `zig cc -std=c99 -Wall -Wextra -Werror` (`0` warnings) y verificados en la suite completa de host.

### Commits locales en `main`
- **`0daff47`** — `PR-14: portable P2-06 multi-user sofa mode with pad identity and D5 audio gate`
  - Archivos: [chat/sofa_mode.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/sofa_mode.h), [chat/sofa_mode.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/sofa_mode.c), [tests/sofa_mode_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/sofa_mode_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura: identidad por mando (`0..3`), bloqueo por inactividad y desbloqueo por principal exacto, limpieza de RAM al desvincular sin fallback silencioso a otro usuario, limpieza previa de outputs en `sofa_active_identity`, sincronización de barra de luz vía `ds4_fb_set_privacy` y bloqueo cerrado `SOFA_ERR_AUDIO_GATE` mientras `Experimento D5` siga pendiente.
  - Verificación (`-Werror`): `0` warnings, **`checks=89 failed=0`** (`exit 0`).
- **`8b552ef`** — `PR-16: portable P2-09 asymmetric CPU auditor with sync critical gate and async budget`
  - Archivos: [chat/cpu_auditor.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/cpu_auditor.h), [chat/cpu_auditor.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/cpu_auditor.c), [tests/cpu_auditor_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/cpu_auditor_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura: gate síncrono fail-closed (`ALLOW`/`BLOCK`) para acciones críticas con validador iterativo JSON y profundidad máxima acotada, detección de fugas vía `Fw` (`fw_redact_ex`), marcadores de inyección y reglas personalizadas; cola circular asíncrona con drenado acotado por presupuesto en microsegundos y métricas `max_cpu_us` / `p95_cpu_us`.
  - Verificación (`-Werror`): `0` warnings, **`checks=116 failed=0`** (`exit 0`).
- **`9415671`** — `PR-17: portable P2-08 time travel snapshots and COW branching over KV registry`
  - Archivos: [chat/time_travel.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/time_travel.h), [chat/time_travel.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/time_travel.c), [tests/time_travel_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/time_travel_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura (§5.5): snapshots aislados por principal con versión de modelo/tokenizer/pesos/cuantización, semilla/traza de sampler y digest recurrente (sin prometer determinismo bit a bit de kernels GCN), adquisición/rollback atómico de `durable_refs` en `KvReg`, inmutabilidad (`KV_REG_ERR_IMMUTABLE`), liberación física diferida en `evict_to_budget`/`drop_block` hasta `tt_delete_snapshot`, y bifurcación real COW sobre colas parciales vía `kv_reg_cow_fork_tail`.
  - Verificación (`-Werror`): `0` warnings, **`checks=57 failed=0`** (`exit 0`).

### Suite completa `python tests/run.py`
- Ejecutada desde `G:\Dev\Projects\GarlicLLM\garlic-llm`: **`42/43 tests passed`** (`sofa_mode_test.c`: `89 checks, 0 failed`; `cpu_auditor_test.c`: `116 checks, 0 failed`; `time_travel_test.c`: `57 checks, 0 failed`; todas las suites C restantes y `12` suites Python `PASS`).
- Único fallo ambiental conocido: bloqueo Windows `Permission denied` en `build/api_run_test.exe`; re-verificada aparte en `build/hardware-s060/api_run_test_verify_w6.exe` con **`1030 checks, 0 failed`** (`exit 0`).

### Lección de integración `KvReg` (`PR-17` / `P1-03` §6)
- En `chat/kvcache_registry.c`, `durable_refs > 0` hace fallar `kv_reg_write_inplace` con `KV_REG_ERR_IMMUTABLE`, mantiene `kv_reg_block_is_pinned == 1` incluso si `evict_to_budget`/`drop_block` marcan `evicted = 1`, y difiere `reg_physical_free`/`on_free` hasta que `kv_reg_release_durable_ref` baja el contador a `0` (`live_pins > 0` es lo que detiene la selección LRU en `reg_evict_one_lru`).

### Siguiente ola (Wave 7)
- Planificar `PR-13` (`P2-04/P2-05` Sidecar Modding API + SDK cliente Python verificable), `PR-18` (`P2-10` Live Duplex Voice máquina de turnos/interrupciones/barge-in respetando presupuesto de latencia y ruta de audio), y el fix C en `chat/api.c`/`chat/api_run.inc`/`chat/main.c` de la carrera `503 busy` tras HTTP 200 en `/v1/lora/deactivate` (`1.50+`) junto con pruebas en host (`api_server_test.c` / `api_run_test.c`), además de bloques P3 acotados por Gate si procede.


---

## Wave 7 (Parcial, solo AutoClaw) — Detención exacta por HTTP `401` (`Key is blocked`)

- **Evento de parada**: tras recibir mandato explícito de usar **únicamente AutoClaw** (`GLM-5.3-Flash`, sin ZCode ni sustitución silenciosa con Antigravity), ambos proveedores `glm-5.3-flash` configurados en AutoClaw quedaron bloqueados con HTTP `401`:
  1. `zai/zai_glm-5.3-flash` (`garlic-probe-zai-01`, `https://autoglm-api.autoglm.ai/autoclaw-proxy/proxy/autoclaw`): `status=401 "Invalid token"`.
  2. `custom__88b699ce-536e-40ae-83c9-ccd00f627bbf/glm-5.3-flash` (`ac-p204-test-p2a-01`, `https://ai.nube-api.com/v1/chat/completions`, `2026-11-23T08:45:40-07:00`): completó la edición `L08` y en `L10` devolvió **`HTTP 401 Authentication Error, Key is blocked. Update via /key/unblock if you're an admin.`** (traza completa en [autoclaw-p204-test-p2a.out.log](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/autoclaw-p204-test-p2a.out.log) y registro en [dispatch-ledger.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/dispatch-ledger.json)).
- **Regla respetada**: ejecución detenida de inmediato; **cero archivos** de `chat/`, `tests/`, `pc/` o `docs/` editados por Antigravity; `tests/run.py` sigue limpio sin ediciones parciales.

### Avance real de AutoClaw en disco (sin comitear, verificado por Antigravity)
- [chat/sidecar.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/sidecar.h) (114 líneas, `ac-p204-h-01`): contrato IPC v1 en C99 estricto sin `malloc` (`SidecarStatus`, `SidecarOp`, `SidecarClient`, `SidecarRequest`, `SidecarResponse`, `Sidecar`).
- [chat/sidecar.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/sidecar.c) (315 líneas, `ac-p204-c-01`): comparación de tokens en tiempo constante (`ct_token_eq`), limpieza de token en `sidecar_revoke_client`, permisos `allowed_ops_mask`, compuerta `Fw` (`"sidecar"`) + auditoría JSONL, cuota `max_tokens_per_req`, ventana deslizante 60 s y redacción fail-closed bidireccional `fw_redact_ex`.
- [tests/sidecar_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/sidecar_test.c) (233 líneas, `ac-p204-test-p1-02` + edición `L08` de `ac-p204-test-p2a-01`): Parte 1 (strings, register/revoke + memset de token, auth/version/ops/firewall) + Parte 2a (`mock_dispatch` + `test_quota_rate_and_clock`).
- **Verificación independiente realizada por Antigravity**: `zig cc -std=c99 -Wall -Wextra -Werror -g -I chat chat/sidecar.c chat/firewall.c chat/api_proto.c tests/sidecar_test.c -o build/hardware-s060/p2-04/sidecar_test_401_check.exe` → `0` warnings, **`sidecar_test: 97 checks, 0 failed`** (`exit 0`).

### Pendiente listo para retomar al restaurar llave AutoClaw (con prompts ya escritos en `build/hardware-s060/`)
1. **Terminar `PR-13`**: añadir `test_redaction_dispatch_and_counters` + registro en `tests/run.py`, luego [pc/sidecar_sdk.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/autoclaw-p205-sdk-py.txt), `tests/sidecar_sdk_test.py` y [autoclaw-p205-doc.txt](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/autoclaw-p205-doc.txt) (`docs/SIDECAR-SDK.md`).
2. **`PR-18` (`P2-10` Live Duplex Voice)**: `chat/duplex_voice.{h,c}` + `tests/duplex_voice_test.c` ([autoclaw-p210-h.txt](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/autoclaw-p210-h.txt) ya listo).
3. **`P1-01` fix C carrera `503 busy` (`1.50+`)**: `chat/api.{h,c}`, `chat/api_run.inc`, `chat/main.c` + regresiones en `tests/api_run_test.c` y `tests/api_server_test.c` ([autoclaw-p101-api.txt](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/autoclaw-p101-api.txt) y [autoclaw-p101-run.txt](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/autoclaw-p101-run.txt) listos).

### Lecciones nuevas (operación AutoClaw OpenClaw local `GLM-5.3-Flash`) y evaluación de skills
1. **Razonamiento oculto de `ai.nube-api.com` (`glm-5.3-flash`) ignorando `--thinking off` / `"reasoning": false`**: el endpoint genera igualmente `reasoningTokens` internos (hasta el tope de `32000`, `stopReason=length`, `content=[]`) cuando el prompt prohíbe `read` sin inlinear la API o pide múltiples funciones/archivos (`ac-p204-c-test-p1-01`: `31998/32000`; `ac-p204-test-p2-01`: timeout 420s). Reducir a **1 archivo y ~60–75 líneas nuevas por llamada** con interfaces inlined bajó el consumo a `6.1k–7.7k` tokens antes del `401`.
2. **Sintaxis `&&` inválida en `exec` de Windows PowerShell 5.1**: el primer `exec` de `ac-p204-test-p1-02` falló por incluir `&&` en la línea de verificación sugerida. Regla operativa: en prompts para AutoClaw Windows usar `; if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }`, nunca `&&`.
3. **Configuración de agente AutoClaw (`main` vs `auto-coder`)**: `~/.openclaw-autoclaw/agents/auto-coder/workspace/AGENTS.md` instruye delegar a `zcode_run`; mientras no se use ZCode debe invocarse explícitamente `--agent main --thinking off` (sin pasar por PowerShell `*>` con `$ErrorActionPreference = 'Stop'`, sino via `subprocess.run` de Python).
4. **Propuesta de skill (sin mutar `~/.agents/skills/` sin autorización `"adelante"`)**: documentar en `despacho-agentes-planes/SKILL.md` un anexo opcional de backend AutoClaw (`openclaw.mjs --profile autoclaw agent --local --agent main --thinking off`, invocación por Python `subprocess`, sin `&&`, límite `<= 75` líneas/llamada y detección de `HTTP 401`/`402`/`429` en `.jsonl`).


---

## Cierre Wave 7 (`PR-13` + `PR-18` + `P1-01` fix C carrera `503 busy`)

Tras la sonda adicional de `zai/zai_auto` (`HTTP 401 "Invalid token"` en modo `--local` y gateway detenido `ECONNREFUSED`), el usuario autorizó continuar directamente sin depender de ZCode ni AutoClaw (`"bien, desarrolla el proyecto sin usar zcode o autoclaw. adelante ."`). Wave 7 quedó completada, compilada con `zig cc`, probada y comiteada localmente en `main` (sin `git push`).

### Commits locales en `main`
- **`1b67e05`** — `PR-13: portable P2-04/P2-05 firewall-gated Sidecar Modding API and Python SDK`
  - Archivos: [chat/sidecar.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/sidecar.h), [chat/sidecar.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/sidecar.c), [tests/sidecar_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/sidecar_test.c), [pc/sidecar_sdk.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/sidecar_sdk.py), [tests/sidecar_sdk_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/sidecar_sdk_test.py), [docs/SIDECAR-SDK.md](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/SIDECAR-SDK.md), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura: runtime IPC v1 sin `malloc` (auth tiempo constante + borrado RAM, permisos por op, firewall `"sidecar"` + auditoría JSONL, cuota/tasa/reloj, redacción fail-closed bidireccional) + SDK cliente Python stdlib-only (restricción loopback/LAN por defecto, ocultamiento de token en `repr`/errores, reintento exclusivo en `ping`/`capabilities`, mapeo HTTP `401/403/402/413/429/426`, servidor mock `ThreadingHTTPServer`).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`sidecar_test: 120 checks, 0 failed`**; `tests/sidecar_sdk_test.py`: **`Ran 4 tests ... OK`**. Enlace HTTP `/v1/sidecar` en consola PS4 permanece pendiente de hardware Gate.
- **`eb84590`** — `PR-18: portable P2-10 live duplex voice turn, barge-in and latency-budget controller`
  - Archivos: [chat/duplex_voice.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/duplex_voice.h), [chat/duplex_voice.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/duplex_voice.c), [tests/duplex_voice_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/duplex_voice_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Cobertura (`P2-10`): máquina de turnos (`IDLE/LISTENING/THINKING/SPEAKING/BARGE_IN/ABORTED`), compuerta fail-closed `DUPLEX_ERR_AUDIO_GATE` ligada al `Experimento D5` (`audio_route_verified`), rechazo de reloj monotónico y valores no finitos, debounce VAD + falsos disparos, barge-in con margen `aec_residual_db + aec_margin_db`, transición suave sin eco al cesar TTS y aborto por presupuesto de latencia (`max_turn_latency_ms`).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`duplex_voice_test: 94 checks, 0 failed`** (`exit 0`). Ruta real de audio PS4 pendiente de `Experimento D5`.
- **`8865018`** — `P1-01: release API busy slot before final reply bytes to prevent post-200 503 race (1.50+)`
  - Archivos: [chat/api.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.h), [chat/api.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.c), [chat/api_run.inc](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api_run.inc), [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c), [tests/api_run_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_run_test.c), [tests/api_server_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_server_test.c).
  - Cobertura: puntero `active` y `api_release_busy(ApiJob*)` invocado antes de escribir la respuesta final (`lora_run_job` y `api_run.inc` solo cuando `!eng.gpu_pending`), manteniendo `say()`/`fsync()` y `lora_generation_end` después del `200 OK` (`policy_logged_after_reply`) y evitando que `api_done(job1)` pise el estado `busy=1` de `job2` recién encolado; halt `eng.gpu_pending` inalterado.
  - Verificación: [tests/api_server_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_server_test.c) y [tests/api_run_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_run_test.c) compilan con `0` warnings bajo `-std=gnu99 -Wall -Wextra -Werror -c`; `api_server_test`: **`462 checks, 0 failed`** (`soak: 2.3s / 2s, 123 requests, 0 unexpected failures, 1 restarts`); `api_run_test`: **`1040 checks, 0 failed`**. (Nota ambiental menor en `chat/lora.c:82`: warning preexistente `-Wsign-compare`, no introducido aquí).

### Suite completa `python tests/run.py`
- Ejecutada desde `G:\Dev\Projects\GarlicLLM\garlic-llm`: **`45/46 tests passed`** (`32/33` suites C incluyendo `sidecar_test.c`, `duplex_voice_test.c` y `api_server_test.c`, más `13/13` suites Python incluyendo `tests/sidecar_sdk_test.py`).
- Único fallo ambiental conocido: bloqueo Windows `Permission denied` en `build/api_run_test.exe`; re-verificada aparte en `build/hardware-s060/api_run_test_verify_w7.exe` con **`1040 checks, 0 failed`** (`exit 0`).

### Estado consolidado P0 / P1 / P2 (host vs hardware PS4)
- **Host portátil + pruebas de contrato (`PR-00..PR-18`)**: cerrados en host (`P0-01..03`, `P1-01..05`, `P2-01..P2-10` excluyendo cableados/gates dependientes de hardware PS4; `P1-06 Self-Tuning GPU` queda aplazado por especificación §2 hasta validar benchmark PS4 estable).
- **Gates de hardware PS4 pendientes (`PENDING`)**: `100ciclosPS4` (requiere PS4 `192.168.137.2` en línea + build `1.50+` si se valida el fix de carrera en vivo), calidad held-out LoRA, `LoRA x MTP`, UI/voz con LoRA, perfil `4B 64 MiB`, durabilidad FS `P1-03` §5.6, y Experimentos B/C/D (incluyendo ruta física de audio D5 y cámara/framebuffer).

### Lección de pruebas capturada (`tests/api_server_test.c`)
- Nunca codificar `Content-Length` literal a mano en fixtures HTTP (`59` vs `60` bytes reales truncó el cierre `}` de JSON y provocó `400` antes de encolar): formatear siempre con `snprintf(..., strlen(body), body)`.

### Siguiente ola (Wave 8)
- Planificar `PR-19+` (`P3` acotado por Gate, solo prototipos/contratos portables verificables y fail-closed que no presupongan captura de pantalla, BD-R físico, standby OS o fusión JIT sin perfil de memoria) + documento consolidado de matriz de compatibilidad PS4 (`§8`) y Gates hardware pendientes.


---

## Cierre Wave 8 (`PR-19..PR-23`: prototipos `P3` por Gate + Fase 0 *Garlic Adaptive Runtime*)

Wave 8 completada y verificada en host bajo ejecución directa autorizada (sin depender de ZCode ni AutoClaw), cerrando la cobertura portable de prototipos `P3` separados por Gate (`PR-19..PR-22`) junto con la auditoría inicial **Fase 0** y cimientos de **Garlic Adaptive Runtime** (`PR-23`), sin modificar el backlog congelado ni declarar métricas de hardware PS4 no medidas físicamente.

### Commits locales en `main`
- **`d391ace`** — `PR-19: portable P3-03 WORM hash-chained and HMAC-SHA256 signed archive codec`
  - Archivos: [chat/worm_archive.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/worm_archive.h), [chat/worm_archive.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/worm_archive.c), [tests/worm_archive_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/worm_archive_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`worm_archive_test: 73 checks, 0 failed`** (vectores RFC 4231 HMAC-SHA256 #1/#2, cadena encadenada, sellado inmutable, roundtrip `GWRM` v1 y rechazo de llave falsa/bit-flip/truncamiento).
- **`8ba6819`** — `PR-20: portable P3-01 MoE streaming expert cache and lookahead prefetch scheduler`
  - Archivos: [chat/moe_cache.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/moe_cache.h), [chat/moe_cache.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/moe_cache.c), [tests/moe_cache_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/moe_cache_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`moe_cache_test: 45 checks, 0 failed`** (LRU con protección de pines, saturación atómica sin corrupción, deduplicación de prefetch y presupuesto por paso).
- **`75cb974`** — `PR-21: portable P3-12 sandboxed game content generator and P3-08 Neural Desktop client`
  - Archivos: [chat/game_gen.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/game_gen.h), [chat/game_gen.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/game_gen.c), [tests/game_gen_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/game_gen_test.c), [pc/neural_desktop.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/neural_desktop.py), [tests/neural_desktop_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/neural_desktop_test.py), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`game_gen_test: 44 checks, 0 failed`** (`CpuAuditor` síncrono entrada/salida + `Sidecar` + cuota/latencia); `tests/neural_desktop_test.py`: **`Ran 2 tests ... OK`**.
- **`0f598a2`** — `PR-22: portable P3-02 gameplay index and P3-07 PS4 cluster layer planner`
  - Archivos: [chat/gameplay_index.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/gameplay_index.h), [chat/gameplay_index.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/gameplay_index.c), [chat/cluster_coord.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/cluster_coord.h), [chat/cluster_coord.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/cluster_coord.c), [tests/gameplay_index_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/gameplay_index_test.c), [tests/cluster_coord_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/cluster_coord_test.c), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Verificación (`-std=c99 -Wall -Wextra -Werror`): `0` warnings, **`gameplay_index_test: 26 checks, 0 failed`** (`Experimento D` fail-closed + aislamiento por principal) y **`cluster_coord_test: 30 checks, 0 failed`** (particionado proporcional por VRAM y fallback local por RTT/timeout).
- **`7837657`** + **`a5aa6ea`** — `PR-23: Garlic Adaptive Runtime Phase 0 audit, capability router and acceptance harness`
  - Archivos: [chat/capability_router.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/capability_router.h), [chat/capability_router.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/capability_router.c), [tests/capability_router_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/capability_router_test.c), [pc/adaptive_bench_harness.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/adaptive_bench_harness.py), [tests/adaptive_bench_harness_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/adaptive_bench_harness_test.py), [docs/ADAPTIVE-RUNTIME-PHASE0-AUDIT.md](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/ADAPTIVE-RUNTIME-PHASE0-AUDIT.md), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
  - Verificación: **`capability_router_test: 31 checks, 0 failed`** (`0` warnings `-Werror`, reglas de censo PEFT + separación `base`/`lora`/`rag`/`tool_advisory` + gate firewall), **`adaptive_bench_harness_test.py`: `Ran 2 tests ... OK`** (criterios §6 en estado honesto `PENDING_HARDWARE` cuando faltan mediciones en consola).
  - Decisión arquitectónica resuelta en código: entorno **100 % Orbis/PS4 Homebrew (OpenOrbis + GoldHEN `.pkg`)**; cero dependencias PS4 Linux.

### Suite completa `python tests/run.py` tras Wave 8
- Todos los módulos nuevos de Wave 7–8 (`8/8`) compilan con `-std=c99 -Wall -Wextra -Werror` con **`0` warnings** (`ALL_NEW_C_MODULES_WERROR_OK=8`).
- `python tests/run.py` desde `G:\Dev\Projects\GarlicLLM\garlic-llm`: **`53/54 tests passed`** (`38/39` suites C + **`15/15` suites Python**).
- Único fallo ambiental conocido: bloqueo preexistente de Windows (`Permission denied`) sobre `build/api_run_test.exe`; re-verificada aparte en `build/hardware-s060/api_run_test_verify_w8.exe` con **`1040 checks, 0 failed`** (`exit 0`).

### Puertas de hardware PS4 pendientes para avanzar a Fases 1–4 en consola
- Todo trabajo verificable de arquitectura, codecs, seguridad, pruebas unitarias y harness de aceptación en **host (`P0..P3` `PR-00..PR-23`) quedó cerrado**.
- Permanecen estrictamente **`PENDING_HARDWARE`** hasta contar con consola física en línea (y PKG `1.50+` compilado con toolchain OpenOrbis si se valida el fix C de carrera `503 busy`):
  1. **`100ciclosPS4`** sobre `pc/validate_lora_generation.py` (calidad/fugas tras 100 ciclos en `192.168.137.2`).
  2. **Tres especialistas LoRA reales compatibles** + mejora de calidad held-out vs modelo base (`§6`).
  3. **`LoRA x MTP` (`GARLIC_SPEC`)**, **perfil `4B 64 MiB`**, **durabilidad FS `P1-03` §5.6**.
  4. **Experimentos B (térmico), C (DS4), D/D5 (audio dúplex / captura)** y **`GPU-01..GPU-04`** (PS4 base / Slim / Pro por separado).
  5. **`P3-04..06`, `P3-09..11`, `P1-06`**: bloqueados a gates físicos (shader JIT, audio 3D, cámara, standby propio, framebuffer, kernel fusion tras perfil `GPU-04`).


---

## Cierre Hardware PS4 `1.49`: Gate `100ciclosPS4` PASS + Observación Fase 0 (`GPU-01` / `GPU-04`)

Con la PS4 física abierta en `192.168.137.2` (`1.49`, firmware `13.508.001`, `PS4 Pro hardware 0, Neo mode 0`, paquete `306fd694...812e20`), se ejecutó en exclusiva el gate **`100ciclosPS4`** y la observación sostenida inicial de **Fase 0**:

1. **Gate `100ciclosPS4` (`PASS`)**:
   - `pc/validate_lora_generation.py --cycles 100` terminó con **`exit 0`**, `complete=true`, **`100/100` ciclos** (`base_before -> adapter -> base_after`, `base_restored_count=100`, `adapter_text_differs_count=50`), **`403` checkpoints verificados**, **`arena_high_water` constante en `13107456` B**, `idle_wait_polls=315` (`/health` sync eliminó el `503 busy` de `1.49`), negativa `503 lora_spec_unvalidated` verificada, `restoration="verified"` y `cleanup_pending=[]`.
   - Evidencia preservada: [lora-reuse-100-149-hardware.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-reuse-100-149-hardware.json) y [LORA-REUSE-100-149-HARDWARE.md](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/LORA-REUSE-100-149-HARDWARE.md); raw report `build/hardware-s060/reuse-100-149-v2.json` (`sha256: dfd29d71...24ed17`) + postflight `reuse-100-149-v2-postflight.json` (`sha256: 7cd246e3...7debbb`).
2. **Observación sostenida Fase 0 (`GPU-01` + `GPU-04` base en `1.49`)**:
   - Arranque observado (`/data/ps4ai_log.txt` sanitizado en `ps4-boot-profile-149.json`): `4608 MiB` direct memory (`4494/4512 MiB` GPU usada + `16 MiB` arena LoRA = `4510/4512 MiB`), `338 MiB` Parakeet en flexible memory, `37 MiB` RAM libre (`30408704` B libres en flexible pool tras completar).
   - `10` corridas secuenciales `max_tokens=128` tras los `100` ciclos (`phase0-gpu-obs-149.json`): prompts de código **`42.21–45.91 tok/s`** (`78.0–82.3 %` aceptación MTP, `229–235 ms` GPU draft, `2505–2609 ms` GPU verify) y prosa **`35.60–37.92 tok/s`** (`54.1–58.5 %` aceptación MTP), sin degradación entre pasada 1 y pasada 2 (`+2.2 %..+4.9 %`) y cero fuga de flexible pool.
3. **Actualizado [ADAPTIVE-RUNTIME-PHASE0-AUDIT.md](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/ADAPTIVE-RUNTIME-PHASE0-AUDIT.md)**:
   - Cerrado `100ciclosPS4` = **PASS**; permanecen **`PENDING_HARDWARE`** 3 especialistas LoRA held-out, `LoRA x MTP`, compilación/instalación manual PKG `1.50+` (para validar en vivo `8865018`), `PS4 Slim`/`Pro`, lectura directa `SCLK` (`GPU-01..03`) y Experimentos B / C / D / D5.


---

## Cierre Waves 9–10: Regla Suprema Systemwide, OpenOrbis `1.50` local, `PR-24..PR-27` y mediciones PS4 `1.49` (Fases 1–4)

Desarrollo ejecutado directamente (sin ZCode ni AutoClaw) hasta completar el sprint en host, toolchain OpenOrbis y PS4 física `192.168.137.2` (`1.49`, paquete `306fd694...812e20`), aplicando la **Regla Suprema Systemwide** y manteniendo separación estricta **Medido / Calculado / Hallazgo negativo / PENDING_HARDWARE**.

### 1. Gobernanza, Skills y Tools creados o actualizados (Regla Suprema)
- **Regla global persistente**: creada [GEMINI.md](file:///C:/Users/RobertoQ/.gemini/config/GEMINI.md) en la raíz global de Antigravity (`~/.gemini/config/`), fijando el registro continuo en documentación viva (`Medido`/`Calculado`/`Hipótesis`/`Pendiente`) y la valoración activa de skills/tools deterministas con pruebas reales en cada cierre de fase/sprint.
- **Skill reconciliada**: actualizada [SKILL.md](file:///C:/Users/RobertoQ/.agents/skills/garlic-llm-sesion/SKILL.md) de `s011` a `s060` conservando íntegras todas las guardas (`CLOSE/INSTALL/LAUNCH/CLEAN` en cuarentena, no ELF a `9090`, no `--upload`, no `D:\GarlicLLM`, privacidad de claves/rutas y reglas PowerShell 5.1 / cache Zig).
- **Tools deterministas nuevos verificados con `unittest` (`tests/run.py`)**:
  - [pc/ps4_gpu_profiler.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/ps4_gpu_profiler.py) + [tests/ps4_gpu_profiler_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/ps4_gpu_profiler_test.py) (`GPU-01` drift y `GPU-04` context sweep no mutantes, recuperación exacta `{count, mean}` de `telemetry.c` y zero-secret leak).
  - [pc/lora_census_scanner.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_census_scanner.py) + [tests/lora_census_scanner_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_census_scanner_test.py) (decodificación de `chat/assets_{9b,4b}/model.idx`, cálculo exacto de bytes v2 previo a descarga de pesos y censo HF Hub read-only).
  - [pc/lora_quality_eval.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_quality_eval.py) + [tests/lora_quality_eval_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_quality_eval_test.py) (evaluación pareada `base_before -> activate -> adapter -> deactivate -> base_after` sobre suites `chart-qa` / `math-terse` + hot-swap directo `--swap-from` + staging/borrado FTP limpio).
  - [pc/expert_catalog_tool.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/expert_catalog_tool.py) + [tests/expert_catalog_tool_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/expert_catalog_tool_test.py) (catálogo Fase 4).
  - [pc/quant_sensitivity_planner.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/quant_sensitivity_planner.py) + [tests/quant_sensitivity_planner_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/quant_sensitivity_planner_test.py) (matriz `Calculado` Fase 3 `q4s`/`q3s`).

### 2. Commits locales en `main` (`git push` no ejecutado)
- **`e10158f`** — `build: verify OpenOrbis 9B/4B cross-compilation and fix lora.c sign-compare warning`:
  - Corregido `-Wsign-compare` en `chat/lora.c:82` (`(uint64_t)size > LORA_MAX_BIN`); comprobado OpenOrbis `-Wall` (`45/45` sin error) y `-Wextra -Werror` (`20/20` módulos portables).
- **`9ef0c21`** — `PR-24: GPU-01/04 profiler, LoRA census scanner, sparse import, quality eval and PS4 1.49 hardware receipts`:
  - Agregó `--allow-sparse-layers` opt-in en [pc/import_lora.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/import_lora.py) + [tests/import_lora_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/import_lora_test.py) (`8 tests OK`), alineando la herramienta PC con `chat/lora.c:465-521` que ya soporta bloques por subconjunto de capas, e incluyó los 5 recibos sanitizados de PS4/HF en `docs/validation/`.
- **`c162d5e`** — `PR-25/PR-26: portable Expert Library catalog, mixed-precision quant budget planner and host tools`:
  - **Fase 4 (`PR-25`)**: [chat/expert_catalog.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/expert_catalog.h), [chat/expert_catalog.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/expert_catalog.c), [tests/expert_catalog_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/expert_catalog_test.c) (`33 checks, 0 failed`, `-std=c99 -Wall -Wextra -Werror` en host y OpenOrbis).
  - **Fase 3 (`PR-26`)**: [chat/quant_budget.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/quant_budget.h), [chat/quant_budget.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/quant_budget.c), [tests/quant_budget_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/quant_budget_test.c) (`30 checks, 0 failed`, `-Werror` en host y OpenOrbis).
- **`da33f33`** — `PR-27: firewall-gated POST /v1/sidecar ingress, OpenAPI update and 1.50 version bump`:
  - Integrado `POST /v1/sidecar` desacoplado vía callback `api_sidecar_handle` ([chat/api.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.h), [chat/api.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.c)) con `Sidecar` + `Fw` protegidos por `sidecar_mu` en [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c) (default `403 Forbidden` fail-closed sin `/data/garlic_firewall.txt` + `/data/garlic_sidecar_clients.txt`, soporte `ping`/`capabilities`/`memory-query` puro CPU aislado de cola GPU), [openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json) actualizado (`11` rutas), versión 9B a **`1.50`** en [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py), y regresiones loopback en [tests/api_server_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_server_test.c) (`488 checks, 0 failed`). `tests/package_api_audit_test.py` (`8 tests OK`) preservado.

### 3. Evidencia medida en PS4 física `1.49` vs calculada (`Medido` vs `Calculado` / Negativos)
- **Medido (`GPU-04`, [gpu04-context-sweep-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu04-context-sweep-149.json), `15` corridas `45..6,384` prompt tokens)**:
  - Prefill escala de `0.617 s` (`45` tok, `13.70 ms/tok`) a **`66.332 s`** (`4,635` tok, `14.31 ms/tok`) y **`94.517 s`** (`6,384` tok, `14.81 ms/tok`); decode MTP alcanza **`51.036 tok/s`** (`repetitive` `100 %` accept -> `43.171` a `6,384` tok), **`47.068 -> 41.732 tok/s`** (`code` `88.41 %` accept) y **`30.918–33.541 tok/s`** (`prose` `43–50 %` accept), con `gpu_verify_share = 91.0–91.7 %` y `flexible_pool_available` constante en `30,408,704` B.
- **Medido (`GPU-01`, [gpu01-sustained-drift-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu01-sustained-drift-149.json), `24` corridas × `192` tok)**:
  - Q1 mediana **`40.460`** vs Q4 **`40.401 tok/s`** (**`-0.15 %`**, `code -0.08 %`, `prose -0.15 %`, `verify_ms/ciclo +0.12 %`, `flex_free_drift = 0` B): cero estrangulamiento térmico observable bajo carga sostenida multi-minuto tras barrido de `6,384` tokens.
- **Medido (Censo HF Hub read-only 9B + 4B, [lora-census-9b-4b-2026-11-23.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-census-9b-4b-2026-11-23.json))**:
  - De `30` repositorios `Qwen/Qwen3.5-9B`, **`1` compatible** en arena `16 MiB`: `glitch401/qwen3.5-9B-terse` (`r=1`, `down_proj`, `apache-2.0`, 5 capas dispersas `{18,20,22,24,26}`, `329,112` B safetensors -> **`163,916` B** convertido con SHA-256 `09bea535...`). De `30` `Qwen/Qwen3.5-4B`, **`2` compatibles** en arena `64 MiB` (`JeffGreen311/eve-qwen35-4b-solforg3` `66.2 MB`, `danterolle/vera-qwen35-4b-step400-adapter` `33.1 MB`). Los restantes fallaron por nombres `in_proj_*` divididos (`11`/`13`), regex/rutas (`3`/`6`), base distinta (`5`/`4`), rango fusionado `> 64` (`2`/`1`) o ausencia de `adapter_config.json`.
- **Medido (Calidad pareada y hot-swap en PS4 `1.49`)**:
  - **Eval 1 (`chart-qa-real`, [lora-quality-eval-chartqa-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-eval-chartqa-149.json))**: hallazgo neutral honesto — `7/10` (`0.70`) tanto en base como en adaptador (`0/10` respuestas divergentes en respuestas cortas numéricas, `10/10` restaurado, `14.45 tok/s` vs `18.27 tok/s`, `0.791x`).
  - **Eval 2 (Hot-swap directo `chart-qa-real -> qwen35-9b-terse` en `math-terse`, [lora-hotswap-2spec-terse-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-2spec-terse-149.json))**: sin `/deactivate` intermedio, transición de `13,107,456` B -> `arena_high_water = 13,271,552` B -> `used = 164,096` B (`chart-qa-real` liberado al instante), mejora de exactitud **`2/6 (33.3 %) -> 3/6 (50.0 %)` (`+16.67 %`)**, `6/6` divergentes, `6/6` base restaurada; hallazgo negativo en conteo total (`1010 -> 1039` tokens, `+2.87 %`, aunque `m05_speed` pasó de truncarse a `192` tok erróneos en base a resolver exacto en `157` tok con `qwen35-9b-terse`); velocidad `17.864 tok/s` Normal K0 vs `45.856 tok/s` Base+MTP (`0.3896x`). Postflight confirmado limpio (`idle`, `/v1/lora` vacío, cero `.lora.` en `/data`).
- **Calculado (no medido aún en GPU)**: [quant-matrix-9b-64mib.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s060/quant-matrix-9b-64mib.json) (`18 MiB/capa` ahorrados degradando `wgu+wdown` a `q3s` en capas DeltaNet de menor sensibilidad; `4` capas habilitan arena LoRA `64 MiB` en 9B).

### 4. Suite final, PKG local `1.50` y lecciones de toolchain
- **Build OpenOrbis local (sin `--upload`)**:
  - `IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (**9B `1.50`**): `41,353,216` B (`sha256: de5f1063e945f19a9bcc76ae03d2a416de00acf3bdb853e31d549b07782a49d7`).
  - `IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (**4B `1.17`**): `41,156,608` B (`sha256: 4f9b403360ae533a7d69a040820c577162460f69eee7383f103c2ce032b363d5`).
- **Regresión host completa**: `python tests/run.py` -> **`60/61 tests passed`** (`40/41` C + **`20/20` Python** incluyendo `pc/coding_battery.py`); único fallo = bloqueo Windows preexistente en `build/api_run_test.exe`, verificado independiente en `build/hardware-s060/api_run_test_verify_150.exe` (**`1040 checks, 0 failed`**).
- **Lecciones técnicas nuevas capturadas**:
  1. `zig cc -fsyntax-only` falla en Windows con `error: FileNotFound`; usar siempre `-c -o <obj>` con `ZIG_GLOBAL_CACHE_DIR`/`ZIG_LOCAL_CACHE_DIR` dentro de `build/`.
  2. `pc/coding_battery.py` compila C dentro de tempdirs con `timeout=30` s; bajo contención inicial de caché CRT de Zig puede expirar el timeout de compilación mientras standalone pasa en ~4 s.
  3. `chat/telemetry.c` emite `{count, mean, min, max, p50, p95}` (sin `sum`); el perfilador recupera la muestra individual con `(mean_a*count_a - mean_b*count_b)/(count_a - count_b)`.
  4. `chat/lora.c:465-521` admite nativamente bloques v2 sobre un subconjunto disperso de capas (`1 <= nblocks <= 32`), lo que permitió correr `glitch401/qwen3.5-9B-terse` (`5` capas `down_proj` en `164 KB`).

### 5. Siguiente punto exacto de reanudación (`PENDING_HARDWARE`)
1. Instalar manualmente en PS4 el paquete local **`1.50`** (`build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg`, actualizado en Wave 11 con `PR-27` + `PR-30`, SHA-256 `2431b140...6ac448`) para validar en vivo: (a) desaparición de la carrera `503 busy` (`8865018`), (b) `POST /v1/sidecar` (`403` fail-closed y `200` con fixture `/data/garlic_firewall.txt` + `/data/garlic_sidecar_clients.txt`) y (c) cero fragmentación en swap directo sin `/deactivate` gracias a `PR-30`.
2. Validar **`LoRA x MTP`**, **`Garlic LLM 4B` (`1.17`, SHA-256 `044ae0b9...8fa4600`, `64 MiB` arena con los `13` candidatos `4B` del censo v2)**, **PS4 Slim / Pro**, lectura de registros `SCLK`/C-state/GFX/SDMA, benchmark físico GCN de `q3s`, durabilidad FS `§5.6`, y **Experimentos B, C, D y D5**.

---

## Cierre Wave 11: Split `w_in` / Targets cualificados (`PR-28`), `3/3` LoRAs Apache-2.0 y `GPU-02` en PS4 `1.49` (`PR-29`), Asignador Dual (`PR-30`) y `1.50` local

Wave ejecutada directamente cerrando **`§6 #1` (`3/3` especialistas LoRA Apache-2.0 validados en PS4 física `1.49`)**, el experimento **`GPU-02` (`power-transitions`)**, la ampliación de compatibilidad HuggingFace **`PR-28`** (`in_proj_{qkv,z,b,a}` + rutas cualificadas por capa), la solución permanente en host/OpenOrbis a la fragmentación externa descubierta en consola (`PR-30`), y el refresco del catálogo Fase 4.

### 1. Commits locales en `main` (`git push` no ejecutado)
- **`97299fc`** — `PR-28: support split DeltaNet in_proj_* and layer-qualified target_modules with v2 HF census`:
  - Añadido soporte exacto para `in_proj_qkv | in_proj_z | in_proj_b | in_proj_a` sobre `[0..2*kd+2*vd+2*nvh)` con relleno cero a `delta_in` (`12352 -> 12416` en 9B `q4s`) y rutas cualificadas por capa en [pc/import_lora.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/import_lora.py) y [pc/lora_census_scanner.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_census_scanner.py) (`--scan-hf`), verificados con [tests/import_lora_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/import_lora_test.py) (`10 tests OK`, consumidor C real en `delta_in=16` y `delta_in=128`) y [tests/lora_census_scanner_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_census_scanner_test.py) (`4 tests OK`).
  - **Medido (Censo HF v2 `limit=60`, [lora-census-v2-2026-11-23.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-census-v2-2026-11-23.json))**: en **9B**, `REFUSED_TARGETS` bajó de `11` a **`0`** (`2` `COMPATIBLE_ARENA` incluyendo `nchapman/Qwen3.5-9B-Heretic-LoRA` `4,718,984` B + `2` `OVER_ARENA_IMPORTABLE` `QuantumCoder-9B` / `CTFAgent-9B`); en **4B**, los compatibles dentro de arena `64 MiB` saltaron de `2` a **`13`** (`REFUSED_TARGETS = 1`).
- **`66d0cb3`** — `PR-29: 3-LoRA hot-swap & ChainCheck-RAG eval, GPU-02 power transitions, 3-expert catalog and PS4 1.49 receipts`:
  - Extendidos [pc/lora_quality_eval.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_quality_eval.py) (`chaincheck-rag` 12 tareas `yesno`, `--swap-chain`, `--overflow-check-pair`, `--allow-defrag-deactivate`), [pc/ps4_gpu_profiler.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/ps4_gpu_profiler.py) (`--mode power-transitions`), [pc/expert_catalog_tool.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/expert_catalog_tool.py) (`--eval-receipt`, `--fingerprint`, `--sanitized-out`) y sus tests (`tests/{lora_quality_eval_test,ps4_gpu_profiler_test,expert_catalog_tool_test}.py`).
- **`cbdcc7c`** — `PR-30: dual-ended tail split in lora_arena_alloc to prevent midpoint fragmentation on mixed LoRA rings`:
  - Actualizado `lora_arena_alloc` en [chat/lora.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/lora.c) para ubicar asignaciones pequeñas (`need < size/4`) al final de bloques libres de cola (`off > 0 && off + bytes == size`), evitando segmentar `[0..rest)`; añadido `test_arena_dual_ended_ring` en [tests/lora_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_test.c) (`25` ciclos `12.50 -> 0.16 -> 6.25 -> 0.16 -> 12.50 MiB` sin fragmentación, `257 checks, 0 failed`, OpenOrbis `-Wextra -Werror` OK).

### 2. Resultados `Medido` en PS4 `1.49` vs negativos / `PENDING_HARDWARE`
- **Medido (`chaincheck-judge` pareado, [lora-quality-eval-chaincheck-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-eval-chaincheck-149.json))**:
  - `ThakiCloud/ChainCheck-Judge-Qwen3.5-9B-LoRA` (Apache-2.0, `sha: e9bf063e...aeb88`, `r=8` `wqkv+wo`, `6,553,760` B / arena `6,553,856` B, SHA-256 `3af54896...126d12`) en `chaincheck-rag` (`12` tareas 2-hop): `base_before = 11/12` (`0.9167`), `adapter = 11/12` (`0.9167`, delta `0.0`), `base_after = 11/12`, **`adapter_diverged_from_base = 2`** (`cc08` corregido `'yes'->'no'`, `cc09` regresado `'no'->'yes'`), `base_exact_restored = 12/12`, `15.752 tok/s` vs `18.087 tok/s` base (`0.8709x`), `used = 0` tras desactivar.
- **Medido (Swap rotativo `3/3` + fragmentación real `1.49` + overflow guard, [lora-hotswap-3spec-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-3spec-149.json))**:
  - Cadena `[chart-qa-real, qwen35-9b-terse, chaincheck-judge, qwen35-9b-terse]` × `2` ciclos (`8` saltos): `all_hops_dispatched = true`, `all_reentries_repeatable = true`, `arena_high_water = 13,271,552` B, `base_exact_restored = 3/3`, `post_deactivate_used = 0`, FTP `6/6` limpios (`errors: []`). Throughput Normal K0 por especialista: `chart-qa-real 14.65–14.66 tok/s`, `chaincheck-judge 15.76–15.77 tok/s`, `qwen35-9b-terse 18.25–18.29 tok/s`.
  - **Hallazgo negativo / arquitectónico en `1.49`**: en el primer intento directo sin `/deactivate` (y capturado en Hop 5), el asignador first-fit de `1.49` ubicó `qwen35-9b-terse` (`0.16 MiB`) en `[6.25..6.41 MiB)` tras `chaincheck-judge` (`[0..6.25)`), partiendo `16 MiB` en dos huecos (`6.25 + 9.59 MiB < 12.50 MiB`) y devolviendo `HTTP 409: "the allocator refused the reservation"` al reentrar `chart-qa-real`. Recuperado limpiamente con `--allow-defrag-deactivate` (`defrag_fallback_count = 1`) y resuelto en código mediante `PR-30` para `1.50+`.
  - **Guarda de desbordamiento fail-closed**: `chart-qa-real` (`13,107,456` B) activo + intento de activar `chaincheck-judge` (`6,553,856` B) devolvió **`HTTP 409`** (`"staging needs 6553856 bytes and the budget has 3669760 left"`), preservando `active = "chart-qa-real"`, `used = 13,107,456` B e inferencia idéntica (`sha256: 617531b4fec3488c`).
- **Medido (`GPU-02 power-transitions`, [gpu02-power-transitions-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu02-power-transitions-149.json))**:
  - `warm_baseline` (`4` corridas `64/32`): `2,088.7 ms`, `46.477 tok/s`. Tras pausas de `2, 5, 15, 30 s`: `cold_minus_warm` mediana **`+15.55 ms`** (`+0.74 %`), `prefill +0.7 ms`, `decode -1.35 ms`, `tok/s +0.048`, `flex_free_drift_bytes = 0` (`30,408,704` B), `transition_penalty_detected = false`. Registros hardware C-state/GFX/SDMA siguen `PENDING_HARDWARE`.
- **Catálogo Fase 4 (`3/3` validados, [expert-catalog-3spec-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/expert-catalog-3spec-149.json))**: `3` aceptados, `0` rechazados, `catalog_sha256: 64fc6933...18babb1`.

### 3. Paquetes locales `1.50` / `1.17` y suite final tras `PR-30`
- **Build OpenOrbis local (sin `--upload`, con `PR-27` + `PR-30`)**:
  - `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (**9B `1.50`**): `41,353,216` B, SHA-256 `2431b140c601eeb507a42a09661a9274f8a377e497ba0b383e0e9b100c6ac448`.
  - `build/chat/IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (**4B `1.17`**): `41,156,608` B, SHA-256 `044ae0b9d23f621f9f8353034cdf63e122a4bac7fe55e3532eeacbb3d8fa4600`.
- **Verificación tras el último cambio (`PR-30`)**:
  - `python tests/run.py`: **`59/61 tests passed`** (`40/41` C — único fallo `build/api_run_test.exe` bloqueo Windows preexistente; `19/20` Python — `pc/coding_battery.py` falló dentro de `run.py` por contención/Windows lock sobre `generated.exe`).
  - Ejecutados independientemente con **0 fallos** tras el último cambio:
    - `build/hardware-s060/api_run_test_verify_w11.exe`: **`1040 checks, 0 failed`**.
    - `build/hardware-s060/lora_test_w11.exe`: **`257 checks, 0 failed`**.
    - `python tests/package_api_audit_test.py`: **`Ran 8 tests in 1.169s OK`**.
    - `python pc/coding_battery.py --selftest`: **`PASS` (`CODING_BATTERY_RC=0`)**.
  - **Estado PS4**: el postflight posterior a la última escritura en consola confirmó `/health` `idle`, `/v1/lora` `used=0, active=null, entries=[]` y `FTP_LORA_LEFTOVERS: []`; en una comprobación read-only posterior `:8080` devolvió `ConnectionRefusedError (WinError 10061)` (la app/API fue cerrada en consola tras los ensayos).

---

## Cierre Wave 12: Emulación botón PS sin mando inalámbrico (`PR-31` + `usb-kbm-ps4` `330be46`), rutas CPU `/v1/experts` (`PR-32`) y `1.50`/`1.17` locales

Wave ejecutada directamente en ambos repositorios (`garlic-llm` + `usb-kbm-ps4`) para desbloquear la operación de PS4 sin DualShock 4 inalámbrico funcional (mapeo directo en rueda central del mouse, Windows/Super y `Pause/Break`) y avanzar `Garlic Adaptive Runtime` `1.50` con catálogo/router HTTP puro CPU.

### 1. Commits locales en `main` (`git push` no ejecutado)
- **`4346e6d`** (`garlic-llm`, **`PR-31`**) — `PR-31: add middle-mouse and Pause/Break PS-button triggers in native input`:
  - [chat/input_map.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/input_map.h), [chat/input_map.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/input_map.c): flanco `middle_pressed` en `InputFrame` (`buttons & 4`, compatible con giro de rueda `wheel`) y predicado `input_ps_button_held` (`modifiers & 136u || mouse_buttons & 4u || held[72]`, limpiado en desconexión o snapshot inválido).
  - [chat/input_usb.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/input_usb.h), [chat/input_usb.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/input_usb.c), [chat/ps_client.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ps_client.h), [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c): `input_usb_ps_held()` conectado a `ps_client_poll(...)` (`GPS1` hacia `Garlic-PS.elf`).
  - [chat/ui.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ui.h), [chat/ui.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ui.c): entrada `"Wheel / Win / Pause"` (`S_KB_PS`, 4 idiomas) en ayuda `F11`.
  - [tests/input_map_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/input_map_test.c) (`317 checks, 0 failed`), [tests/input_usb_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/input_usb_test.c) (`18 checks, 0 failed`).
- **`330be46`** (`usb-kbm-ps4`) — `kbm: map middle mouse click, Win/Super and Pause/Break to PS button`:
  - [core/include/xcp/kbm.h](file:///G:/Dev/Projects/GarlicLLM/usb-kbm-ps4/core/include/xcp/kbm.h), [core/src/kbm.c](file:///G:/Dev/Projects/GarlicLLM/usb-kbm-ps4/core/src/kbm.c), [ps4/kbm/main.c](file:///G:/Dev/Projects/GarlicLLM/usb-kbm-ps4/ps4/kbm/main.c): clic central del mouse (`r[0] & 4`) sostiene `XCP_BTN_PS` directamente (toque = Home, sostenido ~1.5 s = Menú rápido, activo incluso en modo `native_text`), manteniendo `F10` (`OPTIONS`) y moviendo el conmutador 2 s de `native_text` al acorde `clic central + derecho` (`(r[0] & 6) == 6`). Teclado `!native_text`: `F12` (`69`), `Pause/Break` (`72`) y `Win/Super` (`mods & 0x88`) emiten `XCP_BTN_PS`.
  - [tests/test_kbm.c](file:///G:/Dev/Projects/GarlicLLM/usb-kbm-ps4/tests/test_kbm.c), [docs/USB-KBM-EXPERIMENTAL.md](file:///G:/Dev/Projects/GarlicLLM/usb-kbm-ps4/docs/USB-KBM-EXPERIMENTAL.md), [docs/GARLIC-PS-SERVICE.md](file:///G:/Dev/Projects/GarlicLLM/usb-kbm-ps4/docs/GARLIC-PS-SERVICE.md): actualizada guía y nota explícita sin DS4 (`XCP_VDA_USER_SELECT` con teclado USB `Enter`, `USB-KBM.elf` o `AnyController.elf`; `sceMbusBindDeviceWithUserId` permanece desactivado por bloqueo observado).
  - Verificación en `usb-kbm-ps4`: `./build.sh test` (`109 tests, 702 checks, 0 failed` + selftests Python + `check_marker_contract.py` + `crt_policy_test.py` `3/3` + `elf_pages_test.py` `6/6`), `USB-KBM.elf` (`247,328` B) y `Garlic-PS.elf` (`237,536` B) `ELF page check PASS`. **`PENDING_HARDWARE`** validación física de `XCP_BTN_PS` (`OPEN-2`) y loader ELF independiente (`elfldr:9021`; puerto `9090` permanece en cuarentena).
- **`d911cf5`** (`garlic-llm`, **`PR-32`**) — `PR-32: expose CPU-only GET /v1/experts and POST /v1/experts/route with catalog JSON loader and OpenAPI 1.50`:
  - [chat/expert_catalog.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/expert_catalog.h), [chat/expert_catalog.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/expert_catalog.c): `expert_catalog_load_json` sin `malloc`, compatible con el esquema generado por [pc/expert_catalog_tool.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/expert_catalog_tool.py), validación fail-closed de fingerprint/SHA-256/targets/bounds (`expert_catalog_test.c`: `41 checks, 0 failed` con `-std=c99 -Wall -Wextra -Werror` en host y OpenOrbis).
  - [chat/api.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.h), [chat/api.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.c), [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c), [chat/assets/openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json): `experts_config()` carga opcionalmente `/data/garlic_experts.json`; `GET /v1/experts` y `POST /v1/experts/route` autenticados (bajo `LORA_LOCK()`, resumen Fase 3 `qb_plan` + selección/plan LRU Fase 4 sin bloquear cola GPU ni mutar pesos); `openapi.json` actualizado a `1.50` (`13` rutas); [tests/api_server_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_server_test.c) (`518 checks, 0 failed`).

### 2. Alternativas inmediatas sin mando inalámbrico (sin depender de payloads)
1. Cable micro-USB de datos conectado directo del DS4 a PS4 + reset por botón pinhole trasero del DS4 (con reinicio o modo de enlace).
2. Teclado USB estándar nativo: tecla `Pause/Break` (acceso directo nativo en varios menús/screens) + flechas / `Enter` / `Esc`.
3. Control remoto del televisor vía **HDMI-CEC (HDMI Device Link)** (`Home/Menú`, flechas, `OK`, `Back`) cuando esté habilitado en Ajustes -> Sistema.
4. **PS Remote Play** o **Chiaki** desde PC/móvil (emula botón PS en pantalla/teclado si el emparejamiento previo está activo).
5. Cualquier mando USB cableado (Xbox 360 / Switch / genérico HID) vía `AnyController.elf` con un loader compatible.

### 3. Paquetes locales `1.50` / `1.17` y verificación final (`Medido` en host / `PENDING_HARDWARE` en consola)
- **Build OpenOrbis local (sin `--upload`, tras corrección JSON y antes del commit docs)**:
  - `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (**9B `1.50`**): **`41,353,216` B**, SHA-256 **`cf8a9c87ca000c55836e7d3dccd81103926f0491873169f98216d23cdbc8c52e`**.
  - `build/chat/IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (**4B `1.17`**): **`41,156,608` B**, SHA-256 **`4a652fbd2c684b5f65fbae07ced4cb6f1986f5d15241efb84edebbd21ee7fc00`**.
- **Suite tras el último cambio de código (`PR-32`)**:
  - `python tests/run.py`: **`60/61 tests passed`** (`40/41` C — único fallo `build/api_run_test.exe` bloqueo Windows preexistente; **`20/20` Python** incluyendo `pc/coding_battery.py` PASS).
  - Verificados independientemente en el mismo ciclo con **0 fallos**:
    - `build/hardware-s060/api_run_test_verify_w12.exe`: **`1040 checks, 0 failed`**.
    - `python tests/package_api_audit_test.py`: **`Ran 8 tests in 1.599s OK`**.
    - `python pc/coding_battery.py --selftest`: **`PASS`**.

---

## Cierre Wave 13: Despliegue e inspección en vivo PS4 `1.50` (`PR-33`: `PR-30`, `8865018`, `/v1/sidecar`, `/v1/experts`) y Evaluador Fase 3 `q4`/`q3i` (`PR-34`)

Wave ejecutada directamente cerrando en consola física PS4 (`192.168.137.2`, fw `13.508.001`) todos los criterios pendientes de **`1.50`** tras la subida verificada (`cf8a9c87...c8c52e` -> `/data/pkg/Garlic-LLM.pkg`, `41,353,216` B, read-back FTP exacto) e instalación manual del propietario, más la caracterización offline de cuantización Fase 3 (`PR-34`).

### 1. Commits locales en `main` (`git push` no ejecutado)
- **`d62d8d9`** (`garlic-llm`, **`PR-33`**) — `PR-33: add 1.50 hardware validator and live PS4 1.50 receipts (zero 503 race, PR-30 12-hop direct swap, CPU routes)`:
  - [pc/validate_150_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_150_hardware.py), [tests/validate_150_hardware_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/validate_150_hardware_test.py): validador determinista para PS4 `1.50` con pruebas mock (`PASS` + control negativo `503 busy` + fuga en régimen estacionario vs reserva inicial libc), más recibos sanitizados (`PRIVACY_HITS = 0`).
- **`f2193a8`** (`garlic-llm`, **`PR-34`**) — `PR-34: add Phase 3 q4 vs q3i quantization distortion evaluator and baseline receipt`:
  - [pc/quant_error_eval.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/quant_error_eval.py), [tests/quant_error_eval_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/quant_error_eval_test.py), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py), [docs/validation/quant-q4-vs-q3i-host-eval.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/quant-q4-vs-q3i-host-eval.json): evaluador determinista de reconstrucción y proyección matvec (`q4` 4.5 bpw vs `q4_mse` 4.5 bpw vs `q3i` 3.5 bpw) reutilizando [pc/q4.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/q4.py), [pc/q3.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/q3.py) y [pc/quant_sensitivity_planner.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/quant_sensitivity_planner.py).

### 2. Resultados `Medido` en PS4 física `1.50` vs `Medido_Host` / `PENDING_HARDWARE`
- **Carrera post-200 `503 busy` (`8865018`) ELIMINADA (`0/160` en 2 corridas × 20 ciclos)**:
  - Corrida 1 (arranque en frío) + Corrida 2 (`steady-state`, [validate-150-hardware-2026-11-23.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-150-hardware-2026-11-23.json)): **`20` ciclos × `4` POSTs sin espera ni `/health` intermedio (`80` POSTs por corrida, `160` POSTs totales) con `http_503_busy_count = 0`**, `lora_activated = 20 = lora_retired = lora_freed` (`125–187 ms`).
- **Rutas CPU-only aisladas DURANTE decodificación GPU activa**:
  - Mientras `/health` reportaba `api_job_state = "running"` (`saw_running_state = true`, turno chat GPU `200` en `1,922–2,000 ms`), respondieron sin espera ni `503`: `GET /v1/experts` -> `200` (`15 ms`, `4510/4512 MiB`, `headroom_mib: 2`), `POST /v1/experts/route` -> `404 expert_not_found` (`0–16 ms`) y `POST /v1/sidecar` -> `403 sidecar_denied` (`0–31 ms`, fail-closed sin archivos de política; `401` sin key, `400 invalid_body`).
  - `GET /openapi.json` en consola confirmó `info.version = "1.50"` y `13` rutas; log de arranque read-only (`/data/ps4ai_log.txt`) confirmó teclado/mouse nativos (`opened 17171712` / `opened 460032`), `GPU memory used: 4494 of 4512 MiB` y `lora: arena reserved 16 MiB`.
- **Hallazgo real de memoria flexible en arranque en frío vs régimen estacionario**:
  - En el primer ciclo post-arranque de `1.50`, `flexible_pool_available` pasó una única vez de `33,554,432` B (`32 MiB`) a **`30,408,704` B (`-3,145,728` B)** — valor idéntico al estado estacionario observado previamente en `1.49` — y permaneció en **`30,408,704` B exactos (`0` B de deriva)** tanto en la corrida 2 completa (`validate_150_hardware.py`) como tras los `12` saltos + overflow de `PR-30`.
- **Asignador dual de arena `PR-30` CERRADO en hardware `1.50` (`0` fragmentación, [lora-hotswap-3spec-150-pr30.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-3spec-150-pr30.json))**:
  - Cadena `[chart-qa-real, qwen35-9b-terse, chaincheck-judge, qwen35-9b-terse]` × `3` ciclos (**`12` saltos directos sin `--allow-defrag-deactivate`**): **`defrag_fallback_count = 0`**, `all_hops_dispatched = true`, `all_reentries_repeatable = true`, `arena_high_water = 13,271,552` B, `median_hop_decode_tok_s = 16.874 tok/s`, guarda de desbordamiento `chart-qa-real + chaincheck-judge` -> `HTTP 409` fail-closed (`sha256` preservado), `3/3` base restaurada exacta, `post_deactivate_used = 0`, `ftp_cleanup.errors = []` (`6/6` borrados).
- **Fase 3 offline `q4` vs `q4_mse` vs `q3i` (`PR-34`, `Medido_Host_Sintetico_Con_Calculado_VRAM_PS4`, [quant-q4-vs-q3i-host-eval.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/quant-q4-vs-q3i-host-eval.json))**:
  - Reducción exacta de `-22.22 %` en bytes empaquetados (`4.5 -> 3.5 bpw`, `18.0 MiB` calculados por capa 9B `wgu+wdown`); en `gaussian_deltanet_mlp`, `q4` `21.35 dB` (`cos=0.996121`), `q4_mse` `21.663 dB` (`+0.313 dB`), `q3i` `15.713 dB` (`cos=0.985625`), mientras en `heavy_tail_outliers` `q3i` cae a `11.942 dB` (`cos_min=0.951852`), justificando mantener capas sensibles/full-attention en `q4s`. Rendimiento GCN de `q3s` sigue **`PENDING_HARDWARE`**.

### 3. Regresión host final y estado consola tras Wave 13
- `python tests/run.py`: **`62/63 tests passed`** (`40/41` C — único fallo `build/api_run_test.exe` bloqueo Windows preexistente; **`22/22` Python** incluyendo `validate_150_hardware_test.py`, `quant_error_eval_test.py` y `pc/coding_battery.py` PASS).
- Independientes con **0 fallos** tras el último código: `build/hardware-s060/api_run_test_verify_w13.exe` (**`1040 checks, 0 failed`**), `tests/package_api_audit_test.py` (**`Ran 8 tests in 1.295s OK`**), `pc/coding_battery.py --selftest` (**`PASS`**), `PRIVACY_HITS = 0`.
- Postflight PS4 `1.50` tras todas las pruebas: `/health` `idle`, `/v1/lora` `used=0, active=null`, `/v1/stats` `flexible_pool_available=30408704`, FTP `/data` `[]` `.lora.*`.
- **`PENDING_HARDWARE` remanente:** prueba física `USB-KBM.elf` / `Garlic-PS.elf` (`XCP_BTN_PS` y cargador ELF), `LoRA x MTP`, `4B` (`1.17`), `PS4 Slim / Pro`, lectura directa de registros `SCLK`/C-state/térmicos, benchmark GCN `q3s` mixto, durabilidad FS `§5.6`, fixture `/v1/sidecar` `200` y Experimentos B/C/D/D5.

---

## Cierre Wave 14: Escalado `GPU-04 x LoRA` en PS4 `1.50` (`PR-35`) + `LoRA x MTP` Verifier Opt-In y `POST /v1/experts/reload` en `1.51` local (`PR-36`)

### 1. Commits locales en `main` (`git push` no ejecutado)
- **`d3d89eb`** (`garlic-llm`, **`PR-35`**) — `PR-35: add GPU-04 LoRA context-scaling bench and measure live PS4 1.50`:
  - [pc/lora_gpu04_bench.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_gpu04_bench.py), [tests/lora_gpu04_bench_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_gpu04_bench_test.py), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py), [docs/validation/lora-gpu04-scaling-150.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-gpu04-scaling-150.json): benchmark determinista multi-contexto (`64, 512, 1024, 2048` objetivos -> `97, 674, 1359, 2727` prompt tokens reales) comparando `base_mtp_k2`, `base_normal_k0` (`/data/garlic_bench_mode.txt = "normal"`) y los 3 especialistas validados Apache-2.0 (`qwen35-9b-terse`, `chaincheck-judge`, `chart-qa-real`), con bracket estricto de limpieza en `finally` (desactivar LoRA, borrar `.lora.{bin,json}` por FTP y restaurar `/data/garlic_bench_mode.txt`).
- **`89a90e3`** (`garlic-llm`, **`PR-36`**) — `PR-36: wire LoRA into MTP spec_verify (opt-in 1.51) and add CPU-only POST /v1/experts/reload`:
  - [chat/engine.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/engine.c), [chat/engine_spec.inc](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/engine_spec.inc), [chat/spec_bench.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/spec_bench.h), [chat/spec_bench.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/spec_bench.c), [chat/api_run.inc](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api_run.inc): introduce `lora_delta_ex(..., is_decode)` y conecta los 6 dispatches batched `mmr` (`n = K+1`) dentro de `spec_verify()` (DeltaNet `b+2`/`b+7`, Full Attention `b+4`/`b+5`, MLP `mlp`/`mlp+1`). Agrega el modo opt-in fail-closed `SPEC_BENCH_LORA_SPEC_FIXED = 4` (`"lora_spec_fixed"` en `/data/garlic_bench_mode.txt`): rechaza `503 lora_spec_requires_adapter` si no hay LoRA activo, mientras que por defecto (`SPEC_BENCH_CONFIGURED`) las solicitudes LoRA siguen en `NORMAL` (`K=0`) y los modos spec no validados siguen rechazando con `503 lora_spec_unvalidated`.
  - [chat/api.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.h), [chat/api.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.c), [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c), [chat/assets/openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json), [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py): añade `POST /v1/experts/reload` CPU-only compartiendo `experts_load_file_into` (lectura de `/data/garlic_experts.json` y parsing fuera de `LORA_LOCK()`, swap atómico desde heap vía `calloc`, preservación fail-closed `400 invalid_experts_catalog` ante JSON corrupto); actualiza `openapi.json` a **`1.51`** (`14` rutas) y versión 9B por defecto en `build_chat.py` a **`1.51`** (`--4b` en `1.17`).
  - Ajustado [pc/lora_gpu04_bench.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_gpu04_bench.py) y [tests/lora_gpu04_bench_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_gpu04_bench_test.py) para `1.51+` (`api_lora_prefill_dispatches`/`api_lora_decode_dispatches`/`lora_spec_requests`, lectura de `rank`/`tensors` desde `/v1/lora` `entries[]` y flag opt-in `--include-lora-spec-fixed`), más pruebas en [tests/spec_bench_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/spec_bench_test.c), [tests/api_run_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_run_test.c) y [tests/api_server_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_server_test.c).

### 2. Resultados `Medido` en PS4 física `1.50` (`GPU-04 x LoRA`) vs `Medido_Host` (`PR-36`)
- **Medido en vivo PS4 `1.50` ([lora-gpu04-scaling-150.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-gpu04-scaling-150.json), `complete: true`, `PRIVACY_HITS: 0`, postflight `/health idle`, `used = 0`, `flexible_pool_available = 30,408,704 B` invariante con `0 B` de dispersión en las 20 corridas)**:
  - `base_mtp_k2` (`K=2` default): mediana decode **`46.618 tok/s`**, mediana prefill **`74.168 tok/s`** (`46.117 -> 45.306 tok/s`, escalado decode `-1.76 %` y prefill `-0.76 %` entre `97` y `2,727` prompt tokens reales; `spec_accept_ratio = 0.8056–0.8824`).
  - `base_normal_k0` (`K=0`): mediana decode **`25.482 tok/s`**, mediana prefill **`77.743 tok/s`** (escalado `-1.86 %` decode, `-2.41 %` prefill).
  - `qwen35-9b-terse` (`0.16 MiB` / arena `164,096 B`, rango 1): mediana decode **`18.072 tok/s`** (**`-28.87 %`** vs `base_normal_k0`, **`-61.07 %`** vs `base_mtp_k2`, escalado `-2.40 %`), prefill **`74.058 tok/s`** (+`3.93–5.86 %` ms/tok vs `base_normal_k0`).
  - `chaincheck-judge` (`6.25 MiB` / arena `6,553,856 B`, rango 16): mediana decode **`15.965 tok/s`** (**`-37.18 %`** vs `base_normal_k0`, **`-65.66 %`** vs `base_mtp_k2`, escalado `-1.56 %`), prefill **`72.806 tok/s`** (+`5.90–7.42 %` ms/tok vs `base_normal_k0`).
  - `chart-qa-real` (`12.50 MiB` / arena `13,107,456 B`, rango 32): mediana decode **`14.832 tok/s`** (**`-41.90 %`** vs `base_normal_k0`, **`-68.16 %`** vs `base_mtp_k2`, escalado `-1.85 %`), prefill **`71.948 tok/s`** (+`6.98–8.74 %` ms/tok vs `base_normal_k0`).
  - **Diagnóstico físico medido (`GPU-04`)**: el escalado temporal de `97..2,727` tokens es prácticamente plano en decode (`-1.56 %` a `-2.40 %`) y casi neutro en prefill (`~4–9 %` extra). Incluso a rango mínimo `r=1` (`164 KB`), el camino `Normal K0 + LoRA` pierde `-28.87 %` frente a `base_normal_k0` (`~11.1 ms/tok` de sobrecarga fija por lanzamiento/barrera de `192` kernels `lora_mv`), mientras que escalar a `r=16` y `r=32` añade otros `7.7–12.4 ms/tok` por tráfico HBM de `A/B`; además, la mayor caída frente a `base_mtp_k2` (`-61 %..-68 %`) proviene de mantener desactivado MTP (`K=0`), validando la necesidad de `PR-36` y la fusión futura de `k_lora_mv`. (Nota de observabilidad detectada en la corrida `1.50`: `/v1/stats` expone `api_lora_prefill_dispatches`/`api_lora_decode_dispatches`, no `lora_*`, y `/v1/lora` guarda `rank`/`tensors` dentro de `entries[]`; ambos corregidos en `pc/lora_gpu04_bench.py` en `PR-36` sin reescribir el recibo histórico `1.50`).

### 3. Paquetes locales `1.51` / `1.17` y regresión host final (`Medido_Host` / `PENDING_HARDWARE`)
- **Build OpenOrbis local (NO subido con `--upload`) tras `PR-36`**:
  - `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (**9B `1.51`**): **`41,353,216` B**, SHA-256 **`c53ab74ea7a79798dad2f12df589641ee712259631d406791b3b0498c6ee3761`**.
  - `build/chat/IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (**4B `1.17`**): **`41,156,608` B**, SHA-256 **`4dd7d93b0be70f7446ad0e3549e9f85b5da61bf42fadcf68b3851e9895ac6346`**.
- **Suite tras el último cambio de código (`PR-36`)**:
  - `python tests/run.py`: **`63/64 tests passed`** (`40/41` C — `spec_bench_test.c` `30 checks, 0 failed`, `api_server_test.c` `540 checks, 0 failed`, único fallo lock preexistente de Windows sobre `build/api_run_test.exe`; **`23/23` Python PASS** incluyendo `lora_gpu04_bench_test.py` `3 tests OK`).
  - Compilación y ejecución standalone `-Wall -Wextra -Werror` de `build/hardware-s060/api_run_test_verify_w14.exe`: **`1044 checks, 0 failed`**.
  - `python tests/package_api_audit_test.py -v`: **`Ran 8 tests in 1.267s OK`**; OpenAPI JSON verificada (`version=1.51`, `paths=14`).
  - `python pc/coding_battery.py --selftest`: primer intento en caché Zig fría falló `AssertionError` línea 159 (`--simulate` y re-ejecución con caché en `build/` pasaron **`PASS`**).
- **`PENDING_HARDWARE` remanente:** despliegue y validación en PS4 física de **`1.51`** (`lora_spec_fixed` `LoRA x MTP` + `POST /v1/experts/reload` + `openapi 1.51`), `USB-KBM.elf` / `Garlic-PS.elf` (`XCP_BTN_PS` y cargador ELF), `4B` (`1.17`), `PS4 Slim / Pro`, lectura directa de registros `SCLK`/C-state/térmicos, benchmark GCN `q3s` mixto, durabilidad FS `§5.6`, fixture `/v1/sidecar` `200` y Experimentos B/C/D/D5.

---

## Cierre Wave 15: Validación física PS4 `1.51` (`PR-37`: `/v1/experts/reload` + `LoRA x MTP` `1.97x–2.14x`) y Kernels Multi-CU Coalesced `lora_a`/`lora_b` (`PR-38` -> `1.52` / `4B 1.18` local)

### 1. Commits locales en `main` (`git push` no ejecutado)
- **`660257f`** (`garlic-llm`, **`PR-37`**) — `PR-37: validate PS4 1.51 live (experts reload + LoRA x MTP 1.97x-2.14x speedup + GPU-04 matrix)` + **`c73f6db`** (`fix(pc): default --sanitized-out to None in validate_151_hardware.py`):
  - [pc/validate_151_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_151_hardware.py), [tests/validate_151_hardware_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/validate_151_hardware_test.py), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py), [docs/validation/validate-151-hardware-2026-11-24.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-151-hardware-2026-11-24.json), [docs/validation/lora-gpu04-spec-151.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-gpu04-spec-151.json).
- **`9e9c442`** (`garlic-llm`, **`PR-38`**) — `PR-38: add multi-CU coalesced lora_a/lora_b GCN kernels and bump local 1.52 / 4B 1.18`:
  - [shaders/lora.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/shaders/lora.h), [shaders/chat.cl](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/shaders/chat.cl): añade `lora_a` (`n * rank` WGs × `256` hilos con suma paralela `group_sum` coalesced sobre `d_in`) y `lora_b` (`n * ceil(rows/256)` WGs × `256` hilos repartidos por las 18 CUs), compilados con Zig OpenCL `gfx701` en [chat/assets_9b/kernels.bin](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets_9b/kernels.bin) (`134` kernels, `415,556` B código) y [chat/assets/kernels.bin](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/kernels.bin) (`88` kernels, `296,584` B código — primera vez que `4B` incluye `lora_mv`/`lora_mvr`/`lora_a`/`lora_b`).
  - [chat/engine.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/engine.h), [chat/engine.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/engine.c): carga `k_lora_a`/`k_lora_b`, reserva `e->lora_dots` (`8,192` B scratch GPU) y despacha `lora_a + lora_b` en `lora_delta_ex` (preservando fallback `lora_mv`/`lora_mvr`).
  - [chat/assets/openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json) (`version: "1.52"`, `14` rutas), [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py) (9B `1.52`, `--4b` `1.18`), [tests/lora_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_test.c) (`test_lora_ab_split_sim` con equivalencia `< 1e-4` frente a `lora_delta_ref`, `485 checks, 0 failed`).

### 2. Resultados `Medido` en PS4 física `1.51` (`PR-37`)
- **Subida y despliegue verificados por propietario**: `/data/pkg/Garlic-LLM.pkg` (`41,353,216` B, SHA-256 `c53ab74ea7a79798dad2f12df589641ee712259631d406791b3b0498c6ee3761`, `MATCH=True`), ejecutando `OPENAPI: 1.51 14` en `192.168.137.2:8080`.
- **`POST /v1/experts/reload` y aislamiento CPU ([validate-151-hardware-2026-11-24.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-151-hardware-2026-11-24.json), `ok: True`, `PRIVACY_HITS: 0`)**:
  - `401` sin clave; `200 file_present=false, loaded=0` en vacío; tras subir catálogo `3/3` por FTP (`2,655` B), `200 loaded=3, rejected=0` (`16.0 ms`) y `POST /v1/experts/route` -> `200 selected="qwen35-9b-terse"` (`16.0 ms`).
  - Concurrente **durante GPU `running`** (`turno 200` `1,547.0 ms`): `GET /v1/experts` `200` (`16.0 ms`), `POST /v1/experts/route` `200` (`15.0 ms`), `POST /v1/experts/reload` `200` (`32.0 ms`, `loaded=3`).
  - Ante `/data/garlic_experts.json` corrupto: **`400 invalid_experts_catalog` fail-closed preservando `count=3`**, con restauración limpia posterior (`loaded=0`, archivo FTP restaurado a ausente).
- **Seguridad y aceleración `LoRA x MTP` (`lora_spec_fixed`) pareada**:
  - Guarda negativa sin LoRA activo: **`503 lora_spec_requires_adapter`** (`63.0 ms`).
  - Comparativa greedy pareada (`base_mtp_k2` `46.121 tok/s`):
    - `qwen35-9b-terse` (`r=1`): `18.206` -> **`35.812 tok/s`** (**`1.967x`**, `77.65 %` MTP base, `accept 0.833`, `exact 1/3`, `math` `'Answer: 157'`).
    - `chaincheck-judge` (`r=16`): `15.997` -> **`34.233 tok/s`** (**`2.14x`**, `74.22 %` MTP base, `accept 0.882`, `exact 2/3`).
    - `chart-qa-real` (`r=32`): `14.831` -> **`30.633 tok/s`** (**`2.0655x`**, `66.42 %` MTP base, `accept 0.833`, `exact 2/3`).
  - En los `4/9` casos divergentes (`prose_greedy` y `math` de `terse`) comparten prefijos exactos de `39–114` chars (empate numérico benigno `mmr` vs `mv`).
  - Hallazgo físico del heap flexible Orbis tras arranque frío `1.51`: en la primera corrida se midió una rampa progresiva `34,603,008 -> 33,554,432 -> 32,505,856 -> 31,457,280 -> 30,408,704` B seguida de `19` muestras planas en `30,408,704` B; ya en meseta, `validate-151-hardware` cerró con **`steady_flex_drift_bytes = 0`** (`span = 0` B).
- **Escalado `GPU-04 x LoRA x MTP` en `1.51` ([lora-gpu04-spec-151.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-gpu04-spec-151.json), `complete: True`, `64/512/1024` -> `97/674/1359` tokens reales, `flex_spread = 0`, `PRIVACY_HITS = 0`)**:
  - `base_mtp_k2` `46.809` | `base_normal_k0` `25.55 tok/s`.
  - `qwen35-9b-terse`: `18.102 tok/s` (`K0`, `d_dec=235`) -> **`36.85 tok/s`** (`lora_spec_fixed`, **`+44.23 %` vs base K0**, `d_dec=85–90`, `-62..64 %` dispatches).
  - `chaincheck-judge`: `15.979 tok/s` (`K0`, `d_dec=752`) -> **`33.585 tok/s`** (`lora_spec_fixed`, **`+31.45 %` vs base K0**, `d_dec=272–288`).
  - `chart-qa-real`: `14.813 tok/s` (`K0`, `d_dec=752`) -> **`31.651 tok/s`** (`lora_spec_fixed`, **`+23.88 %` vs base K0**, `d_dec=272–288`).

### 3. Paquetes locales `1.52` / `4B 1.18` y regresión final tras `PR-38` (`Medido_Host` / `PENDING_HARDWARE`)
- **Build OpenOrbis local (NO subido con `--upload`) tras `PR-38`**:
  - `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (**9B `1.52`**): **`41,353,216` B**, SHA-256 **`03c70ae598cdd8719d2b17cd22ee2f2d8dab23bb322e9cb0eacf79000e6fe61a`**.
  - `build/chat/IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (**4B `1.18`**): **`41,156,608` B**, SHA-256 **`519f5417f0f8e8c98d6378714231084b1441db1c4b275c1ae26c993c5f83926b`**.
- **Regresión tras último código C (`PR-38`) + último fix Python (`c73f6db`)**:
  - `python tests/run.py`: **`64/65 tests passed`** (`40/41` C — `lora_test.c` **`485 checks, 0 failed`**, único fallo lock preexistente `build/api_run_test.exe`; **`24/24` Python PASS**, re-ejecutado `tests/validate_151_hardware_test.py` `OK` tras `c73f6db`).
  - Standalone `api_run_test_verify_w15_v2.exe` (`-Wall -Wextra -Werror`): **`1044 checks, 0 failed`**.
  - `tests/package_api_audit_test.py`: **`Ran 8 tests in 1.155s OK`**; `pc/coding_battery.py --selftest`: **`PASS`**.
### OLA 16 — `PR-39` (verificación live PS4 `1.52` `lora_a`/`lora_b`) y `PR-40` (`1.53` local: `LoRA x MTP` por defecto + `POST /v1/sidecar/reload`, sin `--upload`)
- **`PR-39` (`50e5933`) — Medido live en PS4 física (`1.52`, postflight limpio: `/health idle`, `/v1/lora used=0`, `PS4_LEFTOVERS: []`, `PRIVACY_HITS: 0`):**
  - Se generalizó [pc/validate_151_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_151_hardware.py) (`--expected-version`, `--sanitized-out`, [tests/validate_151_hardware_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/validate_151_hardware_test.py) `Ran 1 test in 9.087s OK`) y se validó **`1.52`** en hardware real:
    - [validate-152-hardware-2026-11-24.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-152-hardware-2026-11-24.json): `V152_OK=True`, `FLEX_DRIFT=0` (rampa inicial `4,194,304` B hasta `30,408,704` B y deriva estacionaria `0`), `BASE_MTP=45.852 tok/s`. Con `lora_a`/`lora_b` coalesced multi-CU: `qwen35-9b-terse` (`k0=25.828`, `spec=48.264` = `105.26 %` base MTP, `acc=0.882`, `exact=2/3`), `chaincheck-judge` (`k0=25.05`, `spec=47.847` = `104.35 %`, `acc=0.882`, `exact=2/3`), `chart-qa-real` (`k0=25.207`, `spec=45.017` = `98.18 %`, `acc=0.833`, `exact=2/3`).
    - [lora-gpu04-spec-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-gpu04-spec-152.json) (`97, 674, 1359` tokens reales; `G04_152_COMPLETE=True`, `flex_spread=0` en las 8 configs): `base_mtp_k2` `47.094` dec / `76.415` pf, `base_normal_k0` `26.148` dec / `79.307` pf. En `K=0`, los 3 adaptadores prácticamente igualaron a base (`26.017`, `25.865`, `25.67 tok/s`; `-0.5 %..-1.83 %` vs `base_normal_k0`), y con `lora_spec_fixed` alcanzaron **`47.878`** (`+83.1 %` vs `base_normal_k0`, `-0.14 %` vs MTP, `d_dec=235->85`), **`47.036`** (`+79.88 %`, `-1.87 %`, `d_dec=752->272`) y **`46.352 tok/s`** (`+77.86 %`, `-1.78 %`, `d_dec=752->272/288`).
    - [lora-quality-math-terse-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-math-terse-152.json) (`math-terse`, `--max-tokens 192 --seed 17` en `qwen35-9b-terse`): `1/6 (0.1667)` base -> `3/6 (0.5)` con adaptador (**`+33.33 %`**), `quality_improvement_demonstrated=true`, `base_exact_restored=6/6`, `adapter_median_tok_s=25.449`, `post_deactivate_used=0`, `ftp_cleanup.errors=[]`.
- **`PR-40` (`7c72863`) — Integración `1.53` local (`Medido_Host`, sin `--upload`, `PENDING_HARDWARE` en consola):**
  - [chat/api.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.h), [chat/api.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.c), [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c), [chat/api_run.inc](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api_run.inc), [chat/assets/openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json) (`version: "1.53"`, `15` rutas) y [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py) (`9B 1.53`, `4B 1.18`): promueve `LoRA x MTP` (`SPEC_BENCH_LORA_SPEC_FIXED`) como predeterminado bajo `#ifdef GARLIC_SPEC` con kill-switch `/data/garlic_lora_spec.txt` (`'0'` = off) preservando `/data/garlic_bench_mode.txt = "normal"` y las guardas `503 lora_spec_requires_adapter` / `503 lora_spec_unvalidated`; añade **`POST /v1/sidecar/reload`** CPU-only (`calloc`, lectura fuera de lock, `memset` en secretos y rechazo fail-closed `400 invalid_firewall_policy`).
  - Regresión host: `OPENAPI: 1.53 15 True`, [tests/package_api_audit_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/package_api_audit_test.py) (`Ran 8 tests in 1.273s OK`), `pc/coding_battery.py --selftest` (`PASS`), `build/hardware-s060/api_run_test_verify_w16.exe` (`-std=gnu99 -Wall -Wextra -Werror`, `1047 checks, 0 failed`), [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py) (`64/65`: `40/41` C con `api_server_test.c` `563` y `lora_test.c` `485` checks en `0 failed`, único fallo preexistente de bloqueo Windows en `build/api_run_test.exe`; `24/24` Python `PASS`).
  - PKGs locales (`NO --upload`): `IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (`9B v1.53`: `41,353,216` B, SHA-256 `d0bbce5459fe21bfd3c00a6f13ec220f67b5486cb1361e565bbfdc9d58ddb4c2`) e `IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (`4B v1.18`: `41,156,608` B, SHA-256 `d7c89147ae18a8546243c5538c2004004a6940bd9675d67e6e79c6282d683da7`).

### OLA 17 — `PR-41` (`9053d01`), `PR-42` (`c984a9f`) y `PR-43` (`8c9beb7`): Compuertas `3/3` calidad + 12 saltos `LoRA x MTP` en PS4 `1.52`, `1.53` endurecido y SDK sidecar alineado
- **`PR-41` (`9053d01`) y `PR-43` (`8c9beb7`) — Medido live en PS4 física `1.52` bajo `--adapter-bench-mode lora_spec_fixed` (postflight limpio: `/health 200 idle`, `/v1/lora used=0`, `LEFTOVERS=[]`, `BENCH_MODE=None`, `PRIVACY_HITS: 0`):**
  - Se extendió [pc/lora_quality_eval.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_quality_eval.py) con `--adapter-bench-mode {normal,lora_spec_fixed}`, métricas especulativas (`spec_cycles`, `spec_proposed`, `spec_kept`, `spec_accept_rate`) y restauración garantizada de `/data/garlic_bench_mode.txt` antes de `/deactivate` y en `finally:` ([tests/lora_quality_eval_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/lora_quality_eval_test.py) `Ran 2 tests in 12.706s OK`):
    - [lora-quality-math-terse-spec-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-math-terse-spec-152.json) (`qwen35-9b-terse`, `--max-tokens 192 --seed 17`): `1/6 (0.1667)` base -> `3/6 (0.5)` LoRA (**`+33.33 %`**), `6/6` divergentes, `6/6` restauración exacta, mediana `46.324 tok/s` (`0.9804x` de Base MTP `47.248`), aceptación `0.838`.
    - [lora-quality-chaincheck-spec-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-chaincheck-spec-152.json) (`chaincheck-judge`, `--max-tokens 8 --seed 42`): paridad `11/12 (0.9167)`, `2/12` divergentes, `12/12` restauración exacta, mediana `17.977 tok/s` (`0.9814x` vs Base MTP `18.317`, respuestas cortas `1` token EOS).
    - [lora-quality-chartqa-spec-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-chartqa-spec-152.json) (`chart-qa-real`, `--max-tokens 64 --seed 17`): paridad `7/10 (0.7)`, `10/10` restauración exacta, mediana `18.265 tok/s` (`0.9907x` vs Base MTP `18.437`, aceptación `0.1429` en extracciones cortas).
    - [lora-hotswap-3spec-spec-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-3spec-spec-152.json) (`3` ciclos × `4` saltos, `--seed 42`): **`12/12`** saltos directos con `defrag_fallback_count=0`, `all_hops_dispatched=true`, `all_reentries_repeatable=true`, `overflow_guard_passed=true` (`409` fail-closed), `qwen35-9b-terse` **`47.503–47.985 tok/s` (`acc=0.9111`)**, `base_exact_restored=3/3`.
- **`PR-42` (`c984a9f`) — Endurecimiento `1.53` y validador [pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py) (`Medido_Host`, sin `--upload`, `PENDING_HARDWARE` en consola):**
  - En [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c): limpieza garantizada de `tok_sb` (`sb_scrub_free`) en los 3 retornos de `api_sidecar_handle()`, guardia `503 sidecar_unavailable` si `!sidecar_ready` en `api_sidecar_reload()` y limpieza `sidecar_free_staging` con `memset` en `next_sc` en todas las rutas.
  - Nuevos [pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py) y [tests/validate_153_hardware_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/validate_153_hardware_test.py) añadidos a [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py): `validate_153_hardware_test.py` (`Ran 1 test in 4.176s OK`), [tests/package_api_audit_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/package_api_audit_test.py) (`Ran 8 tests in 1.249s OK`), `pc/coding_battery.py --selftest` (`PASS`), `build/hardware-s060/api_run_test_verify_w17.exe` (`-std=gnu99 -Wall -Wextra -Werror`: `1047 checks, 0 failed`) y `python tests/run.py` (**`65/66`**: `40/41` C con el único fallo de enlace por bloqueo Windows preexistente en `build/api_run_test.exe`; **`25/25` Python PASS**).
  - PKGs reconstruidos localmente (`NO --upload`): `IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (`9B v1.53`: **`41,353,216` B**, SHA-256 **`d212b079bb7563c56bbb0f36fa84b6e14eec73e33960954f196777dfe95de802`**) e `IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (`4B v1.18`: **`41,156,608` B**, SHA-256 **`9013d8a3d4914924a6299e32198fd47145c0269a96d5304d6a5ecc6485d1d866`**).
- **`PR-43` (`8c9beb7`) — Alineación de [pc/sidecar_sdk.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/sidecar_sdk.py) al contrato real PS4 (`Medido_Host`):** parámetro `api_key` opcional para header `Bearer` junto con `"token"` en cuerpo JSON, redacción dual en errores/`__repr__`, operaciones `"memory-query"` / `"event-emit"` y `client.reload()` sin reintento silencioso ([tests/sidecar_sdk_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/sidecar_sdk_test.py): `Ran 5 tests in 2.760s OK`).

- **`PENDING_HARDWARE` remanente:** despliegue y validación en PS4 física de **`1.53`** (`LoRA x MTP` activo por defecto + kill-switch `/data/garlic_lora_spec.txt` + `POST /v1/sidecar/reload` + fixture `/v1/sidecar` `200`, listos en [pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py)), **`4B 1.18`** con LoRA, `USB-KBM.elf` / `Garlic-PS.elf` (`XCP_BTN_PS` y cargador ELF), `PS4 Slim / Pro`, lectura directa de registros `SCLK`/C-state/térmicos, benchmark GCN `q3s` mixto, durabilidad FS `§5.6` y Experimentos B/C/D/D5.
