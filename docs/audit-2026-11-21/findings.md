# Auditoría de bugs — GarlicLLM (repo real) + paquete s048

## 0. Identificación, método e integridad

- **Objetivo primario:** repo real `G:\Dev\Projects\GarlicLLM\garlic-llm`.
  HEAD al iniciar la auditoría: `f6e250a2`; HEAD al cerrar: `a92b4818`.
  Los dos commits nuevos (`d3c43c7`, `a92b481`, autor `robcqm-bot`) tocan solo
  `docs/API-TRANSPORT.md`, `pc/package_api_audit.py`, `tests/package_api_audit_test.py`
  y `todo+s051.md`; **ningún archivo de `chat/` cambió** (hashes al cierre abajo).
- **Paquete de auditoría:** `build/external-audit-s048/validation` (baseline_head
  `1ad23c0b`). `python verify_manifest.py` → `39 exported files verified` (exit 0).
  El paquete quedó **atrás** del repo: s049/s050 ya corrigieron tres defectos del
  snapshot (§3); todos los hallazgos de §2 se validan contra el código real.
- **Disposición del proyecto (s052):** el repo revisó este informe (copia privada en
  `build/audit-fixes-s052/external-findings.md`, SHA256 a259536e…) y corrigió
  **GL-01…GL-05 en el commit `00aa2d8`** con implementación propia y verificación
  independiente; el cierre `0ca1866` registra las disposiciones en `todo+s052.md`.
  Dos premisas de mis artefactos quedaron corregidas por esa revisión (§2.2).
  HEAD al entregar: `0ca1866`, con cambios sin commitear de otra sesión en
  `chat/*` (parser/LoRA/tokenizer en curso; ver §5.6).
- **Restricciones respetadas:** solo host y loopback; sin consola, LAN, FTP,
  payloads ni despliegues; no se modificó el código auditado (los parches se
  aplicaron solo a copias en `garlic-s048-audit/verify/`).
- **Integridad (SHA256, verificados al cierre):**
  `chat/tokenizer.c 71B19428F3E70CDDF616040E58A222BB19EB6FAD74BAA6E57CF9D1BA3C1B46C3`;
  `chat/main.c 5AC58F110B7E42BE3DA2FC214DF583A177CA07419182BF185E0D40DC73B56656`
  (idéntico al `original_sha256` del MANIFEST);
  `chat/api.c 5E5D51B124656BA67293D1A08984F29CAEB075E27E2B9B667B352E02157ED6DC`;
  `chat/api_run.inc 8832D7176F18F9F9BE456299F13A902CDCFB08B10F3BC06B4730831DE2C039CE`;
  `chat/telemetry.c 7ECE4F9873E5104F04F540BFAC6BEF84F1B0C916580E6BD12C9111A2D38857BD`;
  `chat/lora.c 35FD9EEAD9DA7E26433F5321A3962CB96ACBF7E185A1447880612867F5C59636`
  (idéntico al MANIFEST).
- **Incidente de integridad durante la auditoría (declarado):** al generar los
  parches, un alias de PowerShell (`Rd` = Remove-Item) borró `chat/api.c` y mi
  copia `tokenizer.c.orig`; `chat/main.c` ya faltaba del working tree en ese
  momento (detectado con `git status`: ` D chat/main.c`). El árbol estaba limpio
  al inicio y ambos archivos están trackeados: se restauraron con
  `git checkout -- chat/main.c chat/api.c`, y sus SHA256 coinciden con HEAD y con
  el MANIFEST. No hubo cambio de contenido respecto de lo auditado.
- **Baseline medido (detalle en §8):** paquete s048: 7/7 PASS. Repo real: las 15
  suites C verdes (api_run_test: 975 checks, 0 failed — verificado como
  `api_run_test2.exe` por un lock externo sobre el nombre canónico) y 7/7 scripts
  Python verdes (zig 0.13 con `ZIG_GLOBAL_CACHE_DIR`). Soak oficial 300 s: PASS
  (17 726 requests, 0 fallos inesperados, 30 recuperaciones, 392 checks).

## 1. Resumen

