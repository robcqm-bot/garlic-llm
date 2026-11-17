# todo+s002.md — Documento de continuidad del proyecto Garlic LLM

**Sesión:** 2026-11-17 (s002, continúa en el mismo día que s001) · **Estado:** Autoritativo
**Predecesor:** `todo+s001.md` (conservado como histórico; su §G/§H queda sustituido por este documento)

---

## A. Visión general del proyecto

Igual que en s001 (ver `todo+s001.md` §A): Garlic LLM, homebrew PS4 con Qwen3.5-9B en la GPU de la consola; backlog v1.0 congelado (31 líneas, P0→P3); arquitectura vinculante (OpenOrbis + zig cc, kernels GCN en `shaders/`, patrón núcleo portable + carcasa consola, API apagada por defecto). Fuente del backlog: `E:\GarlicLLM\Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx`.

## B. Decisiones técnicas (nuevas en s002)

| # | Decisión | Motivo |
|---|---|---|
| B7 | La decisión de autenticación vive en el núcleo portable (`api_auth_ok` en `api_proto.c`), no en `api.c` | P0-02 exige tests de host; api.c es solo consola |
| B8 | Comparación de claves en tiempo constante (`api_ct_eq`), y un header Authorization que no cabe se rechaza (`auth_overlong`), nunca se acepta truncado | P0-02; un prefijo truncado podía validar una clave de 255 caracteres |
| B9 | `Transfer-Encoding` (chunked) y `Content-Length` duplicados en conflicto se rechazan con -1 | El framing que la API no implementa se niega, no se malinterpreta |
| B10 | CI: `tests/run.py` sobre ubuntu (gcc preinstalado → sanitizers activos), sin acciones de terceros | Mínimo mantenimiento; valida el núcleo portable en cada push |
| B11 | **Zig 0.13.0** fijado como compilador del proyecto en `toolchain/zig` (tests de host y build de consola) | Las 0.15–0.17 inyectan cabeceras libc freebsd propias (`generic-freebsd`, `wchar_t=int`) que chocan con `-fshort-wchar` del build; la 0.13 respeta `-nostdinc` y las cabeceras musl de OpenOrbis, y compila la app completa (ELF verificado en s002) |

**Restricciones preservadas:** las de s001 §B (B1–B6) siguen en pie.

## C. Trabajo completado en s002

1. **Skill `garlic-llm-sesion`** creado (`C:\Users\usuario\.agents\skills\garlic-llm-sesion\SKILL.md`): ciclo completo de sesión de ingeniería de este proyecto.
2. **Toolchain de consola instalado:** OpenOrbis v0.5.4 (descarga oficial, tarball `toolchain-llvm-18`) extraído en `toolchain/OpenOrbis/PS4Toolchain` (gitignored); dotnet 10 ya estaba en el sistema. Con zig 0.17.1 el build de la app falla por el choque `wchar_t`/`-fshort-wchar` (§D); la versión adecuada del rango 0.14–0.16 queda indicada en §E.
3. **PR-01 (P0-02) — endurecimiento de API:** `api_ct_eq`, `api_auth_ok`, rechazo de `Transfer-Encoding`, rechazo de `Content-Length` en conflicto, `auth_overlong`; `api.c` ya no decide autorización (usa el núcleo testeado). Tests: `test_hardening` en `tests/api_proto_test.c` — **78 checks en verde** (antes 57).
4. **CI:** `.github/workflows/tests.yml` (ubuntu, gcc + sanitizers vía `tests/run.py`).
5. **Auditoría cruzada** (GLM 5.3 Flash, agente independiente, a petición expresa del usuario): ver §I.
6. Estado de PR-00 tras s002: **la app completa compila y empaqueta** con zig 0.13.0 + OpenOrbis v0.5.4 + dotnet del sistema (PKG generado; sin pesos, como el build normal). Lo único pendiente de PR-00 es el baseline **Medido** en la PS4 del propietario con `pc/bench.py`.
7. **Arreglos de las dos auditorías** (§I): B1/B2/B3 (variantes HTTP, borde de overlong, NUL en auth), A2 (`api_note_reject`, contador `api_rejected`), A3 (`api_decode_seconds`), A6 (test de orden), A7 (openapi sin `"security": []`), A8/A9/A5 (contratos documentados en `telemetry.h`), C1 (errores de red por fila en bench), C3 (`math.ceil`), C5 (timeouts en run.py), C6 (workflow con timeout y filtros), y los P1/P2 de gpt-6-luna (auth_len en tests, Authorization duplicado, versión HTTP).

## D. Lecciones aprendidas (nuevas en s002)

