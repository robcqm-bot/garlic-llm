# Backlog v1.1 (+ adenda v1.2): estado del software

Estado de las 37 líneas del backlog (31 de la v1.1 más 6 de la adenda v1.2) contra el contenido del árbol. Cada fila cita evidencia concreta (commit, archivo, flag o ruta de la API). Ninguna línea se cancela: la v1.1 conserva todo el catálogo.

## Definición de estados

| Estado | Significa |
|---|---|
| HECHO | Integrado en la build por defecto, con pruebas en `tests/` y, si expone API, ruta en `chat/assets/openapi.json`. |
| PARCIAL | Existe una parte con evidencia; falta una parte nombrada en la columna de siguiente paso. |
| DETRÁS DE FLAG (apagado) | Código y pruebas presentes, pero compilado solo con `-DGARLIC_EXPERIMENTAL_<X>`; la build por defecto lo omite junto con sus rutas del `openapi.json` (`build_chat.py`, commits `fd3e6f8`, `53a74c5`). |
| SIN CÓDIGO | Búsqueda en `chat/`, `pc/`, `shaders/` y `tests/` sin implementación de la línea. |
| APLAZADO | Diferido por diseño de la v1.1, con condición de reapertura. |
| CONGELADO | Detenido por decisión del propietario, con condición de reapertura. |

"HECHO" significa integrado y probado en host; la validación en consola física se cita solo donde existe registro (`docs/validation/`, commits de validación).

## Tabla