| ID | P | Estado | Título | Archivo:línea |
|----|---|--------|--------|---------------|
| GL-01 | P2 | **confirmed** (repro antes/después); corregido upstream en `00aa2d8` | Pre-token >512 bytes pierde la cola en silencio | `chat/tokenizer.c:175-176, 206` |
| GL-02 | P3 | confirmed (lectura); corregido upstream en `00aa2d8` | Header de respaldo LoRA con `Content-Length: 36` fijo ≠ body real | `chat/main.c:2276-2283` |
| GL-03 | P3 | confirmed (lectura); corregido upstream en `00aa2d8` | Fallo de asignación del pool de parseo se responde 400 `invalid_body` (o 500 sin código) | `chat/api.c:184-190, 240-244` |
| GL-04 | P3 | confirmed (lectura); corregido upstream en `00aa2d8` | Nombre LoRA validado **después** de stat/read del filesystem | `chat/main.c:2124-2136, 2239` |
| GL-05 | P3 | latente/no alcanzable; guard agregado upstream en `00aa2d8` | `reply()` pasa a `api_send` un `h` de snprintf sin acotar | `chat/api.c:118-126` |
| GL-06 | P2 | **confirmed (medido) y corregido** | Timeouts de /health en loopback: costo de arranque del observador, no del servidor | `pc/bench.py:92-160` |

## 2. Hallazgos confirmados

### GL-01 — P2 — Pre-token >512 bytes pierde la cola en silencio

- **Estado:** confirmed. **Snapshot:** repo real HEAD `a92b4818`.
- **Archivo:línea / función:** `chat/tokenizer.c:175-176` (`bpe`: `uint32_t buf[512];
  if (n > 512) n = 512;`), `chat/tokenizer.c:206` (`tok_encode`: `i += l;`). Contrato:
  `chat/tokenizer.h:22` — "plain text (no special tokens) -> ids; returns the number
  of ids written (at most max)": no documenta ninguna cota por pre-token.
- **Precondiciones / trigger:** un texto con un pre-token (palabra, URL, base64,
  hash, path) de más de 512 bytes. Reproducción mínima: 600 letras sin espacios
  (`[^\r\n\p{L}\p{N}]?\p{L}+` produce un único pre-token de 600 bytes).
- **Esperado / observado / impacto:** esperado: los 600 bytes llegan al flujo de
  ids. Observado: `tok_encode` devuelve 512 ids y avanza `i += l` con `l = 600`:
  **88 bytes desaparecen sin error** y el prompt que ve el modelo difiere del
  enviado (chat y API comparten `tok_encode`). Sin crash.
- **Reproducción:** `garlic-s048-audit/repro/repro_tok512.c` (tokenizador falso sin
  merges: 1 id = 1 byte). Comandos en §8. Salida: `bytes=600 ids=512 lost=88` +
  `FAIL`, exit 1. Con el parche: `bytes=600 ids=600 lost=0`, `PASS`, exit 0.
  Frecuencia: 100 % determinista.
- **Causa raíz y parche:** buffer de pila fijo por pre-token + truncación silenciosa
  sin señal al llamador. Parche `0001-tokenizer-bpe-long-pretoken.patch`: buffer
  en heap cuando `n > 512` (fallback a la pila solo si `malloc` falla), liberado
  antes de retornar.
- **Regresión:** el propio repro (falla antes, pasa después).
- **Validación ejecutada:** `git apply --check` OK; compila con
  `gcc -std=c99 -Wall -Wextra` sin warnings nuevos; repro antes/después. Límite:
  no mide impacto en la calidad de respuesta; solo el caso >512 está afectado.

### GL-02 — P3 — Header de respaldo LoRA con longitud fija ≠ body real

- **Estado:** confirmed por lectura estática (la ruta es solo-consola: no hay
  harness de `main.c` en host y no hay SDK; repro dinámico no extraíble).
- **Archivo:línea / función:** `chat/main.c:2276-2283` (`lora_run_job`): si el `Sb`
  del header falla (`!head.p || head.oom`), se emite un header fijo con
  `Content-Length: 36` — pero ese 36 solo es correcto cuando el **body** también
  fue reemplazado por el body estático de OOM (`body.oom`, líneas 2266-2270).
  Si solo falló el header, el body válido tiene otra longitud.