- **El choque `wchar_t`/`-fshort-wchar` es de versión de zig, no de código:** zig 0.17.1 trae cabeceras `generic-freebsd` (necesarias) pero su `__stddef_wchar_t.h` colisiona con `-fshort-wchar` del build; zig ≤0.13 NO trae cabeceras freebsd. El autor del proyecto compiló con una del rango 0.14–0.16. Al instalar toolchains, casar la versión con la que el proyecto fue construido antes de culpar al código.
- `CreateSession` sobre otro proyecto puede fallar por trusted scope aunque ListProjects lo liste: el mecanismo alterno de auditoría es un agente (Agent tool) o tarea diferida; el usuario puede elegir el modelo explícitamente (en s002 eligió Flash para la auditoría).
- Un build roto en código preexistente es diagnóstico primero: `git blame` mental — el error estaba en `main.c:1346` (L"Garlic LLM", código original), no en los cambios de la sesión.
- (regla de oro del usuario) La auditoría corre en un agente distinto al autor; en s002 el usuario autorizó Flash explícitamente para esta pasada.

## E. Estado actual por componente (cambios desde s001)

| Ruta | Cambio s002 | Estado | Tests |
|---|---|---|---|
| `chat/api_proto.h/.c` | + `api_ct_eq`, `api_auth_ok` (por longitud, NUL-proof), rechazos TE / CL conflictivo / Authorization duplicado / obs-fold / espacio en nombre / versión HTTP, `auth_overlong` | **Verificado** | 85 checks (host) |
| `chat/api.c` | usa `api_auth_ok`; `api_note_reject()` en cada error | **Compilado** (ELF+PKG) | — |
| `chat/api.h` | declara `api_stats_json`, `api_note_reject`; incluye `api_proto.h` | **Compilado** | Via api_run_test |
| `chat/api_run.inc` | métricas por petición; `api_decode_seconds` (antes api_wall_seconds); `api_spec_kept` | **Verificado + Compilado** | 117 checks |
| `chat/main.c` | mutex+reloj telemetría; `api_stats_json`; `api_note_reject` | **Compilado** | — |
| `tests/api_proto_test.c` | + `test_hardening` (auth con parser, duplicados, versión, overlong) | **Verificado** | 85 checks |
| `tests/telemetry_test.c` | + `test_sorted_output` | **Verificado** | 20 checks |
| `tests/run.py` | timeouts de compile/run (C5) | **Verificado** | 3/3 PASS |
| `pc/bench.py` | errores de red por fila (C1); `math.ceil` en percentiles (C3); nota de cliente único (C2/B9) | **Verificado** | SELFTEST PASS |
| `.github/workflows/tests.yml` | Nuevo (ubuntu, gcc+sanitizers, timeout 10 min, push main + PR) | Escrito; primera ejecución al push | — |
| `build.py` | fallback a `dotnet` del PATH si no hay `toolchain/dotnet` | **Verificado** (PKG generado) | — |
| `chat/assets/openapi.json` | `/v1/stats` (1.21), sin `"security": []`, descripciones exactas | **Verificado** | — |
| `toolchain/zig` | **0.13.0** (compila tests de host y la app completa) | Instalado | — |
| `toolchain/OpenOrbis/PS4Toolchain` | v0.5.4 instalado; `toolchain/dotnet` innecesario con .NET en PATH | Instalado | — |

**Resultado del build de consola (s002):** `python build_chat.py` → `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (41 MB, build normal sin pesos): compila ~140 C + MicroPython con zig 0.13.0, enlaza ELF, `create-fself` y PKG con PkgTool (dotnet 10 del sistema). Todo el código de s001+s002 queda **verificado por compilación completa**.

## F. Trabajo pendiente (priorizado)

1. **Cerrar PR-00:** solo queda el **baseline Medido** en la PS4 del propietario: activar la API (L3) y `python pc/bench.py --base-url http://<ip-ps4>:8080 --runs 30 --out report.json` (30 por escenario para A/B según backlog §4.3). El build ya está verde en esta máquina.
2. **PR-02 (P0-03) — Firewall Semántico:** políticas deterministas de egress, autorización por usuario, redacción, audit log. Decisión externa al LLM.
3. **Decisión de producto pendiente (propietario):** ¿autenticación por defecto cuando no hay `/data/garlic_api_key.txt`? Hoy la API abierta sin clave es la UX documentada (README); el backlog P0-02 pide "autenticación por defecto". No cambiar sin decisión del propietario.
4. **PR-03/04 (P1-01 LoRA Hot-Swap)** → **PR-05/06 (P1-02)** → **PR-07/08 (P1-03)** según backlog.
5. CI: revisar la primera ejecución real del workflow tras el push.

