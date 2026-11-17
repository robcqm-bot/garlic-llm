# todo+s001.md — Documento de continuidad del proyecto Garlic LLM

**Sesión de origen:** 2026-11-17 (s001) · **Estado:** Autoritativo (primer documento de continuidad; no hay predecesor)
**Documento suplantado:** ninguno · **Fuente del backlog:** `E:\GarlicLLM\Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx` (v1.0, 17-nov-2026, fuera del repo)

---

## A. Visión general del proyecto

- **Propósito:** Garlic LLM es una app homebrew para PS4 que ejecuta Qwen3.5-9B íntegramente en la GPU de la consola (sin PC ni internet mientras corre), con chat de texto (31–39 tok/s en PS4 base, hasta 56 en modo nativo Pro, aún no publicado), conversación por voz (Chatterbox TTS), dictado (Parakeet TDT 0.6B v3, 25 idiomas), modo Python (MicroPython embebido) y modo pensamiento.
- **Repositorio:** https://github.com/leonardo-alegria/garlic-llm — GPL-3.0. Autor: Leonardo Alegría.
- **Alcance aprobado para esta fase:** el backlog v1.0 (31 líneas: P0=3, P1=6, P2=10, P3=12) congelado en el DOCX; no se incorporan propuestas nuevas. El orden de ejecución: P0 (PR-00→PR-02) → P1-01/02/03 (PR-03→PR-08) → P1-04/05; P1-06 es la primera candidata a aplazamiento.
- **Arquitectura establecida (vinculante):**
  - C sobre OpenOrbis (objetivo `x86_64-freebsd-none`, `-march=btver2`), compilado con `zig cc` (clang incluido), PKG con PkgTool (.NET).
  - Kernels OpenCL C para GCN en `shaders/`, empaquetados en `chat/assets/kernels.bin`; despacho por PM4 manual desde `chat/engine.c`.
  - Patrones de pesos propios: q4s (SWAR int4×int8, `shaders/spec.h`), q3i, q4i, TurboQuant 4-bit KV cache (`shaders/attn_tq.h`).
  - **Patrón núcleo portable + carcasa consola:** el código sin llamadas al sistema se prueba en host (Windows/Linux) — `chat/api_proto.c` se prueba con `tests/api_proto_test.c`; `chat/api_run.inc` se prueba con motor simulado en `tests/api_run_test.c`. Todo código nuevo sin dependencias de consola debe seguir este patrón.
  - API OpenAI-compatible (`api.c`/`api_proto.c`/`api_run.inc`), apagada por defecto (L3), un trabajo a la vez, clave opcional en `/data/garlic_api_key.txt`.
  - Build: `python build_chat.py` (Windows, toolchain en `toolchain/` o `GARLIC_TOOLCHAIN`); `toolchain/`, `models/`, `build/` están fuera del repo por diseño (.gitignore).
- **Referencias:** backlog DOCX v1.0 (línea base); PR #6 (API/tools/audio/Neo); guía técnica de 147 páginas (Ko-fi, no accesible en el repo).

## B. Decisiones técnicas

| # | Decisión | Alternativa rechazada | Motivo |
|---|---|---|---|
| B1 | Compilación con Zig (clang) para app y kernels | gcc/clang directo | Documentado en README; build_chat.py usa `zig cc` con `-target x86_64-freebsd-none` |
| B2 | Tests de host en C con motor simulado (mock), sin dependencias de consola | Tests solo en PS4 | Permite validar la lógica sin hardware; patrón ya establecido en tests/ |
| B3 | Firewall Semántico determinista fuera del modelo (P0-03) | Decisión de autorización por LLM | Regla del backlog: el LLM puede sugerir etiquetas, la decisión es determinista |
| B4 | Evidencia etiquetada: Medido / Calculado / Hipótesis / Objetivo / Gate | Mezclar cifras de diseño con mediciones | Convención del backlog v1.0 |
| B5 | Un adaptador activo (global o por sesión) en LoRA v1; sin fingir aislamiento si los buffers son compartidos | Aislamiento por usuario aparente | Backlog §3.1 |
| B6 | P1-06 Self-Tuning GPU fuera de la secuencia principal de PRs | Incluirlo en P1 | Primera candidata a aplazamiento (backlog §7) |