- **Precondiciones / trigger:** OOM de heap al construir el header (asignación del
  `Sb`) con el `Sb` del body sano.
- **Esperado / observado / impacto:** esperado: `Content-Length` = longitud real
  del body. Observado: 36 fijo. Body más corto → el cliente espera bytes que no
  llegan (hasta el cierre); body más largo → el cliente lee 36 bytes y el JSON
  queda truncado/inválido. Sin crash; respuesta de control corrupta.
- **Reproducción:** no extraíble sin inyección de OOM en `main.c` (requiere SDK);
  se documenta el razonamiento y el parche.
- **Causa raíz y parche:** header alternativo hardcodeado. Parche
  `0002-lora-oom-header-real-length.patch`: cabecera en pila con `snprintf` y
  `%zu` sobre `body.n` (sin asignaciones, sin mismatch).
- **Regresión:** no hay test dinámico; la validación es `git apply --check` +
  revisión de tipos (`size_t`/`%zu`). **Implementado-sin-compilar** (falta el
  SDK/toolchain de PS4), como permite el spec.

### GL-03 — P3 — Fallo de asignación del pool de parseo mal clasificado

- **Estado:** confirmed por lectura + suite completa con el parche.
- **Archivo:línea / función:** `chat/api.c:184-190` (`serve_chat`) y
  `chat/api.c:240-244` (`serve_lora`). `api_chat_parse` señala un fallo de
  asignación con `err == NULL` (su contrato: "-1 con el motivo en err, una cadena
  fija, para la respuesta 400").
- **Precondiciones / trigger:** OOM al reservar el pool de `JNode`
  (`malloc(sizeof(JNode) * API_MAX_NODES)`) o al parsear.
- **Esperado / observado / impacto:** desde 1.41/1.42 toda falla de construcción
  responde 500 `out_of_memory` estático. Observado: `serve_chat` responde
  **400 Bad Request `invalid_request_error/invalid_body`** con mensaje
  "Out of memory."; `serve_lora` responde 500 `server_error` con `code: null`.
  El cliente y el monitoreo no pueden distinguir “pedido inválido” de “servidor
  agotado”; `api_rejected` sí cuenta. Sin crash.
- **Reproducción:** cubierto por la suite al aplicar el parche (los casos
  `check_http_oom` de `api_server_test.c` siguen pasando: 339 checks, 0 failed).
- **Causa raíz y parche:** ramas de error que no distinguen OOM. Parche
  `0003-api-oom-classification.patch`: si `err == NULL` (OOM) →
  `api_note_reject(); reply_oom(fd, 500, "Internal Server Error");` (mismo body
  estático y código `out_of_memory` que el resto de la API).
- **Regresión:** `api_server_test.c` completo contra el `api.c` parcheado:
  `339 checks, 0 failed` (incluye las inyecciones OOM de 1.41). Compilado y
  ejecutado (ver §8).

### GL-04 — P3 — Nombre LoRA validado después del acceso al filesystem

- **Estado:** confirmed por lectura estática.
- **Archivo:línea / función:** `chat/main.c:2124-2136` (`lora_stage_pair` arma
  `/data/%s.lora.json` y `/data/%s.lora.bin`, hace `stat` y `read_all`), llamado
  desde `chat/main.c:2239` (`lora_run_job`, nombre provisto por
  `POST /v1/lora/activate`). La validación `lora_name_ok` (sin `/`, sin `..`, sin
  punto inicial, `[A-Za-z0-9._-]`) vive en `chat/lora.c:209-219` y se aplica
  recién dentro de `lora_stage` (`chat/lora.c:247-253`).
- **Precondiciones / trigger:** clave API válida y `{"name": "../../app0/x"}` (o
  cualquier nombre con traversal) en `/v1/lora/activate`.
- **Esperado / observado / impacto:** esperado: rechazo antes de tocar el FS.
  Observado: se hace `stat` y se leen hasta 64 KiB (json) / 64 MiB (bin) de rutas
  arbitrarias con ese sufijo antes de rechazar. Sin escritura ni ejecución;
  lectura acotada + memoria temporal. Ataque con credencial; impacto bajo.
- **Reproducción:** estática (no hay filesystem `/data` en host).
- **Causa raíz y parche:** orden de validación. Parche
  `0004-lora-name-before-fs.patch`: `lora_name_ok(name)` al entrar en
  `lora_stage_pair` (la función ya existe y está exportada en `chat/lora.h:146`).
- **Regresión:** `git apply --check` + revisión; **implementado-sin-compilar**
  (main.c, SDK de PS4).

### GL-05 — P3 — `reply()` pasa un `h` sin acotar a `api_send` (latente, no alcanzable hoy)

- **Estado:** confirmado como defecto **latente**; **no alcanzable** con los
  llamadores actuales.
- **Archivo:línea / función:** `chat/api.c:118-126` (`reply`):
  `int h = snprintf(head, sizeof(head), ...)` y luego `api_send(fd, head, h)`.
  Si el header superara los 512 bytes, `h` sería mayor que el buffer y
  `api_send` leería fuera de la pila.
- **Por qué no es un hallazgo explotable:** todos los `reason`/`ctype` son
  literales cortos y `Content-Length` tiene ≤ 20 dígitos: el header máximo real
  ronda los 150 bytes. Se documenta como hazard para que un futuro llamador no
  lo convierta en bug. Fix de una línea (`if (h < 0 || (size_t)h >= sizeof(head)) return;`),
  sin parche separado para no ampliar el alcance.

## 2.1 GL-06 — P2 — Timeouts de /health en loopback: costo de arranque del observador, no del servidor (corregido)

- **Estado:** confirmed (medido) y corregido; regresión bajo carga real.
- **Snapshot:** repo real HEAD `a92b4818`. Síntoma registrado por el proyecto en
  `todo+s051.md:17-19` ("corrida final 21/22: bench.py falló por deadlines health
  en loopback") y en `build/audit-export-s051/tests-final.log:36-37,59-61`.
- **Archivo:línea (antes):** `pc/bench.py` — `read_health` con un único presupuesto
  de 2 s que cubría también el arranque del proceso hijo; `--health-probe` sin
  handshake. Contrato en `docs/API-TRANSPORT.md:265-277` ("One monotonic budget
  covers worker startup, DNS, connection, headers and body").
- **Medición (instrumentos en `garlic-s048-audit/diag/`):**
  - Reposo (n=30): round-trip mediana **0.382 s** (p95 0.441); sonda HTTP interna
    mediana **0.034 s** → ~0.35 s del presupuesto era arranque del intérprete.
  - 8 busy-loops en 4 vCPU: **27/30 sondas matadas** al presupuesto de 2 s; con
    el hijo ya separado, arranque mediano ~3.1 s y máximo 4.7 s (total mediano
    3.5 s, máximo 5.06); la sonda interna siguió en 0.3-0.6 s.
  - Selftest con el código anterior bajo esa carga: **FAIL ×2** (todos los casos
    health con `health_deadline_exceeded`; drips con `socket closed: False`),
    idéntico al log de s051 — es decir, el fallo intermitente era reproducible.
- **Esperado / observado / impacto:** esperado: `/health` en loopback responde en
  milisegundos. Observado: el servidor responde rápido, pero el presupuesto se
  agota antes de que el hijo llegue a sondear; el padre lo mata y el stub ve un
  RST. Impacto: el reporte del benchmark registra diagnósticos falsos (y el
  selftest falla) sin que haya nada roto en la API.
- **Causa raíz:** presupuesto único que incluye el arranque del proceso Python en
  Windows (imports de `http.server`, `unittest.mock`, `urllib`), sensible a la
  carga de CPU; el HTTP de `/health` era 5-20× más rápido.
- **Corrección (parche `0005`):** dos fases. El hijo imprime `{"ready": true}`
  antes de sondear; el padre espera el ready con un margen de arranque acotado
  (15 s por defecto, registrado en `health_startup_allowance_seconds`) y aplica
  el presupuesto de intercambio de 2 s recién ahí. Errores separados
  `health_startup_exceeded` / `health_deadline_exceeded`; mata y recolecta en
  ambos casos. `docs/API-TRANSPORT.md:265-283` actualizado al contrato nuevo.
- **Verificación:** `pc/bench.py --selftest`: reposo ×5 PASS; 4 hogs ×2 PASS;
  **8 hogs ×2 PASS (antes: FAIL ×2)**; `git apply --check` forward/reverse OK.
- **Límites:** la carga sintética es 2× oversubscription en 4 vCPU; el margen de
  15 s sigue siendo finito (un intérprete colgado se mata). El comportamiento de
  `/health` en la consola no cambia: el arreglo es del observador del benchmark.

## 2.2 Disposición del proyecto (s052) y correcciones a mis artefactos

El proyecto contrastó este informe contra `a92b481`, reprodujo cada hallazgo y publicó
`00aa2d8` ("Fix long-token truncation, LoRA framing and pool OOM classification")
con su propia implementación y regresiones:

- **GL-01 (tokenizer):** pila ≤ 512; scratch de salida para piezas largas que caben;
  heap solo si `n > max`; si ese heap falla devuelve exactamente `max` byte-IDs.
  Rechaza BPE alternativo bajo OOM. `tokenizer_test.c`: 32 936 checks (longitudes
  511/512/513/600/15000, UTF-8, multi-pieza, merges, heap, OOM, cap 0). Corrigieron
  además un borde relacionado: `start_turn` reservaba 8 ids y el sufijo puede ocupar 19
  (`chat_prompt.inc`, reserva 32 con canario de historial).
- **GL-02 (LoRA framing):** `api_reply_control` comparte header en stack y fallback
  estático sin reasignación; pruebas 200/409 con bodies de distintas longitudes.
- **GL-03 (pool OOM):** la reserva NULL ahora responde 500 `out_of_memory` en
  `serve_chat`, `serve_lora` y `api_job`; **separan el malloc del parse**: `api_chat_parse`
  no asigna ni señala OOM con `err == NULL` (mi premisa era imprecisa; el OOM real es
  `!pool`). Malformados siguen 400. Control negativo 404 checks/3 fallos → 404/0.
- **GL-04:** `lora_stage_pair` valida el nombre antes de `stat`/`read_all`, movida a
  `lora_files.inc` con harness de filesystem (33 checks).
- **GL-05:** guard de `snprintf` negativo/truncado con test de reason sobredimensionado.
- Verificación propia del proyecto: **24/24 suites PASS**, build 1.44 ELF/PKG PASS,
  exportador 8/8, extracción y soak 2 s PASS. Compilaron `main.c` con su toolchain
  (mi entorno no tenía el SDK).

**Dos correcciones a mis artefactos (aceptadas y verificadas):**

1. **Mi parche 0001 tenía un bug en su propio fallback OOM**: con `malloc` fallando
   dejaba `buf = NULL` y lo desreferenciaba. Reproducido aquí: con un shim de `malloc`
   que falla, el parche original termina con **exit 0xC0000005 (access violation)**
   (`repro_tok512_oom.c`), mientras el tokenizer original y el parche corregido
   devuelven 512 ids sin crash. El 0001 entregado quedó **regenerado con
   `if (!buf) { buf = stack; n = 512; }`** y verificado (normal 600 ids; OOM 512 ids,
   exit 0). Lección: todo parche con fallback necesita probar su propia ruta de fallo.
2. **Mi premisa de GL-03** (`api_chat_parse` señala OOM con `err == NULL`) era
   incorrecta: esa función no asigna; el OOM es la reserva del pool en el llamador.
   El parche 0003 funcionaba para el caso real (`!pool`), pero la implementación
   upstream es más clara. Estado: supersedido.

## 3. Duplicados / ya corregidos en el repo real (s048 → HEAD)

El snapshot s048 contenía defectos que s049/s050 ya corrigieron; **no se
re-reportan como hallazgos** (estado: duplicate):

1. `reply_json_error` no comprobaba `Sb.oom` → ahora usa `reply_oom`
   (`chat/api.c:134-142`, con `reply_oom` en 129-133); además `/v1/models` tiene su rama OOM (333-337).
2. `api_auth_ok` exigía "Bearer " exacto → ahora `ci_eq` (case-insensitive,
   `chat/api_proto.c:206`).
3. `api_message` no propagaba el OOM del rol/contenido → ahora devuelve -1 con
   `out->oom` (`chat/api_proto.c:442-465`).

## 4. Límites conocidos (del spec; NO se reportan como bugs)

- TCP EOF no distingue cierre grácil de `shutdown(SHUT_WR)`; half-close conservado.
- Datos entrantes pendientes pueden retrasar la detección de reset por peek.
- Prefill y pasos GPU son síncronos; no hay interrupción de kernel en vuelo.
- Tokens producidos ≠ bytes/tokens entregados.
- Memoria directa total es capacidad de pool, no memoria libre; snapshot no atómico.
- El SDK local declara mal el parámetro de memoria flexible; el adaptador usa el
  cast existente; ABI física no verificada en host.
- Tests host y soak no demuestran estabilidad GPU/PS4, ni fugas de heap/RSS.

## 5. Artefactos de entorno (NO son bugs del producto)

1. **zig `AppDataDirUnavailable`** al usar `toolchain/zig/zig.exe` sin directorio de
   caché: con `ZIG_GLOBAL_CACHE_DIR` (y `ZIG_LOCAL_CACHE_DIR`) apuntando a un
   directorio escribible, zig 0.13 compila y `coding_battery --selftest` pasa.
   `tests/run.py` no fija esa variable; en esta máquina el compilador de
   referencia falla sin ella (artefacto de entorno, no del código).
2. **Python embebido de AutoClaw aislado** (`python313._pth`): no agrega el
   directorio del script a `sys.path` y rompe `import api_soak` / `import run`.
   Con el Python 3.12 del sistema (`C:\Users\RobertoQ\AppData\Local\Programs\Python\Python312`)
   todo pasa. Artefacto del entorno, no del paquete.
3. **Lock externo sobre `build\api_run_test.exe`**: cuatro procesos zombis
   (`api_run_test.exe` ×3, `run_test_snap.exe`) de las 10:43–11:05 bloqueaban el
   build; se terminaron. El archivo siguió lockeado por una sesión externa; el
   test se verificó como `api_run_test2.exe`: **975 checks, 0 failed**.
4. **Sin sanitizers en Windows** (`run.py` los desactiva en `os.name == "nt"`).
   No se declara ASan/UBSan: no se usaron.
5. **gcc**: WinLibs POSIX UCRT 16.2 (PATH); zig 0.13.0 del proyecto como
   compilador de referencia cuando la caché está configurada.

## 6. Cobertura realmente revisada

**Lectura completa y análisis línea a línea:** `chat/api.c`, `api.h`,
`api_proto.c/.h`, `api_transport.c/.h`, `api_memory.c/.h`, `telemetry.c/.h`,
`api_run.inc`, `tokenizer.c/.h`, `sha256.c/.h`, `spec_control.c/.h`,
`spec_trace.c/.h`, `spec_bench.c/.h`, `firewall.c/.h`, `log_line.c/.h`,
`ps_client.c/.h`; bloques de API/LoRA/bench y hooks de chat de `chat/main.c`
(~2000-2330); ciclo de generación y validación de nombres de `chat/lora.c`;
`pc/patch_worker.py`, `pc/coding_battery.py`, `tests/run.py`,
`tests/api_server_test.c` (estructura y oráculo OOM), `tests/api_message_oom_test.c`.

**Revisado por muestreo/grep dirigido:** `chat/engine.c` (1723 líneas: `fail()`,
`weights_locate`, `read_file`, `engine_alloc`, rutas de error), `chat/ui.c` (solo
patrones de riesgo), `chat/speech_norm.c` (helpres de palabras), `chat/ui_run.inc`,
`chat/pyrun.c` (no), `pc/package_api_audit.py` (exportación), `pc/bench.py`
(selftest completo ejecutado).

**No auditado en profundidad (declarado):** `chat/engine.c` (núcleo numérico GPU,
más allá de las rutas citadas), `chat/ui.c` y `ui_run.inc` (UI), `shaders/*.h`
(kernels GPU, 184 KB), `chat/speech_norm.c`/`speech_text.c`/`tts_tok.c`/
`audio_out.c`/`voice_tts.inc` (TTS), `chat/pyrun.c`, `chat/py/mp/**`
(MicroPython vendorizado, fuera de alcance), `pc/convert_*.py`/`export_*.py`
(convertidores de datos), `pc/modal_*.py` (evaluación en la nube).

## 7. Positivos verificados (revisado y correcto)

- **Propiedad de jobs/FDs (api.c):** tickets monotónicos, `api_done` después del
  reply, cierre solo por el worker, cancelación en cola bajo `api_mu`, peek sin
  consumir el error, off/on sin cerrar el socket del job tomado. No se encontró
  doble free/close ni UAF.
- **Terminación de respuestas (api_run.inc):** `[DONE]` solo tras evento final
  sano; error estático SSE sin DONE; clasificación `disconnect`/`error`/`stopped`/
  `stop`/`length`; partición de prefill (`attempts` = suma de las 3
  distribuciones); `q[9]` con `SPEC_KMAX == SC_KMAX == 3`; `metrics[mode]` acotado
  a 0..3 por `spec_bench_parse_mode`; `eng.error` es buffer (nunca NULL).
- **api_proto.c:** reset por `memset` en cada parse; CL estricto (dígitos,
  ≤ 1 MiB, duplicados coherentes); `Transfer-Encoding` rechazado; obs-fold y
  espacios en nombres rechazados; auth overlong rechazada; `api_key_parse`
  (1..248 visibles, 1024 bytes, trim CR/LF/space); `api_ct_eq` constante.
- **api_memory.c:** `null` vs cero correcto (`invalid_value` con rc 0, cero
  flexible válido), extensión del objeto de telemetría consistente.
- **telemetry.c:** scratch de percentiles por instancia (`ranks[512]`),
  truncado de nombres a 27 bytes con lookup por nombre truncado, registro 48.
- **firewall.c:** política con NUL rechazada entera; glob de un `*` correcto;
  `fw_redact_ex` correcto incluso con patrones >10 bytes (el `size_t` “envuelve”
  pero la aritmética queda dentro del buffer; verificado a mano).
- **patch_worker.py:** gramática de rutas estricta (reservados Windows, symlinks,
  `..`), diffs solo de archivos regulares, `git apply --numstat/--summary/--check`,
  endpoint solo `http://127.0.0.1:PORT`, sin redirects/proxy, hash aprobado.
- **sha256.c:** FIPS correcto (lora_test cubre sha256: 136 checks).
- **spec_control.c:** validación completa (`sc_valid`), sintaxis decimal estricta,
  sin división por cero, ventana/anillo correctos.

## 8. Comandos ejecutados y resultados

| Comando | Resultado |
|---|---|
| `python verify_manifest.py` (paquete s048) | `39 exported files verified`, exit 0 |
| `python tests/run.py` (paquete, gcc) | 6/7 PASS; el único FAIL es `api_soak_test.py` por el Python embebido aislado (entorno) |
| `python tests/run.py` (paquete, Python 3.12) | **7/7 PASS** |
| `python tests/api_soak.py --seconds 300 --report build/external-audit/soak.json` | **SOAK PASS**: 300.266 s, 17 726 requests, 0 fallos inesperados, 30 restarts/recoveries/mock_chats/queued_resets, 392 checks 0 failed, `final_server_fds 0`, `open_clients 0`, `workers 3` |
| `python tests/run.py` (repo real, compilador de referencia zig) | 15 suites C FAIL de compilación por `AppDataDirUnavailable` (entorno); 6/7 Python |
| `python tests/run.py --compiler gcc` (repo real) | 20/22 PASS; fallos: `api_run_test.c` (lock externo al escribir el .exe) y `coding_battery.py` (zig sin caché) |
| `gcc ... tests/api_run_test.c ... -o build/api_run_test2.exe` + ejecución | **975 checks, 0 failed** |
| `ZIG_GLOBAL_CACHE_DIR=... python pc/coding_battery.py --selftest` | **PASS** (8 mock patches, C/Python) |
| `repro_orig.exe` (GL-01) | `bytes=600 ids=512 lost=88`, **FAIL**, exit 1 |
| `repro_fixed.exe` (GL-01 con parche) | `bytes=600 ids=600 lost=0`, **PASS**, exit 0 |
| `git apply --check` de los 4 parches | exit 0 los cuatro |
| Aplicar parches y comparar SHA256 con las copias corregidas | idénticos (3/3 verificables) |
| Compilar y correr `api_server_test` contra `api.c` parcheado | **339 checks, 0 failed** |
| `diag_health.py` (reposo, n=30) | total med 0.382 s / interno med 0.034 s (arranque ~0.35 s) |
| `diag_health.py --load 8` (código anterior) | 27/30 sondas matadas a 2 s (causa medida) |
| `bench.py --selftest` con 8 hogs, código anterior | **FAIL ×2** (`health_deadline_exceeded`, drips sin cierre) |
| `bench.py --selftest` con 8 hogs, parche 0005 | **PASS ×2** (drips 3.5-4.9 s) |
| `bench.py --selftest` con 4 hogs, parche 0005 | **PASS ×2** (55-66 s) |
| `bench.py --selftest` reposo, parche 0005 | **PASS ×5** (21-23 s) |
| `repro_tok512_oom.exe` con el 0001 original | **crash 0xC0000005** (fallback roto; detectado por el proyecto) |
| `repro_tok512_oom.exe` con el 0001 corregido | 512 ids, exit 0 |
| `python tests/run.py --compiler gcc` (repo, HEAD 0ca1866) | 23/24 PASS; único FAIL: `api_run_test.c` por lock externo del .exe (975 checks verificado como `api_run_test2.exe`); `pc/bench.py` **PASS** |

## 9. Parches entregados (`garlic-s048-audit/patches/`)

| Parche | Hallazgo | Verificación |
|---|---|---|
| `0001-tokenizer-bpe-long-pretoken.patch` | GL-01 | **superseded** por `00aa2d8`; regenerado con fallback correcto (OOM: 512 ids sin crash, exit 0) |
| `0002-lora-oom-header-real-length.patch` | GL-02 | superseded por `00aa2d8` (implementación equivalente en `api_reply_control`) |
| `0003-api-oom-classification.patch` | GL-03 | superseded por `00aa2d8`; premisa de `err==NULL` corregida en §2.2 |
| `0004-lora-name-before-fs.patch` | GL-04 | superseded por `00aa2d8` (`lora_files.inc` + 33 checks) |
| `0005-bench-health-two-phase.patch` | GL-06 | aplicado (árbol real) + `apply --check` forward/reverse; selftest reposo/carga |

Los parches se regeneran con `garlic-s048-audit/make_patches.ps1` a partir de las
copias `*.orig` (incluidas) y se aplican con `git apply` desde la raíz del repo
(las cabeceras usan `a/chat/...`). Son propuestas: no se integraron.

## 10. Limitaciones de esta auditoría

1. **Sin hardware PS4 ni SDK**: los parches a `main.c` quedan implementados-sin-
   compilar; nada aquí valida comportamiento en consola (socket options, GPU,
   memoria real).
2. **Sin sanitizers** (Windows/gcc): la evidencia de memoria es lectura de código
   + suite host, no ASan/UBSan.
3. **Sin confirmación cruzada por un agente distinto**: en esta sesión los cinco
   subagentes de auditoría fallaron con `subagent_execution_failed` antes de
   producir resultado. Los hallazgos GL-02/03/04 están confirmados por lectura
   estática (GL-03 además con la suite completa ejecutada contra el parche) y
   GL-01 con repro ejecutable; GL-05 queda marcado latente/no alcanzable.
4. **Cobertura parcial declarada**: engine numérico, UI, shaders y TTS no se
   auditaron línea a línea (§6); no se infiere su corrección.
5. **El repo se movió durante la sesión** (HEAD `f6e250a2` → `a92b4818` → `00aa2d8`
   → `0ca1866`): los commits nuevos no tocan los archivos de `chat/` que audité salvo
   las correcciones de GL-01..05 (`00aa2d8`), y al cierre hay **cambios sin commitear
   de otra sesión** en `chat/*` (parser/LoRA/tokenizer en curso). Mi cambio de
   `pc/bench.py` + `docs/API-TRANSPORT.md` (parche 0005) está aplicado en el árbol de
   trabajo y **sin commitear**; un revisor debe decidir su integración.
6. **Los parches 0001–0004 quedan como referencia histórica**: el proyecto los superó
   con `00aa2d8`; el 0001 fue regenerado con su fallback corregido tras la revisión
   del proyecto (ver §2.2).