## G. Checklist del próximo sprint (s003)

0. **Entorno (desde s002):** copia de trabajo `D:\GarlicLLM\garlic-llm` (NTFS, toolchain instalado, build de consola ≈13 s); copia canónica en el USB `E:\GarlicLLM\garlic-llm` (origin, acepta push de la rama activa con updateInstead). Trabajar en D: y cerrar la sesión con `git push origin main`.
1. Leer `todo+s002.md` (este) y el backlog DOCX; `python tests/run.py` → 3/3 PASS (85+117+20 checks esperados).
2. Abrir PR-02 (P0-03, Firewall Semántico) con diseño breve primero (contratos, dónde vive la política, audit log) para aprobación del propietario antes de implementar.
3. Si el propietario ya corrió `pc/bench.py` en la consola: archivar el informe JSON como registro Medido (junto a este documento o en `docs/`).
4. P3 de las auditorías pendientes de limpieza fina: A5 (nombres truncados, sin test), C4 (umbrales de gaps en bench), test de `api_spec_kept` exacto por escenario.

## H. Prompt de continuidad para la próxima sesión

> Eres el ingeniero responsable de Garlic LLM. Antes de modificar nada: lee `todo+s002.md` (autoritativo) y el backlog `E:\GarlicLLM\Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx`; ejecuta `python tests/run.py` (3/3 PASS esperado: 85+117+20 checks, zig 0.13.0 ya en `toolchain/zig`) y, si toca consola, `python build_chat.py` (debe terminar en PKG). Conserva la arquitectura (núcleo portable + carcasa consola; headers autocontenidos; el .inc hereda identificadores del incluidor; sin dependencias nuevas). Continúa desde: PR-02 (P0-03 Firewall Semántico) con diseño previo para aprobación, y el baseline Medido del propietario con `pc/bench.py`. Auditorías y revisiones: agente distinto al autor; el modelo lo elige el usuario en cada sesión; verifica cada hallazgo antes de aplicar el arreglo. Etiqueta toda cifra Medido/Calculado/Hipótesis/Objetivo/Gate; nunca marques verificado lo no ejecutado. Al cerrar: actualiza este documento, revisa el diff completo y haz commit local descriptivo (sin push).

## I. Auditorías cruzadas (s002)

Dos pasadas independientes sobre el mismo alcance (commit `890bdbf` + working tree P0-02), ambas sin derecho a modificar código:

**1. Agente auditor (GLM 5.3 Flash, a elección explícita del usuario).** Reprodujo `tests/run.py` (3/3) y `bench.py --selftest` (PASS). Veredicto: **sin P0 ni P1; 4 P2 y ~14 P3**. Claves: A1 (buffer `static` de percentiles no reentrante entre instancias — latente, documentado), A2 (peticiones rechazadas invisibles en telemetría), B1 (variantes malformadas de cabecera fail-open), C1 (bench.py sin manejo de errores de red), más P3 de documentación y tests. **Todos los P2 y los P3 baratos quedaron aplicados** en s002 (ver §C.7).

**2. OpenAI `gpt-6-luna` vía API (clave del propietario; 1 llamada, 26,104 tokens; sin acceso a repo — material enviado en el mensaje).** Hallazgos verificados uno a uno por el autor antes de aplicar:
- **P1 real y confirmado:** el test positivo de `api_auth_ok` quedó obsoleto al introducir `auth_len` (rompía CI). Arreglado: los tests de auth construyen las peticiones con el parser propio.
- **P1 confirmado y aplicado:** `Authorization` duplicado se aceptaba (última gana) — ahora se rechaza (-1), como los `Content-Length` en conflicto.
- **P2 confirmado y aplicado:** la línea de petición solo exigía una `H` en el token de versión — ahora exige `HTTP/1.x`.
- **P2 = duplicado de C2 (Flash):** deltas de `/v1/stats` con clientes concurrentes — documentado en `pc/bench.py`.

**Estado tras aplicar ambas auditorías:** `tests/run.py` **3/3 PASS** (85 + 117 + 20 checks); `pc/bench.py --selftest` **PASS**. Veredicto pendiente de compilación de consola: ver §E(*).

## J. Uso de la clave OpenAI (transparencia)

Una sola llamada de auditoría (modelo `gpt-6-luna`): 18,104 prompt + 8,000 completion (5,120 reasoning) = 26,104 tokens. La clave NO se guardó en ningún archivo del repo ni de este proyecto. **Recordatorio al propietario: rotar/revocar la clave en platform.openai.com — quedó expuesta al pegarla en el chat.**