**Restricciones que deben preservarse:** estilo del código (comentarios densos en inglés que explican el *porqué*, voz en minúsculas); prefijos `chat/`, `pc/`, `shaders/`, `tests/`; tests ejecutables con la línea documentada en su cabecera; sin dependencias nuevas innecesarias; la API permanece apagada por defecto; `engine.h` es el contrato central del motor.

## C. Trabajo completado (estado heredado + s001)

### Estado heredado del repositorio (8 commits, HEAD `68ad37e`, rama única `main`)
- **v1.20 publicada** (commit `49f08c6`): chat, voz (TTS+STT), dictado, modo Python, think mode, TurboQuant 16K, decodificación especulativa con cabeza MTP.
- **API OpenAI-compatible** (commits `e889ba0`, `8a77777`): `/v1/models`, `/v1/chat/completions` (SSE incluido), `/health`, `/openapi.json`; clave Bearer opcional; un trabajo a la vez; cancelable con ○ desde la consola.
- **README** actualizado con PS4 Pro (45 tok/s; modo nativo Pro hasta 56, no publicado; firmwares 9.00–14.00 confirmados por usuarios).

### Auditado en s001 (verificado por inspección directa)
- Estructura completa: 351 archivos; `chat/` (46 MiB con assets binarios), `pc/` (2.7 MiB Python), `shaders/` (416 KiB), `tests/` (64 KiB, solo 2 ficheros), `docs/` (imágenes).
- Sin documento de continuidad previo; sin CI (`.github/` solo tiene `FUNDING.yml`); sin runner de tests (los comandos de compilación de tests están en comentarios de cabecera).
- Instrumentación existente en el motor (base de P0-01): GPU timestamps (`Engine.stamps`, 100 MHz), `last_gpu_seconds`, `pf_seconds` (prefill), `spec_stats` (ciclos/proposed/kept/tokens/gpu_v/gpu_d/wall), autoajuste de kernels al arranque (`mm_tune`, `swar_tune`), log en `/data/ps4ai_log.txt` vía `say()`.
- **No existe lectura de temperatura** en el código actual (Experimento B requiere medir qué expone el firmware).
- Máquina de desarrollo local (Windows, `E:\GarlicLLM`): **sin compilador C al inicio de s001** (no hay gcc/clang/zig/MSVC); Python 3.12 con numpy 2.4.4 disponible; sin PIL. Toolchain descargado e instalado durante s001 (ver §C-s001).

### Completado en s001 (PR-00, P0-01 — parte portátil verificada; detalle en §E)
1. Auditoría integral inicial (obligatoria, §2 del master prompt) — este documento.
2. `todo+s001.md` creado y designado documento autoritativo.
3. **Zig 0.17.1** instalado en `toolchain/zig/` (descarga oficial, SHA-256 verificada; fuera del repo según .gitignore).
4. Runner de tests `tests/run.py` (zig/gcc/clang; sanitizers fuera de Windows): **3/3 PASS en esta máquina**.
5. Módulo portable `chat/telemetry.h/c` (contadores + ventana de 512 muestras con p50/p95 nearest-rank + JSON/JSONL; hooks de reloj y mutex inyectables): **verificado** con `tests/telemetry_test.c` (18 checks en verde con zig cc).
6. Métricas por petición en `chat/api_run.inc` (prompt/completion tokens, tok/s, segundos, tokens conservados del draft, causa de fin) — **verificado** vía `tests/api_run_test.c` (113 checks, +10 nuevos).
7. `GET /v1/stats` en la API (`api.c` ruta, `main.c` provee `api_stats_json` con mutex propio y reloj TSC) — **implementado, sin compilar** (solo consola: necesita OpenOrbis).
8. `pc/bench.py`: cliente de benchmark (5 escenarios del backlog §4.4, TTFT, tok/s, latencia inter-token p50/p95, conteo exacto de tokens por delta de `/v1/stats`, informe JSON; `--selftest` con stub local): **SELFTEST PASS**.
9. Documentación: `chat/assets/openapi.json` (+39 líneas, `/v1/stats` documentado, versión 1.21) y README (endpoint, fila `tests/`, uso de `run.py` y `bench.py`).

## D. Lecciones aprendidas (registro permanente)

