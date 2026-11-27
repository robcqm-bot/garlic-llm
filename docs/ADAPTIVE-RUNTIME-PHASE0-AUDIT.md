# Garlic Adaptive Runtime — Auditoría Fases 0–4, Matriz P0–P3 y Evidencia Hardware PS4

> **Estado vigente:** `todo+s089.md`. Las tablas iniciales conservan el corte histórico de s060; las actualizaciones posteriores registran los avances medidos.

> **Propósito:** Auditoría técnica verificada en repositorio (*Fases 0–4* de *Garlic Adaptive Runtime*) sin modificar el backlog congelado (`Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx`) ni declarar capacidades de hardware sin medición física en PS4.

---

## 1. Decisión de entorno de ejecución (resuelta por evidencia en código)

**Decisión confirmada en el repositorio:** **100 % Orbis OS / Homebrew PS4 (GoldHEN fake `.pkg`) compilado con el toolchain OpenOrbis**, más módulos portables C99/Python ejecutados y verificados en host (`tests/run.py` + `zig cc`). No existe runtime ni driver de PS4 Linux en el proyecto.

Evidencia verificada en código:
- [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py): empaqueta `IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (**`Garlic LLM` v1.52 instalada y validada en PS4 física**: `41,353,216` B, SHA-256 `03c70ae5...e61a`; **`v1.53` local `PR-40/PR-42` con `LoRA x MTP` por defecto + `POST /v1/sidecar/reload` endurecido**: `41,353,216` B, SHA-256 `d212b079...de802`, aún `PENDING_HARDWARE`) y `IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (`Garlic LLM 4B` **`v1.18` local `PR-42`**: `41,156,608` B, SHA-256 `9013d8a3...d866`, no desplegada), compilando y enlazando los módulos `chat/*.c` (incluyendo `PR-00..PR-42`) contra `-lkernel`, `-lSceGnmDriver`, `-lSceVideoOut`, `-lScePad`, `-lSceUserService`, `-lSceSysmodule`, `-lSceImeDialog`, `-lSceCommonDialog`, `-lSceAudioIn`, `-lSceAudioOut`, `-lSceSystemService`, `-lSceNet`.
- [chat/engine.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/engine.c): asigna VRAM/WC-Garlic mediante `sceKernelAllocateDirectMemory(..., ALIGN_2MB, 3, &off)` y envía comandos GCN con `sceGnmSubmitCommandBuffers` y `sceGnmDrawInitDefaultHardwareState350`.
- **Consecuencia para Fase 2 (`GPU-01..GPU-04`):** toda telemetría o control GPU futuro debe verificar primero qué interfaces reales expone Orbis/`libkernel`/GoldHEN sin asumir sysfs/drm/ioctl de Linux ni selectores propietarios NVIDIA (`SS0`/`SS1`).

---

## 2. Inventario verificado del motor, modelos, kernels y presupuestos

| Área | Evidencia exacta en fuente | Estado |
|---|---|---|
| **Backbone 9B** | `qwen3.5-9b-q4s.bin` + `qwen3.5-9b-mtp.bin` (`#ifdef GARLIC_SPEC`, `build_chat.py`, `chat/engine.h`), `PMQ5` 32 capas (`8` full + `24` DeltaNet), `vocab` `248320 -> 248070` | **Medido en 1.49** (`4510/4512 MiB` directos con Voice + MTP + arena 16 MiB) |
| **Backbone 4B** | `qwen3.5-4b-q4i.bin` (`-DGARLIC_4B`, sin MTP head, `PMQ5` `hidden=2560`, `inter=9216`, `2259.3 MiB` región GPU) | Compila con OpenOrbis (`--4b`); ejecución física PS4 **PENDING_HARDWARE** |
| **Voz (ASR / TTS)** | `parakeet-v3-q4i.bin` (`338 MiB` en flexible RAM), `chatterbox-t3.bin` (`320 MiB`), `chatterbox-s3gen-mf.bin` | Operativo en 1.49 |
| **Kernels GCN** | SWAR `q4s`/`q3s`, KV 4-bit TurboQuant `8192+8192` (`kv_split`), `lora_mv`/`lora_mvr` + **`lora_a`/`lora_b` 256T multi-CU coalesced (`PR-38`, `shaders/lora.h`, 9B `134` / 4B `88` kernels)** (`chat/engine.c`) | **Medido `lora_mv`/`lora_mvr` (`1.50`/`1.51`) y `lora_a`/`lora_b` (`1.52` PS4: K0 `25.67–26.02 tok/s`, `lora_spec_fixed` `46.352–47.878 tok/s`)**; **`4B 1.18`** sigue **`PENDING_HARDWARE`** |
| **Presupuesto arena LoRA** | `LORA_DEFAULT_MIB = 16u` (9B, `chat/main.c`), `64u` (`GARLIC_4B`), `LORA_MAX_BIN = 64 MiB` (`chat/lora.h:33`), `LORA_MAX_RANK = 64`; asignador dual `PR-30` (`chat/lora.c:352-363`) para bloques `< size/4` en **`1.50`** | **Medido en `1.50`** ([lora-hotswap-3spec-150-pr30.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-3spec-150-pr30.json)): **`12` saltos directos (`3` ciclos × `3` especialistas) con `defrag_fallback_count = 0`** (`13,271,552` B hw -> `0` B, `16.874 tok/s` mediana, guarda overflow `409` fail-closed PASS); cierra el `409` observado en `1.49` |
| **Módulos LoRA y capas dispersas** | `wgu`, `wdown`, `wo`, `wout`, `wqkv`, `w_in` (`chat/lora.h:48`); `PR-28` agrega split `in_proj_{qkv,z,b,a}` + `target_modules` cualificados por capa + `--allow-sparse-layers` ([pc/import_lora.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/import_lora.py)) | **Censo HF v2 (`60` 9B + `60` 4B, [lora-census-v2-2026-11-23.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-census-v2-2026-11-23.json))**: **0 `REFUSED_TARGETS`** en 9B (`2` arena + `2` importables `>16 MiB`) y salto **`2 -> 13` compatibles en 4B**; **3/3 Apache-2.0 9B validados en `1.49` y `1.50`**: `chart-qa-real`, `qwen35-9b-terse`, `chaincheck-judge` (`6,553,760` B) |
| **Guardia GPU pending** | `eng.gpu_pending` bloquea reciclado/retiro y detiene CPU (`chat/api_run.inc:425`, `tests/engine_gpu_pending_test.c`) | Verificado en host |
| **Carrera post-200 `503 busy`** | `active` + `api_release_busy(job)` antes de `200 OK` / `[DONE]` (`8865018`, `chat/api.c`, `chat/api_run.inc`, `chat/main.c`) | **Medido en PS4 `1.50`** ([validate-150-hardware-2026-11-23.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-150-hardware-2026-11-23.json)): **`0/160` `503 busy`** en 2×20 ciclos sin espera (`lora_activated=20=retired=freed`) |
| **Endpoint Sidecar HTTP** | `POST /v1/sidecar` (`api_sidecar_handle`, mutex `sidecar_mu`, `/data/garlic_firewall.txt` + `/data/garlic_sidecar_clients.txt`, fail-closed `403`, aislado de cola GPU) | **Medido en PS4 `1.50`**: `401` sin key, `400 invalid_body`, **`403 sidecar_denied` (`0–31 ms`) incluso durante decodificación GPU `running`**; fixture `200` con clientes **`PENDING_HARDWARE`** |
| **API Catálogo/Router + Input PS** | `GET /v1/experts`, `POST /v1/experts/route` (`PR-32`, `/data/garlic_experts.json` opcional, OpenAPI `1.50` `13` rutas, puro CPU) y triggers PS nativos `Wheel / Win / Pause` (`PR-31` hacia `Garlic-PS.elf` + `USB-KBM.elf` `330be46`) | **Medido en PS4 `1.50`**: `openapi 1.50` (`13` rutas), `GET /v1/experts` `200` (`15–16 ms`, `4510/4512 MiB`), `POST /v1/experts/route` `400`/`404` (`0–16 ms`) concurrentes durante GPU `running`; `Garlic-PS.elf` / `XCP_BTN_PS` **`PENDING_HARDWARE`** |