| ID | Prio | Título | Estado | Evidencia | Siguiente paso / dueño |
|---|---|---|---|---|---|
| P0-01 | P0 | Benchmark y observabilidad | HECHO | `890bdbf` (`GET /v1/stats`); `chat/telemetry.c`, `pc/bench.py`, `tests/api_soak_test.py` | Mantener; la regresión automatizada vive en P0-05 |
| P0-02 | P0 | Endurecimiento de API y herramientas | HECHO | `a0ac7f5`; `tests/api_proto_test.c`, `api_transport_test.c`, `api_server_test.c`; `docs/AUDIT-HARDENING-1.45.md` | Mantener |
| P0-03 | P0 | Firewall Semántico | HECHO | `78161df`; `chat/firewall.c`, `tests/firewall_test.c`, `docs/design/P0-03-firewall-semantico.md`; lo consume `chat/tool_runtime.c` | Mantener |
| P0-04 | P0 | Salud estructural: partir `main.c`, interruptores experimentales | HECHO | `40fcd2b` (`main.c` en 26 `.inc`), `aadae2c` (`ui.c`, `engine.c`, `speech_norm.c`), `fd3e6f8` (8 flags), `53a74c5`, `0cc3299` | Mantener |
| P0-05 | P0 | Regresión automatizada en consola | HECHO | `a6681b0`, `b157eaa`; `pc/console_regression.py`, `pc/regression_baselines/`. **Medido en PS4 `1.79`**: `13/13 PASS` (`decode 44.63 tok/s`, `prefill TTFT 16.438 s`, `soak 76 req / 0 err`, `build/regression-1.79/report.json`) | Correr contra cada versión nueva |
| P1-01 | P1 | LoRA Hot-Swap | HECHO | `4049fa7`; `chat/lora.c`, `/v1/lora`, `/v1/lora/activate`, `/v1/lora/deactivate`; `tests/lora_test.c`; validación en consola `8c9beb7`, `660257f`, `docs/validation/lora-production-1.49-hardware.json` | Nuevos adaptadores solo tras evaluación por tarea (condición de la v1.1) |
| P1-02 | P1 | Adaptive Speculative Decoding | PARCIAL | `611e8eb`, `chat/spec_control.c` (usado por `chat/engine_spec.inc`); `08e7129` (cifras en `/v1/stats`); paridad greedy con MTP fijo `46de9cd`; el gate del controlador adaptativo v1 falló: `b21195a`, `docs/design/P1-02-spec-controlador.md`; v2 (`3ca2c38`, 1.80) empata con K fijo en consola (ver abajo) | Un controlador adaptativo que supere al K fijo con medición reproducible |
| P1-03 | P1 | KV Cache jerárquico unificado | PARCIAL | Contrato y módulos de host: `9263438`, `998c658`; integrado al binario principal en `1.79` (`chat/kvcache_api.inc`, `kv_config()` en arranque, `GET/POST /v1/kvcache` con `probe`, `capture`, `list`, `evict_all` y `engine_kv_transfer_view` enlazado a `Engine` bajo `kv_mu`); `tests/kvcache_*_test.c` + `api_server_test.c`. **Medido en PS4 `1.79`**: `GET /v1/kvcache` (`n_layers: 32`, `ctx_limit: 16384`, `tq: true`), `probe` (`full_layers: 8`, `recurrent_layers: 24`, `total_expected_bytes: 121898240`), `capture` (capa 3, `valid_len: 4`, `8,650,912` B, SHA-256 verificado), `list` y `evict_all` (`evicted: 1`, `used_bytes: 0`) todos `HTTP 200` | Validado en hardware `1.79`; reemplazo completo en prefill espera evaluación por tarea y RAG (v1.1) |
| P1-04 | P1 | Gobernador Térmico | HECHO | `1f01df4`, `cb65ccb`, `157dacf`, `1.79`: `chat/thermal_gov.c`, `chat/thermal_sensor.{h,c}`, `/v1/thermal`; `tests/thermal_gov_test.c` + `thermal_sensor_test.c`. Exp. B en `1.78` midió `0x80020002` (`ENOENT`) en `306/306` muestras desde sandbox. **Medido en PS4 `1.79`**: `GET /v1/thermal` confirma `sensor.samples: 12`, `sensor.errors: 12`, `last_rc: -2147352574`, `stopped: true` (cierra hilo tras 12 fallos iniciales conservando `POST /v1/thermal` manual) | Validado en hardware `1.79`; RC y control avanzado quedan para v2 (v1.1) |
| P1-05 | P1 | Canal Háptico-Semántico DS4 | HECHO | `37b96ce`, `86b0fc5`, `1.79`: `chat/ds4_feedback.c`, `chat/ds4_feedback_api.inc` enlazado a `scePadSetVibration`/`scePadSetLightBar` sobre `g_pad` (fallback virtual cuando `g_pad < 0`), `/v1/ds4`; `tests/ds4_feedback_test.c`. **Medido en PS4 `1.79`**: `GET /v1/ds4` y `POST /v1/ds4` (`confirm_req` → RGB `255,170,0` + rumble `85/64`, retorno `idle` → `20,90,220`) OK con `hardware_driver: "orbis_pad"` | Validado contra `orbis_pad` en `1.79` (verificación visual/táctil directa en pad físico opcional) |
| P1-06 | P1 | Self-Tuning GPU | APLAZADO | v1.1: primera candidata a aplazamiento si P1 se retrasa; sin código (búsqueda `self-tun` sin coincidencias en `chat/`, `pc/`, `tests/`); `docs/ADAPTIVE-RUNTIME-PHASE0-AUDIT.md` | Reabrir solo con P1-01/02/03 estables y una mejora reproducible medida (v1.1) |
| P1-07 | P1 | Bare metal: recuperar VRAM reservada | CONGELADO | `docs/design/rfc-ps4-inference-appliance.md`, `docs/design/PS4-APPLIANCE-GATE0-MATRIX.md` (Gate 0: NO-GO con el hardware actual); RFC público abierto en el upstream | Solo con orden explícita del propietario y prueba de concepto medida |
| P1-08 | P1 | Ruta de modelo nuevo reproducible | PARCIAL | `641b859`, `36426aa`, `4ba866e`, `9d0e114`; `pc/model_pipeline.py`, `docs/MODEL-PIPELINE.md`, `pc/hf_pin_qwen35_9b.json`; kernels y `tokenizer.bin` se reproducen byte a byte | Reconstrucción completa de pesos (descarga de la fuente y cómputo externo); pendiente del propietario |
| P1-09 | P1 | Recuperación: watchdog, rollback, respaldo `/data` | PARCIAL | `cf869a3` (rollback con `/data/pkg/previous`; `pc/backup_data.py` backup/verify/restore); `docs/RECOVERY.md` | Watchdog de motor colgado: diferido, reabre con el registro de un incidente real |
| P1-10 | P1 | Continuidad canónica del proyecto | PARCIAL | `STATE.md` en la raíz del workspace (fuera de este repo) | Reubicar las notas de continuidad: no se ejecuta, decisión del propietario |
| P2-01 | P2 | RAG híbrido local | HECHO | `3d487cf`, `0cfa6f0`; `chat/disk_rag.c`, `chat/memory_rag.c`, `pc/rag_library.py` (BM25), `pc/rag_router.py` (router por reglas); `/v1/rag`; `tests/disk_rag_test.c`, `rag_router_test.py` | Recuperación híbrida, MLP o reranking solo tras evaluar precisión, fidelidad, abstención, latencia y memoria (v1.1) |
| P2-02 | P2 | Memoria persistente | HECHO | `3d487cf`, `7f578c8`; `chat/memory_rag.c`, `/v1/memory`; `tests/memory_rag_test.c` (aislamiento por usuario) | Expansión después de tareas y RAG evaluados (v1.1) |
| P2-03 | P2 | Hardware API / Function Calling | HECHO | `e66e752`, `86b0fc5`, `1.79`: `chat/tool_runtime.c`, `/v1/tools`; `tests/tool_runtime_test.c` + `api_proto_test.c` + `api_run_test.c`. `api_tools_prompt_sb` inyecta `<tools>` y `<tool_response>` en `chat/api_run.inc`, con 6 herramientas firewall-gated en `chat/tool_runtime_api.inc` (`echo`, `console_info`, `lora_status`, `thermal_status`, `rag_query`, `memory_query`). **Medido en PS4 `1.79`**: `GET /v1/tools` (6 herramientas OK), `POST /v1/tools` con `target:"local"` fail-closed (`403 denied by firewall` al faltar `/data/garlic_firewall.txt`) y `POST /v1/chat/completions` con `tools` (`HTTP 200`, `155` prompt / `22` completion tokens); fix en host para defecto `target="local"` cuando se omite | Validado en hardware `1.79` (para permitir ejecuciones vía `/v1/tools`, configurar `/data/garlic_firewall.txt`) |
| P2-04 | P2 | Sidecar Modding API | HECHO | `1b67e05`; `chat/sidecar.c`, `/v1/sidecar`, `/v1/sidecar/reload`; `tests/sidecar_test.c`; validación en consola `06d7f38` | Mantener |
| P2-05 | P2 | SDK para desarrolladores | HECHO | `1b67e05`; `pc/sidecar_sdk.py`, `tests/sidecar_sdk_test.py`, `docs/SIDECAR-SDK.md` | Ampliar ejemplos si el contrato cambia |
| P2-06 | P2 | Modo Sofá Multiusuario | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_SOFA`; `0daff47`, `b7fda11`; `chat/sofa_mode.c`, `/v1/sofa`; `tests/sofa_mode_test.c`; validación en consola `b1f43a7` | Encender el flag tras decisión del propietario; audio condicionado a pruebas (v1.1) |
| P2-07 | P2 | Background Scheduler | HECHO | `c59e0d6`, `3ea961a`; `chat/bg_sched.c`, `/v1/scheduler`; `tests/bg_sched_test.c`; `docs/validation/live-ps4-1.63-s105.json` | Mantener |
| P2-08 | P2 | Viaje en el Tiempo | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_TIME_TRAVEL`; `9415671`, `09cfbda`; `chat/time_travel.c`, `/v1/time-travel`; `tests/time_travel_test.c` | Depende de P1-03 integrado (snapshot completo de sesión) |
| P2-09 | P2 | Auditor Asimétrico | HECHO | `8b552ef`, `4c30532`; `chat/cpu_auditor.c`, `/v1/auditor`; `tests/cpu_auditor_test.c`; validación en consola `7f578c8` | Mantener |
| P2-10 | P2 | Live Duplex Voice | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_DUPLEX`; `eb84590`, `c80226b`; `chat/duplex_voice.c`, `/v1/voice/duplex`; `tests/duplex_voice_test.c` | Ruta de audio estable validada en consola antes de encender |
| P3-01 | P3 | MoE Streaming | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_MOE`; `8ba6819`, `c80226b`; `chat/moe_cache.c`, `/v1/moe`; `tests/moe_cache_test.c` | Experimento con MoE pequeño y prefill medido (v1.1) |
| P3-02 | P3 | Archivo Cognitivo de Jugadas | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_GAMEPLAY`; `0f598a2`, `99c5d4a`; `chat/gameplay_index.c`, `/v1/gameplay`; `tests/gameplay_index_test.c` | Ruta de captura probada (v1.1) |
| P3-03 | P3 | Memoria WORM en Blu-ray | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_WORM`; `d391ace`, `cb65ccb`, `9a1cdef` (cotas); `chat/worm_archive.c`, `/v1/audit/worm`; `tests/worm_archive_test.c` | Solo lectura de medios escritos externamente; prueba con medio real |
| P3-04 | P3 | LLM-to-GCN Pixel Shader | SIN CÓDIGO | Búsqueda sin coincidencias en `chat/`, `pc/`, `tests/`; `shaders/` son los kernels propios de la build, no generación por LLM | Spec de validación de shaders generados (compilación, seguridad, ejecución) |
| P3-05 | P3 | Audio Espacial 3D | SIN CÓDIGO | Búsqueda sin coincidencias; `chat/audio_out.c` es salida de audio estéreo, no espacial | Depende de ruta de audio estable (P2-10) |
| P3-06 | P3 | Interacción Gestual por Cámara | SIN CÓDIGO | Búsqueda sin coincidencias en `chat/`, `pc/`, `tests/` | Gate: captura de cámara y presupuesto de cómputo |
| P3-07 | P3 | Clúster PS4 + PS4 Pro | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_CLUSTER`; `0f598a2`, `c80226b`; `chat/cluster_coord.c`, `/v1/cluster`; `tests/cluster_coord_test.c`; `pc/moe_cluster_sim.py` | Requiere dos consolas y red medida |
| P3-08 | P3 | Neural Desktop | PARCIAL | `75cb974`, `6507594`; `pc/neural_desktop.py`, `tests/neural_desktop_test.py` (cliente de PC sobre Sidecar, RAG y memoria) | Entorno nativo en consola: sin código |
| P3-09 | P3 | Standby Agent | CERRADO | `chat/bg_sched.h` líneas 3-5: no asume ni implementa ejecución en standby; `chat/bg_sched.c` pausa en standby (`BG_DECISION_PAUSED_STANDBY`) | Cerrado 2026-12-04 (gate no cumplido); ver "Cierre de P3-09" al final |
| P3-10 | P3 | Copiloto de Pantalla | SIN CÓDIGO | Búsqueda sin coincidencias en `chat/`, `pc/`, `tests/` | Gate: acceso a framebuffer/captura |
| P3-11 | P3 | Context-Aware Kernel Fusion | SIN CÓDIGO | Búsqueda sin coincidencias; `chat/lora_profile.c` perfila la arena LoRA, no accesos a memoria para fusión | Primero perfil de accesos a memoria y costo de compilación (v1.1) |
| P3-12 | P3 | Generación de contenido para juegos en tiempo real | DETRÁS DE FLAG (apagado) | `GARLIC_EXPERIMENTAL_GAME_GEN`; `75cb974`, `99c5d4a`; `chat/game_gen.c`, `/v1/game-gen`; `tests/game_gen_test.c` | Condicionada a Sidecar/API y sandbox seguro (v1.1) |

## Resumen por estado

| Estado | Ítems |
|---|---|
| HECHO | 15: P0-01, P0-02, P0-03, P0-04, P0-05, P1-01, P1-04, P1-05, P2-01, P2-02, P2-03, P2-04, P2-05, P2-07, P2-09 |
| PARCIAL | 6: P1-02, P1-03, P1-08, P1-09, P1-10, P3-08 |
| DETRÁS DE FLAG (apagado) | 8: P2-06, P2-08, P2-10, P3-01, P3-02, P3-03, P3-07, P3-12 |
| SIN CÓDIGO | 5: P3-04, P3-05, P3-06, P3-10, P3-11 |
| APLAZADO | 1: P1-06 |
| CONGELADO | 1: P1-07 |
| CERRADO | 1: P3-09 |
| SIN EVIDENCIA | 0 |

## Cierre de P3-09 (Standby Agent)

Estado: **aprobado por el propietario el 2026-12-04**. P3-09 queda CERRADO en la tabla.

**Qué dice la v1.1.** Alcance de P3-09: "Solo continúa si se demuestra ejecución propia en standby; si no, cerrar." Origen: la división del Agente de Reposo en P2-07 (consola encendida) y P3-09 (investigación con gate de ejecución demostrable).

**Evidencia de que no hay ejecución en standby en el árbol.**
- `chat/bg_sched.h` (líneas 3-5) declara que el planificador no asume ni implementa ejecución durante el standby de la consola.
- `chat/bg_sched.c` solo tiene una decisión de pausa en standby (`BG_DECISION_PAUSED_STANDBY`, puerta 1 de las puertas térmica, standby y primer plano): con la consola en standby no se ejecuta nada.
- Búsqueda de código de ejecución en reposo (`standby`) en `chat/`, `pc/`, `shaders/` y `tests/`: las únicas coincidencias de texto son `bg_sched` y `tests/bg_sched_test.c` (que verifican la pausa), más dos activos binarios sin relación (`lastbook.grag`, `tokenizer.bin`).
- No hay registro de una prueba en consola que demuestre cómputo propio con la consola en standby; el gate de la v1.1 no se ha cumplido.

**Propuesta de cierre.** Marcar P3-09 como CERRADO (gate no cumplido) en esta tabla. P2-07 cubre el trabajo de fondo con la consola encendida, con créditos térmicos. No se añade código ni flag.

**Cómo se reabriría.** Solo con evidencia de ejecución propia en standby: un registro reproducible, en consola física, de que un proceso de Garlic realiza cómputo medible con la consola en standby, con consumo y temperatura registrados y sin degradar el modo de reposo del sistema. Con esa evidencia se abriría una línea nueva con su spec y sus pruebas, sin reutilizar el estado de esta propuesta.

## Verificación en consola: reutilización del prefijo del prompt (`2e40338`)

Medido el 2026-12-05 en la consola 1.79 con `pc/probe_prefix_reuse.py` (`prime`, el operador usa el chat de la consola,
`finish`):

- Pasos 1 y 2 (referencia y control): cache hit y la misma respuesta (`Verde, verde, verde`), así que la prueba es determinista.
- Paso 3, después de usar el chat de la consola: `hit=0` y la misma respuesta que la referencia. Veredicto **NOT REPRODUCED**.
- `/v1/stats`: `api_prompt_cache_stale.count = 1`. La invalidación por época de `2e40338` se activó: la API no reutiliza
  un prefijo después de que otro llamador usara el motor.

## Verificación en consola: P1-02 v2 adaptativo frente a K fijo (1.80)

`pc/bench.py`, 30 peticiones por escenario, misma sesión de consola; el perfil adaptativo se activa con
`/data/garlic_spec_adaptive.txt` y se lee al arrancar. Medianas en tokens/s (0 errores en las tandas completas):

| Escenario | K fijo A | Adaptativo | K fijo B (parcial) |
|---|---|---|---|
| short | 29.31 | 29.51 | 29.01 / 29.22 |
| long_context (TTFT) | 16.446 s | 16.439 s | 16.255 s |
| repetitive | 44.84 | 44.78 | 45.23 (16 de 30) |
| unpredictable | 27.72 | 27.35 | — |
| code | 27.92 | 27.70 | — |

La tanda B se cortó dos veces (reposo de la consola; luego se detuvo para pasar a P3-13), pero entre las dos
tandas de K fijo hay la misma dispersión que entre K fijo y adaptativo (−1.4 % a +0.7 %). Veredicto: **empate**; el
adaptativo no supera al K fijo y K fijo sigue por defecto. P1-02 sigue PARCIAL.