- (heredado, del README/guía) Los callejones sin salida del proyecto están documentados en la guía de Ko-fi de 147 páginas — **no accesible desde el repo**; pedir al propietario extractos si una línea lo necesita.
- (s001) El clon en `E:\GarlicLLM` está en una unidad sin metadatos de propiedad: `git config --global --add safe.directory E:/GarlicLLM/garlic-llm` es necesario una vez por equipo.
- (s001) Esta máquina no tenía compilador: instalar Zig en `toolchain/zig/` (gitignored) es requisito previo para cualquier validación de C en host; la compilación completa del PKG sigue bloqueada sin OpenOrbis (y .NET para PkgTool). Con zig 0.17.1 los tres tests de host compilan y pasan en Windows (sanitizers no disponibles en ese objetivo).
- (s001) `api_run.inc` se incluye desde `main.c` (y desde el test con mocks): los identificadores que usa los posee el contexto que lo incluye (`eng`, `pos`, `now`, ahora también `api_tel`) — no declararlos dentro del .inc.
- (s001) Los headers deben ser autocontenidos: añadir un parámetro `Sb*` a `api.h` exigió incluir `api_proto.h` desde `api.h` (en main.c/api.c el orden de includes lo ocultaba y solo falló en el test).
- (s001) Verificación primero con stub: `pc/bench.py` se probó contra un servidor simulado local antes de tocar hardware; el primer fallo (falta del prefijo `data: ` en el stub) se detectó en el selftest, no en una consola.
- (s001) Reescribir un JSON con json.dump reformatea el archivo entero (392 líneas de ruido): editar los assets JSON con inserciones de texto quirúrgicas que respeten el estilo del original.

## E. Estado actual por componente

| Ruta | Responsabilidad | Estado | Tests | Pendiente |
|---|---|---|---|---|
| `chat/engine.c/.h` | Inferencia Qwen3/Qwen3.5 en GPU (PM4, kernels) | Producción (v1.20) | Solo en consola | Instrumentación extra P0-01 si se requiere |
| `chat/engine_spec.inc` | Decodificación especulativa MTP (K hasta 3, theta) | Producción | En consola / mock en api_run_test | PR-05/06: instrumentación adaptativa (P1-02) |
| `chat/api.c` | Servidor HTTP PS4 (sceNet), cola 1 trabajo; ruta `/v1/stats` (s001) | Producción + **s001 sin compilar** | Manual en consola | PR-01: endurecimiento (P0-02) |
| `chat/api_proto.c/.h` | HTTP+JSON portable | Producción | `tests/api_proto_test.c` (host, 57 checks) | Extender para P0-02/P0-03 con tests |
| `chat/api_run.inc` | Lado modelo de la API + métricas por petición (s001) | Producción + **s001 verificado en host** | `tests/api_run_test.c` (113 checks) | — |
| `chat/api.h` | Contrato API; incluye `api_proto.h` (s001) | **s001 verificado en host** (incluido por el test) | Via api_run_test | — |
| `chat/main.c`, `ui.c`, voz, `pyrun.c`, `tokenizer.c` | App de consola; `api_stats_json`, mutex y reloj de telemetría (s001) | Producción + **s001 sin compilar** | Solo en consola | Compilar con OpenOrbis |
| `chat/telemetry.c/.h` | **Nuevo s001:** contadores + muestras + p50/p95 + JSONL portable | **Verificado** (zig cc, Windows) | `tests/telemetry_test.c` (18 checks) | — |
| `tests/api_proto_test.c`, `tests/api_run_test.c` | Tests de host existentes | Producción | Via `tests/run.py` | — |
| `tests/telemetry_test.c` | **Nuevo s001** | **Verificado** | Via `tests/run.py` | — |
| `tests/run.py` | **Nuevo s001:** runner de tests de host (zig/gcc/clang) | **Verificado** (3/3 PASS) | Se ejecuta a sí mismo | CI (no hay workflows aún) |
| `pc/bench.py` | **Nuevo s001:** cliente de benchmark API + selftest con stub | **Verificado** (SELFTEST PASS) | Selftest integrado | Baseline Medido en consola (requiere hardware) |
| `chat/assets/openapi.json` | Contrato OpenAPI; `/v1/stats`, v1.21 (s001) | **Verificado** (JSON válido, +39 líneas) | — | — |
| `pc/*.py` | Conversores y referencias NumPy | Producción (no ejecutados en s001) | — | No tocar sin necesidad |
| `shaders/*.cl/.h` | Kernels GCN | Producción | Solo en consola | — |
| `toolchain/zig/` | Zig (gitignored, no en repo) | Instalado s001 | — | OpenOrbis para build completo |