---

## 3. Evidencia GPU observada en PS4 `1.49` y protocolo experimental (`GPU-01..GPU-04`)

| Experimento | Pregunta técnica | Estado y evidencia real medida en PS4 Base/Slim `1.49` | Política de seguridad / Siguiente |
|---|---|---|---|
| **GPU-01: frecuencias / deriva** | ¿La GPU reduce SCLK durante inferencia sostenida? | **Medido** ([gpu01-sustained-drift-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu01-sustained-drift-149.json)): en `24` corridas consecutivas × `192` tokens (`4,608` tokens) justo tras barrido hasta `6,384` tokens: mediana Q1 **`40.460`** vs Q4 **`40.401 tok/s`** (**`-0.15 %`**; `code` `47.981 -> 47.942 tok/s`, `-0.08 %`; `prose` `32.929 -> 32.878 tok/s`, `-0.15 %`; `verify_ms/ciclo` `+0.12 %`; `flex_free = 30,408,704 B` constante). Sin throttling observable; falta lectura directa de registro `SCLK` | Observación pasiva sin tocar relojes (**SCLK directo PENDING**) |
| **GPU-02: estados energéticos** | ¿Las transiciones GFX/SDMA introducen latencia? | **Medido** ([gpu02-power-transitions-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu02-power-transitions-149.json), gaps `2, 5, 15, 30 s` tras `4` warm baseline a `46.477 tok/s`): delta `cold_minus_warm` mediana **`+15.55 ms`** (`+0.74 %` sobre `2,088.7 ms`), `prefill +0.7 ms`, `decode -1.35 ms`, `tok/s +0.048`, `flex_free_drift = 0 B`, `transition_penalty_detected = false` | Falta correlación por registro interno C-state/GFX/SDMA (`PENDING_HARDWARE`) |
| **GPU-03: Compute Units** | ¿Existen unidades disponibles desactivadas por política? | Sin acceso verificado a máscaras CU desde homebrew Orbis; **no asume desbloqueo físico de CUs ni selectores NVIDIA `SS0/SS1`** | **PENDING_HARDWARE** |
| **GPU-04: cómputo vs memoria** | ¿Cómo escalan prefill, decode y MTP vs contexto y carga? | **Medido (`1.49`, `1.50`, `1.51` y `1.52` `lora_a`/`lora_b` multi-CU)**: en `1.50` K0 `14.832–18.072 tok/s` y en `1.51` `lora_spec_fixed` `31.651–36.85 tok/s` ([lora-gpu04-spec-151.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-gpu04-spec-151.json)). En **`1.52`** ([lora-gpu04-spec-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-gpu04-spec-152.json), `97..1,359` tok, `flex_spread 0 B`), K0 iguala casi a base (`25.67–26.017` vs `26.148`) y `lora_spec_fixed` alcanza **`47.878`** (`+83.1 %` vs K0 base), **`47.036`** (`+79.88 %`) y **`46.352 tok/s`** (`+77.86 %`), o `98.2 %–101.7 %` de Base MTP `47.094` | Verificar **`1.53` (`LoRA x MTP` default)** y perfil `q3s` vs `q4s` **PENDING_HARDWARE** |

---

## 4. Trazabilidad completa P0–P3 y Adaptive Runtime (`PR-00..PR-27`)

