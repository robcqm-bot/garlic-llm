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
