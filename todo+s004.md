# todo+s004.md — Documento de continuidad del proyecto Garlic LLM

**Sesión:** 2026-11-17 (s004) · **Estado:** HISTÓRICO — sustituido por `todo+s005.md` (PR-05 cerró en s005)
**Predecesor:** `todo+s003.md` (histórico; su §G/§H quedan sustituidos por este documento)
**Copia de trabajo de esta sesión:** `G:\Dev\Projects\GarlicLLM\garlic-llm` (G:, NTFS interno — NO es el D:\ de
s003 ni el USB E:\ canónico; ver §F.1: esta copia quedó ADELANTE del USB)

## A. Visión general

Backlog v1.0 congelado (31 líneas). PR-00 a PR-03 cerrados en s001-s003. **s004 implementó PR-04 completo
(P1-01 LoRA parte 2: activación atómica + refcount + arena + kernel del delta)**, con diseño aprobado por el
propietario antes de tocar código, auditoría externa y los seis hallazgos verificados y corregidos. La máquina
de esta sesión es nueva: el kit del agente (19 skills + AGENTS.md global) se instaló desde `agent_kit\` del USB.

## B. Decisiones técnicas nuevas (s004)

| # | Decisión | Motivo |
|---|---|---|
| B18 | Un adaptador activo GLOBAL en v1; activación = publicar puntero+plan solo en frontera de generación | El backlog §3.1 lo permite; los buffers del motor son únicos; publicar un puntero es lo único que un decode en curso no puede ver a medias |
| B19 | Arena de LoRA con free-list sobre UN bloque reservado de Garlic al arranque | El bump `engine_alloc` no reclama; el criterio de 100 ciclos sin crecimiento exige reutilizar |
| B20 | El delta lee x en fp32 (buffers previos a la cuantización) y A/B fp16 del staging, acumulando fp32 | El camino q4s cuantiza x a int8 solo dentro de `swar_mm`; el fp32 ya está en Garlic y es más exacto |
| B21 | Plan por capa y matriz construido al activar, atado por TIPO de capa (off_full/off_delta) | wgu/wdown viven en offsets distintos en capas full y DeltaNet: desplazar un índice entre tipos ata el delta al tensor equivocado (hallazgo P1 del auditor) |
| B22 | Regla del plan congelado: con refs > 0 la re-activación solo publica; nunca reconstruir/reescribir | La generación capturó `&entry->plan` en begin; reactivar un RETIRING con refs>0 lo corrompía (hallazgo P1) |
| B23 | Sin kernels del delta en kernels.bin la activación SE NIEGA con motivo | Un adaptador "activo" que no aplica nada es mentir; el seat belt en `lora_delta` queda además |
| B24 | `/v1/lora` (GET) se sirve en el hilo del servidor bajo `lora_mu`; activate/deactivate van por la COLA de jobs del main loop | El main loop es la frontera; los control jobs corren entre generaciones sin candados propios |
| B25 | Telemetría: el registro cuenta `freed`; `lora_activated`/`lora_retired`/`lora_refused`/`lora_freed` en `/v1/stats`; p50/p95 y tok/s ±LoRA quedan Gate de hardware | Nada se documenta que el código no emita (B17 sigue vigente) |

## C. Completado en s004

1. **Diseño PR-04 aprobado** (`docs/design/P1-01-lora-activacion.md`, D1-D10) — commit `5969ce7`.
2. **Núcleo portable** (commit `487cf9f`): `LoraArena` (first-fit, split, coalescencia por dirección, barrido
   de bloques muertos), estados `LORA_ACTIVE`/`LORA_RETIRING` + refs por entrada, `lora_activate`/
   `lora_deactivate`/`lora_generation_begin`/`lora_generation_end`, `LoraPlan` + `lora_plan_slot`,
   `lora_delta_ref` (oráculo CPU de la matemática del kernel). Tests 37 → 121 checks.
3. **Wiring de consola** (commit `4049fa7`): arena sobre `engine_alloc(LORA_BUDGET)`, vista de tensores reales,
   staging de pares /data compartido entre arranque y activate-job, `GET /v1/lora` + `POST /v1/lora/activate`
   + `POST /v1/lora/deactivate` (api.c, jobs de control), frontera en `api_run.inc` (begin/end en la misma cola
   del job, con goto done único), kernels `lora_mv`/`lora_mvr` (`shaders/lora.h`, incluido por `chat_lab.cl`),
   dispatch en `step()` y `prefill()`, `kernels.bin` regenerado (132 kernels), openapi v1.22 con solo lo emitido.
4. **Auditoría externa** (gpt-6-luna, pasada directa por el propietario — la API quedó sin cuota): veredicto
   global FALLA con 4 funcionales + 2 menores. **Los seis verificados uno a uno contra el código: los seis
   reales. Todos corregidos** (commit `04ddc86`):
   - P1 índices del plan desplazados entre tipos de capa → vista con `off_full`/`off_delta` por clase (B21).
   - P1 activación sin kernels (y NULL dispatch en prefill) → rechazo honesto + seat belt (B23).
   - P1 reactivación de RETIRING reescribía el plan retenido → regla congelada (B22) + test de swap-back.
   - P2 `{{` en el JSON de `GET /v1/lora` → corregido.
   - P2 el test de 100 ciclos podía pasar tras romper temprano → cuenta los 100 y demuestra planicie real
     (high-water del ciclo 1 == high-water final).
   - P2 typedef duplicado de `LoraPlan` (C99 estricto) → engine.h solo forward-declara el struct.
5. **Suite 5/5 PASS (lora_test 132 checks; 423 en total)** · `import_lora.py --selftest PASS` ·
   `ps4ai.elf` de consola RECOMPILADO con todo (zig + OpenOrbis de `toolchain/`). **El PKG no se regeneró en
   esta máquina (no hay dotnet)**; `eboot.bin`/`oelf` tampoco quedaron al día tras el último rebuild.
6. Kit del agente instalado en `C:\Users\RobertoQ\.agents\skills\` (19 skills) y AGENTS.md global en
   `C:\Users\RobertoQ\.zcode\AGENTS.md`.

## D. Lecciones nuevas (s004)

- **zig cc trapea UB por defecto (SIGILL, no segv)**: inyecta checks de sanitizer-trap en -O0 (nullness/
  alineación de punteros, GEP fuera de los límites de un array declarado, overflow de `i++`). Un crash por
  instrucción ilegal en un test fue formar `back + 123456` como ARGUMENTO, no un bug de la librería. La arena
  compara bloques construyendo la dirección desde el base (siempre in-bounds) y nunca resta el puntero del
  llamador. No formar punteros fuera de objeto en tests: usar un objeto foráneo distinto.
- **El contrato de inmutabilidad de un plan retenido no se negocia**: cualquier ruta que publique de nuevo una
  entrada con refs > 0 debe REUSAR el plan congelado, jamás reconstruirlo (el auditor lo cazó por la ruta de
  reactivación que yo no había considerado).
- **La vista del motor debe atar por TIPO de capa, no desplazar índices**: en modelos híbridos los offsets por
  clase difieren entre tipos; un único índice desplazado enlaza tensores equivocados en silencio.
- **La cuota de la clave de auditoría se agotó** (429: "Used 100000/100000, try again in ~119h"). El arreglo
  decía "hasta agotar los tokens" — agotados quedaron. Uso registrado de esta sesión: **0 tokens consumidos**
  (2 intentos fallidos). La auditoría corrió directa por el propietario con los paquetes de
  `G:\Dev\Projects\GarlicLLM\auditoria_pr04\`.
- **Un pipe `| tail` bufferiza la salida de un job en background**: depurar sin visibilidad cuesta 20 minutos.
  Lanzar con salida directa al log cuando se espera reintento largo.
- Los crates de Python heredoc con escapes (`\n`) corrompieron el test dos veces: para ediciones mecánicas en
  este proyecto, Edit tool o scripts en archivo, nunca heredoc con escapes.

## E. Estado por componente (s004)

| Ruta | Estado | Tests |
|---|---|---|
| `chat/lora.h/.c` (partes 1+2) | **Verificado** (host, 5/5) | `tests/lora_test.c` (132 checks) |
| `chat/engine.h/.c` (campo `lora`, `lora_delta`, dispatch decode+prefill) | **Compilado** (ELF) | Gate hardware para los números |
| `shaders/lora.h` + `chat_lab.cl` + `assets_9b/kernels.bin` (132 kernels) | Compilado (clang→amdgcn) | **Gate hardware** (semántica fijada por `lora_delta_ref`) |
| `chat/main.c` (arena, vista, staging, jobs, api_lora_json) | **Compilado** (ELF) | — |
| `chat/api.c/h` (`/v1/lora` GET + 2 POST, serve_lora) | **Compilado** (ELF) | Sin prueba HTTP en host (console-bound, matiz del auditor aceptado) |
| `chat/api_run.inc` (frontera begin/end, control jobs) | **Verificado** (api_run_test 118, registro vacío + lora.c real enlazado) | activación real = consola |
| `chat/assets/openapi.json` (v1.22) | Solo lo emitido | JSON válido |
| `tests/run.py` | 5/5 PASS (423 checks) | — |
| `toolchain/` (zig 0.13.0 + OpenOrbis 0.5.4 en G:) | OK — kernels.bin y ELF regenerados aquí | — |

## F. Pendiente (priorizado)

1. **SINCRONIZAR AL USB/-canónico**: esta copia en G: quedó 5 commits adelante del USB E:\ de la otra máquina
   (`5969ce7`, `487cf9f`, `4049fa7`, `04ddc86` + el docs). Propietario: copiar de vuelta al USB o añadir el USB
   como remoto y `git push`. **Esta sesión NO hizo push** (origin = GitHub, y nunca se pide solo).
2. **PKG + eboot al día** (propietario o máquina con dotnet): `python build_chat.py` completo; los actuales son
   de antes de PR-04.
3. **Baseline Medido en la PS4** (propietario, hardware): activar la API (L3) y
   `python pc/bench.py --base-url http://<ip-ps4>:8080 --runs 30 --out report.json`; más el Gate de PR-04:
   100 ciclos reales load/activate/unload en consola, comparación numérica de los kernels contra
   `lora_delta_ref`, y tok/s con/sin LoRA (umbral backlog: ≤10% de regresión en decode).
4. **PR-05 (P1-02 Adaptive Speculative Decoding, instrumentación)**: mismo ciclo — diseño breve en
   `docs/design/` para aprobación ANTES de implementar.
5. **Rotar la clave OpenAI** (propietario) — sigue expuesta en un chat y ahora además sin cuota.
6. CI: primera ejecución real del workflow al hacer push a GitHub.

## G. Checklist del próximo sprint (s005)

0. Entorno: esta copia es G:\Dev\Projects\GarlicLLM\garlic-llm (o la que el propietario designe canónica tras
   sincronizar). Verificar `git log --oneline -3` → `04ddc86` o posterior.
1. `python tests/run.py` → 5/5 PASS (423 checks esperados).
2. `python pc/import_lora.py --selftest` → PASS.
3. PR-05 (P1-02): diseño breve para aprobación del propietario → implementación → auditoría (API si la cuota
   volvió, o directa como esta vez).
4. Si el propietario trajo baseline/bench de hardware: archivarlo como registro Medido y cerrar los Gates de
   PR-04 que dependan de él.

## H. Prompt de continuidad (s005)

> Eres el ingeniero responsable de Garlic LLM. Lee `todo+s004.md` (autoritativo) y el backlog DOCX;
> `python tests/run.py` → 5/5 PASS (423 checks). PR-04 está cerrado y auditado (sus Gates de hardware quedan
> anotados en §F.3). Sigue con **PR-05 (P1-02 Adaptive Speculative Decoding — instrumentación)**: diseño breve
> en docs/design/ para aprobación del propietario ANTES de implementar, luego código (núcleo portable + carcasa
> consola, headers autocontenidos, sin dependencias nuevas), auditoría cruzada (el arreglo vigente es
> gpt-6-luna con la clave del propietario en secrets_local/ — sin cuota de API, se pasan los paquetes directos
> como en s004), arreglos verificados uno a uno, commit local. Nunca marques verificado lo no ejecutado;
> etiqueta toda cifra Medido/Calculado/Hipótesis/Objetivo/Gate. Sincroniza a la copia canónica al cerrar.

## I. Registro de uso de la clave de auditoría

- s001-s003: ~66,625 tokens (detalle en s003).
- s004 (2026-11-17): **0 tokens** — la cuota de `gpt-6-luna` estaba agotada (429, ventana ~119 h). La auditoría
  de PR-04 corrió con los paquetes `auditoria_pr04/paquete{1,2}_*.md` pasados directamente por el propietario.
- s004-bis (2026-11-17, misma jornada): auditoría de INTEGRACIÓN y seguridad (paquetes
  `auditoria_integracion/paquete{A,B,C}_*.md`, también directa) — veredicto FALLA con 4 P1 + 8 P2/P3. **Los 12
  verificados uno a uno: todos reales. Todos corregidos** (suite 5/5, 435 checks):
  - P1 clave: archivo presente pero ilegible/vacío/sin memoria dejaba la API ABIERTA (key=NULL → permitivo);
    ahora fail-closed — la API ni arranca y el motivo queda en el log.
  - P1 el nombre de adaptador llegaba a las rutas /data sin más validación (traversal con ../); puerta única
    `lora_name_ok` ([A-Za-z0-9._-], sin punto inicial ni ..) en `lora_stage` + tests.
  - P1 política con bytes NUL truncaba usuarios/targets a otros válidos → `fw_load` rechaza la política entera.
  - P1 `fw_redact` dejaba el dato sensible literal cuando el reemplazo no cabía, sin aviso → `fw_redact_ex`
    cuenta los `dropped` (contrato en firewall.h).
  - P2 la PRIMERA llave de `entries` en /v1/lora seguía rota (mi arreglo de s004 fue a medias — corrección
    honesta: el auditor la cazó en esta pasada); ahora un brace por elemento con `sb_json_str` para nombres y
    motivos (escaping).
  - P2 `done` del job sin sincronización formal (volatile + spin) → atomics seq-cst; OOM en /v1/stats y
    /v1/lora devolvía 200 `{}` → ahora 500; OOM en control job → cuerpo fijo con longitud exacta.
  - P2 versión HTTP por prefijo → token exacto de 8 bytes (CR descontado); Content-Length sólo dígitos
    (strtol aceptaba "+5" y paraba en NUL); scratch del percentil movido al struct (multi-instancia).
  - P3 alias GET /models y GET / documentados en openapi.
- **Lección**: mi arreglo de la llave fue aplicado a medias y la misma clase volvió en la siguiente auditoría —
  los fixes de emisión JSON deben probarse con json.tool contra una salida real o con un test que parsee el
  resultado (pendiente: un test HTTP de host para los emisores, console-bound hoy).