| Prioridad / Fase | PR | Módulo(s) / Evidencia | Host | Gate Hardware PS4 |
|---|---|---|---|---|
| `P0-01`..`P0-03` | `PR-00`..`PR-03` | `telemetry.{h,c}`, `api.{h,c}`, `api_proto.{h,c}`, `firewall.{h,c}` | **PASS** | Activo en consola `1.49` |
| `P1-01` / Fase 1 | `PR-04` + `8865018` + `PR-24` + `PR-28..30` | `lora.{h,c}`, `pc/import_lora.py` (split `w_in` + qualified + sparse), `pc/lora_census_scanner.py`, `pc/lora_quality_eval.py` (`--swap-chain`, `chaincheck-rag`) | **PASS** | **`§6 #1` PASS (`3/3` Apache-2.0 en PS4 `1.49`)**: `chart-qa-real` (`14.45–14.66 tok/s`), `qwen35-9b-terse` (`+16.67 %` `math-terse`, `17.86–18.29 tok/s`), `chaincheck-judge` (`11/12 = 11/12`, `2/12` divergentes, `15.75–15.77 tok/s`); swap rotativo `8` saltos (`13,271,552 -> 0 B`) + fragmentación `409` registrada en `1.49` + guarda overflow `409` fail-closed PASS ([lora-hotswap-3spec-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-3spec-149.json), [lora-quality-eval-chaincheck-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-eval-chaincheck-149.json)); `PR-30` compilado en `1.50` local |
| `P1-02` | `PR-05..06` + `PR-36..43` | `spec_bench.{h,c}`, `spec_control.{h,c}`, `spec_trace.{h,c}`, `engine_spec.inc` (`lora_spec_fixed` default en `1.53` + `/data/garlic_lora_spec.txt`) + `shaders/lora.h` (`lora_a`/`lora_b`) | **PASS** (`65/66`, `1047` `api_run`, `485` `lora`) | **Medido en PS4 `1.52` (`46.352–47.878 tok/s` + `3/3` paridad/calidad + `12/12` saltos directos `lora_spec_fixed`, [validate-152-hardware-2026-11-24.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-152-hardware-2026-11-24.json), [lora-hotswap-3spec-spec-152.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-3spec-spec-152.json))**; validar default **`1.53`** en consola **`PENDING_HARDWARE`** ([pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py)) |
| `P1-03` | `PR-07a1..a3`..`PR-08` | `kvcache.{h,c}`, `kvcache_journal.{h,c}`, `kvcache_registry.{h,c}` (`H1–H10`) | **PASS** | Durabilidad FS PS4 (`§5.6`) y `4B 64 MiB` **PENDING** |
| `P1-04` | `PR-09` | `thermal_gov.{h,c}` | **PASS** | **Experimento B** (sensores/umbrales PS4) **PENDING** |
| `P1-05` | `PR-10` | `ds4_feedback.{h,c}` | **PASS** | **Experimento C** (`scePadSetLightBar`/vibración) **PENDING** |
| `P1-06` | Aplazado (§2) | `Self-Tuning GPU` | Excluido | Requiere `GPU-01..04` completos |
| `P2-01`..`P2-03`, `P2-06`..`P2-10` | `PR-11`..`PR-18` | `memory_rag`, `tool_runtime`, `sidecar`, `sofa_mode`, `bg_sched`, `cpu_auditor`, `time_travel`, `duplex_voice` | **PASS** | Integración física D/D5/FS consola **PENDING** |
| `P2-04` / Release `1.50` / `1.53` | `PR-27, 33, 40, 42, 43` | `POST /v1/sidecar`, **`POST /v1/sidecar/reload`** (`PR-40`/`42` CPU-only + scrub), [pc/sidecar_sdk.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/sidecar_sdk.py), [pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py) | **PASS** (`65/66`, `1047` `api_run`, `5` `sidecar_sdk_test`) | **`0/160` `503 busy` y aislamiento CPU (`0–31 ms`) en `1.50` PS4** ([validate-150-hardware-2026-11-23.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-150-hardware-2026-11-23.json)); reload + fixture `200` en `1.53` **PENDING_HARDWARE** |
| `P3-01..03, 07..08, 12` | `PR-19`..`PR-22` | `worm_archive`, `moe_cache`, `game_gen`, `neural_desktop`, `gameplay_index`, `cluster_coord` | **PASS** | Gates físicos BD-R / DMA / captura / LAN cluster **PENDING** |
| Fase 0 / Fase 2 | `PR-23..24, 29, 35, 37..43` | `capability_router.{h,c}`, `pc/ps4_gpu_profiler.py`, [pc/lora_gpu04_bench.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/lora_gpu04_bench.py), [pc/validate_151_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_151_hardware.py), [pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py), [shaders/lora.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/shaders/lora.h) | **PASS** | **`GPU-01`, `GPU-02`, `GPU-04` base (`1.49`), K0 (`1.50`), `1.51` y `1.52` `lora_a`/`lora_b` medidos**; **`1.53` default**, `GPU-03`, `Slim/Pro` y `SCLK` **PENDING** |
| Fase 4 (Expert Library) | `PR-25, 29, 32, 33, 36, 37` | `expert_catalog.{h,c}`, `/v1/experts`, `/v1/experts/route`, `POST /v1/experts/reload` | **PASS** | **Medido en PS4 `1.51`: reload `3/3` (`16–32 ms` durante GPU `running`) y `400 invalid_experts_catalog` fail-closed PASS** |
| Fase 3 (Quant/Memoria) | `PR-26` + `PR-34` | `quant_budget.{h,c}`, `pc/quant_sensitivity_planner.py`, [pc/quant_error_eval.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/quant_error_eval.py) | **PASS (`Medido_Host`)** | **`q3i` `-22.22 %` bytes (corrección PR-46: `6 MiB/capa` adicionales solo en wdown; wgu ya q3s, `15.71 dB` gaussian vs `11.94 dB` outliers, [quant-q4-vs-q3i-host-eval.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/quant-q4-vs-q3i-host-eval.json))**; benchmark GCN `q3s` en PS4 **PENDING** |
| `P3-04..06`, `P3-09..11` | Gates duros | Pixel Shader JIT, Audio 3D, Cámara, Standby propio, Copiloto framebuffer, Kernel Fusion | Fuera de código host | Bloqueados hasta demostrar acceso/perfil en consola |

---

## 5. Matriz de compatibilidad PS4 (§8 del backlog) y criterios §6

| Área | PS4 Base (`1.49–1.52`) | PS4 Slim | PS4 Pro | Evidencia requerida |
|---|---|---|---|---|
| **Arranque/runtime** | **Medido** (`fw 13.508.001`, boot `51 s`, `4494/4512 MiB` + `16 MiB` LoRA arena = `4510/4512 MiB`) | Pendiente | Pendiente | Arranque, carga y sesión prolongada |
| **GPU/inferencia** | **Medido**: `100ciclosPS4` PASS; `GPU-04` prefill `13.2–14.8 ms/tok` (`45..6384` tok) y decode MTP `30.9–51.0 tok/s`; `GPU-01` drift `-0.15 %` en `24×192` tok; `GPU-02` wake delta `+15.55 ms` (`+0.74 %`, sin penalización en `2–30 s`); LoRA Normal K0: `chart-qa-real` `14.45–14.66`, `chaincheck-judge` `15.75–15.77`, `qwen35-9b-terse` `17.86–18.29 tok/s` (`0.39×–0.79×` vs Base) | Pendiente | Pendiente (`45–56 tok/s` README) | Tokens/s, prefill, decode, `100ciclosPS4` y estabilidad |
| **Memoria disponible** | **Medido**: arena LoRA sin fuga (`13,107,456 B` en `100` ciclos; swap 3 especialistas `8` saltos `13,271,552 -> 0 B` con fallback defrag en `1.49` + guarda overflow `409` fail-closed); `flex_free = 30,408,704 B` invariable en `GPU-01/02/04` | Pendiente | Pendiente | Pico real, límites y no crecimiento tras swaps |
| **Calidad & Seguridad** | **Medido (`1.49–1.52`)**: `3/3` especialistas Apache-2.0 evaluados tanto en K0 (`1.49`/`1.52`) como en **`lora_spec_fixed` (`1.52` `PR-41`/`PR-43`)**: `qwen35-9b-terse` `+33.33 %` [`1/6 -> 3/6`, `6/6` restaurado, `46.324 tok/s`], `chaincheck-judge` paridad `11/12`, `chart-qa-real` paridad `7/10`, y **`12/12` saltos directos con `0` defrag**; `1.53` local (`PR-40`/`PR-42` scrub + `pc/validate_153_hardware.py`) **`PENDING_HARDWARE`** | Pendiente | Pendiente | Despliegue e inspección `1.53` en PS4 ([pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py)), `4B`, Exp. B/C/D/D5 |