## F. Trabajo pendiente (priorizado, del backlog v1.0)

1. **PR-00 (P0-01)** — remanente: compilar la parte de consola (`api.c`/`main.c` con OpenOrbis) y registrar el primer baseline **Medido** en una PS4 real (el propietario activa la API con L3 y ejecuta `python pc/bench.py --base-url http://<ip>:8080 --runs 30 --out report.json`; 30 por escenario para A/B según backlog §4.3). *El baseline en hardware solo puede producirlo quien tenga la consola.*
2. **PR-01 (P0-02)** — endurecimiento API: constant-time compare en `authorized()` (api.c:105), límites de conexiones concurrentes, cierres por inactividad ya parcial (20 s), pruebas negativas nuevas en `tests/api_proto_test.c`.
3. **PR-02 (P0-03)** — Firewall Semántico: políticas deterministas de egress, autorización por usuario, redacción y audit log (decisión externa al LLM).
4. **PR-03/04 (P1-01)** — LoRA Hot-Swap: manifest/loader/staging/registry, luego activación atómica + refcount + tests (100 ciclos, frontera de generación, fallback a base).
5. **PR-05/06 (P1-02)** — Adaptive Speculative Decoding: la instrumentación base existe (`spec_stats`, ahora también `api_spec_kept` por petición); añadir acceptance por posición y K actual, luego controlador con histéresis (K entre bloques, nunca durante verificación).
6. **PR-07/08 (P1-03)** — KV Cache jerárquico (L0/L1/L2/L3, bloques versionados con checksum, invalidación por parámetro incompatible).
7. PR-09+ según backlog (P1-04 Gobernador Térmico — sin API de temperatura detectada aún en el código; P1-05 DS4; P2…).

## G. Checklist del próximo sprint (s002)

1. Leer `todo+s001.md` (este documento) y el DOCX del backlog antes de tocar nada.
2. `python tests/run.py` → 3/3 PASS (zig ya está en `toolchain/zig/` en esta máquina).
3. Cerrar PR-00: si OpenOrbis está disponible, compilar la app y validar `/v1/stats` en consola; si no, pedir al propietario el baseline Medido con `pc/bench.py` (los cambios de consola están sin compilar: revisar `chat/main.c` y `chat/api.c` con cuidado antes del PR a hardware).
4. Abrir PR-01 (P0-02): endurecimiento de `api.c`/`api_proto.c` con tests negativos nuevos en `tests/api_proto_test.c`.
   - Criterio de aceptación: 3/3 PASS más los tests nuevos + revisión de cada cambio sensible con evidencia `archivo:línea`.
5. CI opcional: workflow de GitHub Actions que ejecute `python tests/run.py` en ubuntu (zig + sanitizers activos fuera de Windows).

## H. Prompt de continuidad para la próxima sesión

> Eres el ingeniero responsable de Garlic LLM. Antes de modificar nada: (1) lee `todo+s001.md` en la raíz del repo — es el documento de continuidad autoritativo — y el backlog `E:\GarlicLLM\Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx`; (2) ejecuta `python tests/run.py` y confirma 3/3 PASS (zig 0.17.1 ya instalado en `toolchain/zig/`; si falta, descargarlo con SHA-256 verificada); (3) conserva la arquitectura (núcleo portable + carcasa consola; el .inc recibe sus identificadores del contexto que lo incluye; comentarios en inglés que explican el porqué; sin dependencias nuevas sin autorización). Continúa desde el punto registrado: PR-00 solo tiene el remanente de hardware (compilar con OpenOrbis y baseline Medido con pc/bench.py) y después abre PR-01 (endurecimiento API) con tests negativos. Toda cifra nueva se etiqueta Medido/Calculado/Hipótesis/Objetivo/Gate. No marques nada como verificado sin ejecución real; distingue implementado-sin-compilar (estado actual de `chat/main.c` y `chat/api.c` tras s001). Al cerrar: actualiza este documento (crea `todo+s002.md` solo si s001 queda demasiado largo), revisa el diff completo y haz un commit local descriptivo.