**Estado global §6:** **`§6 #1 (3 LoRAs intercambiables y validados) = PASS (3/3 Apache-2.0 en 1.49, 12 saltos directos PR-30 en 1.50, reload/LoRA x MTP en 1.51, `lora_a`/`lora_b` multi-CU + `12/12` saltos directos `lora_spec_fixed` en 1.52)`**, **`host_reproducibility = PASS`**, **`memory_non_growing = PASS (100 ciclos + PR-30 12 saltos + `1.51`/`1.52` flex `30,408,704` B `0` deriva estacionaria + `12/12` saltos `lora_spec_fixed` `0` defrag)`**, **`measured_performance = PASS (en PS4 `1.52`: Base+MTP `47.094`, Base K0 `26.148`, 3 LoRAs K0 `25.67–26.017` y `lora_spec_fixed` `46.352–47.878 tok/s` = `98.2 %–101.7 %` de Base MTP)`**, **`quality_improvement = PASS parcial (`qwen35-9b-terse`: `+16.67 %` en `1.49` K0 y **`+33.33 %`** [`1/6 -> 3/6`, `6/6` restauración] tanto en K0 como en `lora_spec_fixed` [`46.324 tok/s`, `acc=0.838`] en `1.52`; `chart-qa-real` paridad `7/10` en K0 y `lora_spec_fixed`; `chaincheck-judge` paridad `11/12` en K0 y `lora_spec_fixed`)`**; permanecen **`PENDING_HARDWARE`** **despliegue `1.53` (`LoRA x MTP` default + `/data/garlic_lora_spec.txt` + `POST /v1/sidecar/reload` + fixture `/v1/sidecar` `200`, validador listo en [pc/validate_153_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_153_hardware.py))**, **`USB-KBM.elf`/`Garlic-PS.elf` (`XCP_BTN_PS` + `elfldr`)**, **`4B` físico (`1.18`)**, **PS4 Slim / Pro**, lectura directa de registros **`SCLK`/C-state/térmicos**, benchmark GCN **`q3s` mixto**, durabilidad FS **`§5.6`** y **Experimentos B/C/D/D5**.


## Actualización s061 — PS4 1.53 (2026-11-24)

**Medido:** 1.53 instalada, OpenAPI 15 rutas. Recibo `docs/validation/validate-153-hardware-2026-11-24.json`: ok=true, LoRA+MTP default, kill-switch/recovery, Sidecar ping/capabilities/memory-query 200, reload durante GPU running, negativas 401/403 y firewall inválido 400 preservando política previa. Postflight limpio y archivos restaurados.

Recibo `validate-153-hardware-2026-11-24-cold.json` conserva ok=false por rampa inicial 34,603,008 -> 30,408,704 B; todos sus gates funcionales pasaron. Repetición caliente: 5/5 muestras 30,408,704 B, deriva 0 B, ok=true. Cierra default LoRA+MTP y Sidecar 1.53; 4B, FS §5.6, USB/PS y demás gates físicos siguen pendientes. Regresión inicial 64/66; lock Windows api_run suplido por standalone 1047/0 y mock neural_desktop corregido con 2 tests PASS. No se afirma rerun monolítico 66/66.


## Actualización s062 — preflight FS (PR-45)

Candidato local 1.54/4B 1.19 incorpora preflight opt-in de syscalls, sin activar KV persistente. Ver docs/KV-FS-PREFLIGHT.md y docs/validation/kv-fs-preflight-windows.json: reemplazo C rename rechazado en Windows, cleanup limpio. OpenOrbis estricto PASS; 69/69 host PASS desde directorio padre. Atomicidad/durabilidad PS4 y §5.6 siguen PENDING_HARDWARE. PS4 continúa en 1.53 validada; no confundir candidato local con paquete instalado.


## Corrección s062 — geometría de cuantización (PR-46)

El índice 9B declara 32 wgu fmt=8/q3s y 32 wdown fmt=6/q4s. La estimación histórica de 18 MiB/capa contaba otra vez el ahorro de wgu. Ahorro incremental correcto al convertir wdown: 6 MiB/capa; 8 capas DeltaNet liberan 48 MiB calculados (no 4 capas). Ver docs/QUANT-INDEX-GEOMETRY.md y recibos index-aware. Medición host de 15 tiles locales: error incremental contra q4s, sin referencia BF16 ni calidad/GPU inferida. El gate GCN pendiente es la conversión adicional de wdown; q3s ya está en el baseline.


## Ampliación s063 — PS4 1.53 default (PR-46)

Sin override de bench-mode: math-terse 1/6 -> 4/6 (45.414 tok/s, 0.9929x base); ChainCheck paridad 11/12; ChartQA paridad 7/10. Restauración exacta base 6/6, 12/12 y 10/10. Son baterías pequeñas, no una afirmación de mejora universal. Recibos *default-153.json. Swap 12/12, defrag=0, overflow 409 fail-closed, 3/3 base restaurada; terse 47.393–47.790 tok/s. Postflight idle, used=0, leftovers=[], bench-mode ausente, flex=30,408,704 B. PRIVACY_HITS=0. Host 70/70, con controles negativos de índice/layout y muestras locales.


## Actualización s064 — staging de campañas (PR-47)

Subidas de fixtures LoRA con precheck de colisión, límites, SHA256 remoto y rollback explícito. Limpieza solo tras ownership; errores de cleanup impiden complete=true en quality CLI. docs/FTP-FIXTURE-STAGING.md y recibo ftp-fixture-readback-153.json. 71/71 host; 13 controles de staging aislados tras último cambio; PS4 1.53 limpia. No cambia motor ni promueve gates físicos pendientes.


## Actualización s065 — códecs SWAR (PR-48)

Layouts q4s/q3s puros compartidos, oráculo escalar, hashes legacy y roundtrip de3tiles locales con productos enteros exactos. SHA256 completo del modelo local coincide con manifest recuperado. No hay conversión ni nueva medición GPU. Check del convertidor corrige q3s y lifetime de archivos; q3i check falla explícito. 72/72 host +5tests SWAR finales aislados. Ver docs/SWAR-WEIGHT-CODECS.md y recibo q3s-local-layout-verification.json.


## Actualización s066 — PS4 1.54 y tamaño real KV (PR-49)

PS4 OpenAPI1.54, firmware13.508.001, Pro/Neo0. Paquete versionado subido y readback SHA256 exacto; instalación por propietario. FS preflight nativo io_passed=true (write/fsync archivos, rename sobre existente, fsync directorio, verify/ausencia/cleanup). Flag restaurado a ausente y scratch ausente. Esto NO prueba atomicidad concurrente ni durabilidad de corte; ambas siguen false. Recibos kv-fs-preflight-ps4-154.json y validate-154-hardware-{cold,warm}.json: funcionales PASS; frío ok=false por rampa, caliente ok=true con0deriva y postflight limpio.

El registro tenía límite inline4KiB, incompatible con cuerpoTQ real8,650,912B. Nuevo backend L1 por callbacks, límite y presupuesto independientes, propiedad por copia, pico old+new y liberación diferida con borrado de bytes.239checks host PASS (incl. ref snapshotreal),73/73 suite y API1047/0; OpenOrbis estricto y empaquetadoambosmodelos PASS. No allocator nativo habilitado; snapshotcontinuación y FS§5.6 siguen pendientes. Journal64KiB, manifiesto32refs y TimeTravel8refs requieren ampliación antes del snapshot completo. Ver docs/KV-REAL-PAYLOAD-STORAGE.md.

## Actualización s067 — journal de tamaño real e historia inmutable (PR-50)

Verificación por tramos de hasta16KiB con cap explícito y probe EOF; archivo real
8,651,294B. Manifiesto y Time Travel admiten64 referencias; escenarios42/64,
rechazo65, fallos/corrupción/crash simulados y leases balanceados. Se reprodujo y
corrigió sobrescritura de historia por colisiones de ID; lectura de verificación
de manifest/current.tmp evita promover escrituras corruptas. Prueba final47,202/0;
journal327/0 y API1,047/0. OpenOrbis estricto y ambos paquetes PASS, releases
medidos restaurados. No nuevo despliegue ni habilitación de persistencia nativa.
Detalles/límites: docs/KV-JOURNAL-STREAMING.md. journal.log aún64KiB; captura typed,
continuación completa, coherencia y atomicidad/durabilidad PS4 siguen pendientes.

## Actualización s068 — recuperación acotada de logs largos (PR-51)

KvFsOps permite caps separados de bytes/registros del journal, opt-in con lectura
por tramos; legacy conserva64KiB. Recupera108,100B/2,002records con short reads1B
hasta16KiB. Antes de BEGIN se verifica salud y espacio para ambos records; recovery
verifica espacio de cualquier COMMIT reparador. Errores y cap no causan mutaciones.
Cola inválida con COMMIT actual visible permite recuperar, pero bloquea publicar;
si falta ese COMMIT se reconstruye prefijo válido+COMMIT en temp, fsync y readback
SHA/longitud antes de rename+fsyncdir. Matriz de fallos en cada frontera demuestra
retry idempotente y preserva todos los registros completos. Compactación de
historia válida pendiente. No se habilita FS nativo.
Control anterior37 fallos; prueba final173,701/0; journal327/0 y API1,047/0.
OpenOrbis estricto y ambos paquetes PASS; releases medidos restaurados. Detalle en
docs/KV-JOURNAL-STREAMING.md. Continúan pendientes §5.6 y atomicidad/durabilidad.

## Actualización s069 — transferencia tipada y nueva prioridad (PR-52)

Gather/restore de K transpuesto, V-int8+escalas, TQ+tabla y recurrente/carry con
colas/padding cero. View nativa del Engine con bounds, halves y rechazo GpuPending;
no lee GPU ni aprueba coherencia.2056checks PASS con cuerpoTQ8,650,912B y oráculo
independiente. OpenOrbis estricto y paquetes9B/4B PASS, originales restaurados.
No está conectado a endpoint/runtime ni es checkpoint completo. MTP tiene KV y
metadatos/controlador propios además de Hc: deben capturarse o reconstruirse con
prueba de equivalencia. Ver docs/KV-TYPED-TRANSFER.md.

Propietario reorientó prioridades a expertos de programación, creación de imágenes
y vídeos y cultura general. Siguiente sprint: candidatos compatibles y evaluación
con tareas ejecutables; generación visual requiere motor específico, no un LoRA
textual presentado como generador de píxeles. Gates KV completos siguen pendientes.

## Actualización s070 — nuevas áreas y baseline físico (PR-53)

Prioridad del propietario: programación, creación imagen/vídeo y cultura general.
PS4base9B1.54 generó4funciones Python, revisadas por SHA antes de ejecutar:4/4,
4,832checks independientes (dedupe estable, binarysearch primera coincidencia,
RLE, mergeintervalos), sin mutación de inputs ni nuevas deps. Cultura6/6 preguntas
básicas en español, no benchmark exhaustivo. Promptimagen y storyboard12s JSON
estructuralPASS;0imágenes/0vídeos renderizados. Una narraciónU+FFFD;2probes de
acentos posterioresPASS, raíz no confirmada. Postflightidle/activeNone/used0.
Preflight metadata confirma candidatos de coding177/291MB incompatibles conarena
16MiB/ranks64; QuantumCoder20MB se especializa en circuitos cuánticos, no coding
general. No pesos descargados ni nuevos LoRAs validados. Fuentes/recibos y límites
en docs/FOCUSED-EXPERTS.md y docs/validation/focused-experts-*.json.

## Actualización s071 — fuentes amplias y revisiones de autores (PR-54)

El propietario pidió calificación real de expertos, seguimiento de mejoras y
búsqueda fuera deHF. Consultados GitHub/ModelScope/Kaggle/Civitai oficiales además
deHF. Nuevo candidato GitHubruvllm/coding4B: configuración sparse16..31, source
6,033,952B y manifestpinned; no payloaddownload. Scannerestima32layers6MB, cálculo
sparse3,014,776B aún por tensorheader/importcheck. NoPS4validación. ModelScopebranch
checked, Kaggle20modelosprimera página, Civitai3ejemploslandscapeSD1.5; no confundir
formatos/mirrors o LoRAvisual con Qwentext. Fuentes/alcance en recibo multiplaforma.
Terse es ediciónrank1 sin entrenamiento, orientada a brevedad; autor documenta
regresiones más amplias. No experto general de coding por nuestra batería6ítems.
Checker metadata-only versionado,5fuentesHF/GitHub/Civitai con huellas separadas de
pesos/config/licencia/evaluación/docs; no rebasa baseline, no descarga/adopta.
Initial5/5unchanged; SHAfuente de3adaptadoresactuales coincide con archivos locales
validados. ModelScope/Kaggle discovery-only, no coberturaautomática fingida.6tests
unitariosPASS; suite enledger. Sin nuevas dependencias, procesosremotos o deploys.

## Actualización s072 — candidato GitHub y geometría4B (PR-55)

FuenteGitHubcoding4B commitf88f939c...db1f y árbolrealca68c489...302b resueltospor
separado. Corrige etiquetaerrónea del watcher anterior sin cambiarfilehashes/pesos.
Descargaacotada6,033,952B traspreflight, Gitblob+SHAmanifest verificados. Conversión
3,014,776B rank8 alpha16 down_proj16..31; nativeCconsumer16/16paridadoracleF16,
errorL2 máximo0.000651952 respectoFP32 paraentradafija. No es calidad de experto.
SelectorPEFT compartido preflight/importer; se rechazan tensores fuera del selector.
4Bwo/wout son2560x4096, no cuadrados2560x2560: corregidas dimensionescolumna y
validacióníndice. TestsrectangularesyCconsumerPASS;3binarios9BreconvertidosSHAsidénticos.
Host76/76,importer13,census5,watcher6; APISStandalone1047/0. No fuentesruntime
cambiadas. No4Bbackbone enpathsestándarlocal/PS4comprobados; prueba física pendiente.
Ver docs/CODING-4B-GITHUB-CANDIDATE.md. Siguiente: prepararbackbone4Bcompatibley
bateríapareada más fuerte, sin cambiar prioridad de expertoscoding/visual/general.

## Actualización s073 — preparación local 4B (PR-56)

Conversor NumPy sin cloud, tiles64 y SHA fuente completo; seis pruebas incluyen
igualdad de toda salida con referencia independiente y no-clobber. Plan de índice
real306records/2,369,046,528B. Descarga9,319,828,096B y conversión todavía pendientes;
procesos downloader15744/cola1572 observados vivos. No evidencia de modelo completo
ni calidad nueva. ModelScope añadido al watcher por SHA/revisión de archivos;
live6/6unchanged,7tests. Full77/77 y APIStandalone1047/0. No runtime modificado.
Ver QWEN35-LOCAL-CONVERSION.md y todo+s073.md para resumption y límites.

## Actualización s074 — campaña coding real preparada (PR-57)

Collector real sin ejecución + evaluador con revisión de todos los hashes para
C/SQL/LRU.4tests de tooling pasan referencias y detectan bugs conocidos; no son
calidad del modelo. IntentoPS4 API8080refused,0respuestas y receiptincompleto
conservado. Watcher6/6unchanged. Licencia/card4B preservados hashverificados;
descarga y cola siguen pendientes/vivas. Ver REAL-CODING-CAMPAIGN.md y todo+s074.md.

Cierre s074: host78/78 + APIStandalone1047/0; no runtime nativo cambiado.

## Actualización s075 — control conocimiento español (PR-58)

Global-MMLU oficialpinned,14,042preguntas57materias, fuente4,327,396B SHAvalidado
+cardApache2. Piloto114preguntas228requests contrabalanceados yfull28,084preparados.
Toolprepare/collect/compare conscore recalculadoraw, perfiles exactos, formato y
U+FFFD separados.5tests host; no puntuación realnueva (serviciosPS4 timeout).
NoMMLUlogprobofficial ni expertoamplio. Ver KNOWLEDGE-CAMPAIGN.md. Descarga4B ycola
siguenvivas, sin salida completa todavía. No runtimeC cambiado.

Cierre s075: full79/79 + APIStandalone1047/0. Auditoría dataset:2vacías,12duplicadas
(6conrespuestaesperadaduplicada),0U+FFFD. Piloto1casoA/Bincorrectasduplicadas,
Dcorrectadistinta. Casosconservadossinreparaciónsilenciosa,IDs públicos enreceipt.

## Actualización s076 — viabilidad visual nativa (PR-59)

Fuente motor/configs verificadas; C++17 header probe OpenOrbis compila con
_GNU_SOURCE, sin enlace/runtime. Memoria calculada serializada no equivale a peak;
Tiny/Turbo/SD1.5 tienen diferencias de geometría que impiden asumir LoRA común.
Motor no integrado,0renders. Watcher10/10unchanged,7tests; host79/79 yAPI1047/0
previos de runtime inalterado. Primer shard4B5,329,398,688B SHAcompleto verificado,
segundo en curso; cola viva sin conversión todavía. Ver VISUAL-BACKEND-FEASIBILITY.md.

## Actualización s077 — control real y assets4B listos (PR-60)

PS4reconectada1.54/9BsinLoRA. Controlcoding1/3:SQL60PASS,Coverflowrechazado,
LRUfallosconfirmados incluso suministrandoimport(ambiguëdad class-only registrada).
Controlconocimiento163/228(71.49%),70/114ambasórdenes correctas,28cambiossemánticos,
0formato/integridad/truncación. NoLoRAnuevovalidado ni scoreMMLUoficial.
Fuente4B9.319GBSHAcompleta, conversión2,369,046,528B SHA cbcc50ca...bd41a8,
306tensores. Decoder muestral y negativoPASS. Modelo+PKG4B1.19+adapterpair ya enPS4
con lecturaSHAcompleta; NOinstalación/launch. Gate4Bfísico sigue pendiente.
GGMLaislado:129sources verificados,1guardheader, buildhost+Orbis, ELFlinkPASS.
Hostconv2D/GroupNorm2048PASS,negativo650fallos esperados. No runtime integrado.
Última dirección delpropietario: volver al backlog; detener extensión de búsqueda
LoRAs/prompts y conservarpreferencia por modelosmenosrestrictivos con calidad.
Siguiente: gate4B, FSatomicidad/durabilidad y demás pendientes por evidencia física.

## Actualización s078 — gate runtime4B físico cerrado (PR-61)

Instalación/arranque4B1.19 confirmados por propietario; API confirma modelo4B,
versión1.19 y arena64MiB.4smokes exactosPASS, incluido México enJSONUTF8 correcto.
100ciclos base->adaptador->base, con ambas clases de dispatchGPU positivas en cada
ciclo, recuperación de salida base, refs0 yused0 después de desactivar. Últimos20
samplesflex396,361,728B constantes, deriva0. No equivalente a experto de calidad.
Fixture cero rank64/wgu24capas64,487,576B (61.5MiB) validada en consumidorC yGPU;
reserva64,487,680B. Overflow3,014,912B rechazado409 dejando activo y salida intactos;
desactivar libera todo, adaptador pequeño recupera. Fixture propia borrada trasSHA
completo y ausencia verificada; archivos del propietario conservados.
FS4B no ejecutó opt-in (sin reporte enbootlog); no inferir atomicidad/durabilidad.
Host inicial78/79 por WinError5 al limpiar exe temporal. Reintentos SOLOcleanup
propioWindowsPermissionError,6intentos/1.55s, sin ocultar persistentes ni repetir
pruebas.4tests de regresión y mockrealPASS; suite final80/80, API1047/0. No runtime
C/paquetes cambiados. Receipt native4b-119-runtime-validation.json y todo+s078.md.


## Actualización s079 — observación FS concurrente nativa (PR-62)

4B1.20 instalado por propietario, APIversion/modelo/idle verificados. Diagnóstico
opt-in2 antesGPU: serial9pasosPASS; control2replaces/8reads detectó1hueco deliberado.
Positivo128replaces/341reads(340durantewriter),128transiciones,last_epoch128,
0missing/invalid/backwards/error/cleanup. Flagpropio originalmenteausente restaurado
conguard,3scratchausentes;2smokesinferencia exactosPASS. Receipt público
native-fs-concurrent-4b-120.json. Observación finitaPASS; NO prueba universal ni
power-lossdurability, no persistencia/caps nativas habilitadas.
HostMoveFileEx falló error5 durante replace; corregido con FileRenameInfoExPOSIX
sinretries/unlink.10repeticionesPASS. Colisión de tests concurrentes en scratchfijo
provocó otro81/82; aisladosporPID,2ejecutoresparalelosPASS. Final82/82, API1047/0,
strictC99host/Orbis ybuilds4B1.20/9B1.55PASS.9B1.55solo local, no medido.
Collector estricto distinguebackendPOSIX/Windows, nunca promuevedurabilidad.
Aprendizaje conservado en KV-FS-PREFLIGHT.md; tooldeterminista y aislamientoPID,
sin skill/dependencia nueva. Siguiente: protocolo físico separado de recuperación/
pérdidaenergía antes delbackendKVnativo. DOCXcongelado intacto, no push.


## Actualización s080 — registros entre relanzamientos nativos (PR-63)

4B1.21 instalado porpropietario, API1.21/4B/idle. Frontera4 (fsyncfile+rename+
fsyncdir) ennamespace privado conrunID: preparemask4094,oldbaselinesynced,
currentNEW/nextMISSING; tras cierre/reapertura manual confirmados, verifyreadonly
mask0,currentNEW/nextMISSING,error0.2smokes exactosPASS. Esto es apprelaunch,
NOreboot/powerloss ni KVnativo integrado. Receipt native-fs-recovery-4b-121.json.
Flagpropio originalmenteausente restaurado conguard. Directorio0700 FTPvisible
pero traversal/SIZErefusados; causaerrno no confirmada. Recordverificado completo
pornativo, NOhashFTP. Experimento privado retenido, sin weakeningpermisos/CLEAN.
C694checks yPy5casos, full84/84, API1047/0; strictC99host/Orbis ybuilds1.56/4B1.21.
Planificador/recolector estricto mantiene false durabilidad/caps. Aprendizajes y
límites en KV-FS-RECOVERY-PROBE.md; mismoPKGadmitefronteras1..4/prepare/verify.
Siguiente: backendPOSIXjournal ennamespaceexperimental, no promovercapsproducción;
pérdidaenergía necesita protocoloexterno separado. DOCXcongelado intacto, no push.


## s082 / PR-64 — 9B con biblioteca local, Wikipedia offline y comparación RAG

Dirección actual: 9B; LoRAs/persistencia avanzada/multimodelos pausados. ClientePC
con SQLiteFTS5+Kiwix autorizado solo loopback; expansión/selección opt-in/respuesta
por GPU nativaPS4. No nueva pantalla/ruta RAG en la app. Índicev2:98fuentes,
158583fragmentos/24dominios; Wikipedia13.3GB con SHA del editor verificado.
ExtracciónPDF por bloques, política versionada;15páginas de3PDF conservan todos
los caracteres no blancos con menos relleno. No implica tablas/OCR perfectos.
Programación:0/3base->1/3RAG, mismo resultado al invertir orden (3tareas únicas).
Piloto amplio8preguntas/16respuestas:8/8base y7/8RAG completas,81.783s/317.671s;
no mejora general demostrada. Se conservan errores de recuperación y respaldo,
no se deduce verdad de identificadores de cita. SelecciónGPU separada mejoró
pasajes pero aún confundió una tabla; no habilitada por defecto. API limita15000
bytes de texto; guard14500UTF8 añadido. Informe docs/validation/native9b-rag-s082.json.
Full88/89 por enlaceWindowsPermissionDenied; misma prueba independiente1047/0;
21casosRAG finalesPASS. FuenteC nativa intacta, sin despliegue/push ni cambioDOCX.
Próximo: estructura de fragmentos y verificación numérica antes de ampliar corpus.


## s083 / PR-65 — límites de fragmentos y auditor numérico, medición nativa pendiente

Índice final v3:98fuentes/195656fragmentos/24dominios; secciones y tablas separadas,
encabezados en FTS/contexto y estructura HTML para Wikipedia offline. Snapshot,
protocolo de las mismas8preguntas, criterios y software congelados. Se conservan
v1/v2 y todos los resultados s082. El prototipo con fallo de bloquePDF vacío no
se usa en la comparación; final limpio sin fallos e integridadSQLite/FTS correcta.
Auditor: propuestaGPU más citas literales y cálculoDecimal acotado; no ejecuta
código generado ni sustituye el borrador. No demuestra unidades/semántica/fórmula.
Regresión91/91 con salida nueva, API1047/0,30casosRAG finalesPASS. CódigoC intacto.
API PS4 rechaza conexión:0/16respuestas nuevas; calidad/latencia nativas PENDIENTES.
Informe docs/validation/native9b-rag-s083.json. Sin LoRAs, persistencia ni despliegue.


## s084 / PR-66 — medición nativa RAG y revisión de fuentes propuestas

Comparación v2 terminada en PS4/API1.54:16respuestas/8preguntas de desarrollo,
base3correctas4incorrectas1porverificar, RAG4correctas2incorrectas2porverificar.
Evaluación manual no ciega con criterios previos; no autoevaluación del9B ni exactitud
poblacional. Ambas8/8generaciones completas;96.453s frente600.889s,6.23xlatencia.
Mejoran transporte vegetal y resultado financiero; persisten afirmaciones no
respaldadas/incorrectas. Sin cambio de corpus ni mejores reintentos. Informe s084.
Después de la tanda se corrige pase numérico de una frase con una segunda cifra
sin comprobar; se conserva contraejemplo, y replay sin nuevas generaciones no
cambia los16estados del auditor. Regresión91/91, sin C/despliegue/push.
Lastbook revisado a commit fijo:14guías,819referencias/223IDs; candidato selectivo,
paquetes/permisos no verificados por403 del manifiesto. No se admite corpus nuevo.
Referencia baremetal0.6B revisada sin ejecutar; no demuestra recuperación de2GB ni
operación del9BGPU sinOrbis. Detalles y límites en todo+s084.md y docs/knowledge/.


## s085 / PR-67 — diagnóstico controlado antes de ampliar corpus

76 solicitudes GPU PS4, sin corpus nuevo. Mensajes base/RAG congelados y modos
normal/MTP alternados: normal4/8base y7/8RAG; MTP3/8base+1porverificar y
4/8RAG+2porverificar. Revisión manual no ciega de ocho preguntas de desarrollo;
no exactitud poblacional ni nueva campaña integral de recuperación/auditoría.
Música/finanzas idénticas en tres ejecuciones por modo, diferentes entre modos.
Paridad del motor queda abierta; no atribuir todo al modelo original. Prompt y
cobertura también contribuyen; fichas conocidas no eliminan errores de música.
Tokenizador8/8prompts; referencia CPU primer token coincidente, alcance limitado.
Selector restaurado,9B idle/sinLoRA, suite92/92. Registro de candidatos mejorado.
Detalles: todo+s085.md y docs/validation/native9b-diagnosis-s085.json.
Siguiente gate: instrumentar primer estado divergente normal/MTP, corpus congelado.


## s086 / PR-68 — candidato de paridad MTP, gate físico pendiente

Inspección identifica selección SWAR por batch con topologías de suma diferentes.
Candidato1.57 hace productos target con el kernel single-row de normal; prefill
y borrador intactos. fixed_legacy/fixed_probe aportan controles. No se declara
causa única ni paridad corregida: falta ejecución GPU del candidato. Baseline1.54
repetido6solicitudes reproduce música/finanzas, selector restaurado. Paquete1.57
transferido/verificado, instalación manual solicitada. Corpus sin cambios.
Suite94/94, API1047checks, builds9B/4B PASS. Informe todo+s086.md y
docs/validation/native9b-mtp-s086.json; siguiente gate físico antes de ampliar corpus.


## s087 / PR-69 — paridad greedy1.58 validada en GPU

1.57 pasa productos canónicos pero falla respuestas:2/16. Se conserva el fallo.
Sondeo1.58 localiza salida DeltaNet distinta con estado confirmado idéntico;
normal/target comparten kernels compilados y límites de redondeo. Matrices y
operaciones canónicas0diferencias. Gate16/16entradas completas idénticas, con
2494propuestos/1417aceptados. Música/finanzas tres repeticiones por modo idénticas.
122solicitudesGPU entre1.57/1.58, todos los selectores restaurados. Corpus congelado.
Tiempo normal249.640s/fixed289.844s para2664tokens:16.1%más latencia, no aceleración.
Suite94/94, API1047checks, builds9B/4B PASS. Alcance9B sinLoRA,temp0; no exactitud
RAG poblacional ni validación estocástica/4B. Informe native9b-mtp-s087.json.
Siguiente: recuperar velocidad conservando gates; no ampliar corpus todavía.


## s088 / PR-70 — MTP1.59 recupera velocidad con paridad en el mismo arranque

SWAR agrupa tokens manteniendo waves/split de normal para un token; control
fixed_serial conserva1.58 en el mismo arranque. 18 combinaciones matriciales y
operadores canónicos0diferencias. Gate16/16entradas completas idénticas en los
tres modos,2656tokens,2500propuestos/1406aceptados, contadores MTP iguales.
Wall normal247.954s/fixed217.362s/serial289.484s:12.34%menos tiempo vsnormal,
24.91%menos vsserial; umbral previo5%PASS. Música/finanzas tres veces por modo
idénticas;70solicitudesGPU. Selector restaurado,APIidle,LoRA=None,corpusintacto.
Límite:16respuestas normales difieren del arranque1.58 con iguales entradas;
causa no aislada,autotuning hipótesis. Sin promesa cross-boot/calidadpoblacional.
Host94/94,API1047,parser40,dispatch33,evaluador21,recolector8,builds9B/4BPASS.
Backlogv1.1 autorizado conserva31IDs/26propuestas; solo secuencia/gates revisados.
Informes: native9b-mtp-s088.json,backlog-revision-s088.json,
MTP-PERFORMANCE-s088.md,BACKLOG-PRIORITIES-s088.md. Siguiente:topologías entre
arranques y evals reservadas por tarea antes de expandir corpus o adaptadores.


## s089 / PR-71 — perfil9B1.60 reproducible con velocidad conservada

Autotuning cambia6/9formas entre registros y dos variantesn=1.1.60fija perfil
incluyendo prefill/normal/borrador y mantiene MTPbatched. Replay de perfil anterior
reproduce16/16respuestas1.58 en el mismo proceso; suficiencia causal demostrada
para las diferencias observadas. Dos procesos1.60 distintos mantienen perfil efectivo
idéntico pese a6/9cambios timed.18sondeos matriciales/operadores por proceso0diff.
32/32entradas completas y102registros iguales a1.59,2656tokenspor modo/proceso,
2500propuestos/1406aceptados. Normal248.876/249.279s,fixed217.452/217.581s,
serial289.737/289.686s:12.63–12.72%menos tiempo vsnormal; +0.041–0.101%vs217.362s
fixed1.59. Gate previo5%PASS.124solicitudesGPU,selectorrestaurado,corpusintacto,
API1.60idle/9B/LoRA=None. Host95/95,API1047,dispatch78,parser48,evalparidad22,
evalarranques9,recolector10;builds/strictC9B/4BPASS. Dos arranques de app,noapagados,
calidadRAGpoblacional,LoRAs,adaptive,estocástico o4BGPU. Informes MTP-BOOT-s089.md,
native9b-boot-s089.json. Siguiente:evals reservadas por tarea,corpus congelado.
