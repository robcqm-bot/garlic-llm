# Garlic Adaptive Runtime — Auditoría Fases 0–4, Matriz P0–P3 y Evidencia Hardware PS4

> **Propósito:** Auditoría técnica verificada en repositorio (*Fases 0–4* de *Garlic Adaptive Runtime*) sin modificar el backlog congelado (`Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx`) ni declarar capacidades de hardware sin medición física en PS4.

---

## 1. Decisión de entorno de ejecución (resuelta por evidencia en código)

**Decisión confirmada en el repositorio:** **100 % Orbis OS / Homebrew PS4 (GoldHEN fake `.pkg`) compilado con el toolchain OpenOrbis**, más módulos portables C99/Python ejecutados y verificados en host (`tests/run.py` + `zig cc`). No existe runtime ni driver de PS4 Linux en el proyecto.

Evidencia verificada en código:
- [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py): empaqueta `IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (`Garlic LLM` **v1.50** instalada y verificada en PS4 física con `PR-27` + `PR-30..PR-32`: `41,353,216` B, SHA-256 `cf8a9c87...c8c52e`) y `IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (`Garlic LLM 4B` v1.17 local: `41,156,608` B, SHA-256 `4a652fbd...7fc00`, no desplegada), compilando y enlazando los 47 módulos `chat/*.c` (incluyendo `PR-00..PR-32`) contra `-lkernel`, `-lSceGnmDriver`, `-lSceVideoOut`, `-lScePad`, `-lSceUserService`, `-lSceSysmodule`, `-lSceImeDialog`, `-lSceCommonDialog`, `-lSceAudioIn`, `-lSceAudioOut`, `-lSceSystemService`, `-lSceNet`.
- [chat/engine.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/engine.c): asigna VRAM/WC-Garlic mediante `sceKernelAllocateDirectMemory(..., ALIGN_2MB, 3, &off)` y envía comandos GCN con `sceGnmSubmitCommandBuffers` y `sceGnmDrawInitDefaultHardwareState350`.
- **Consecuencia para Fase 2 (`GPU-01..GPU-04`):** toda telemetría o control GPU futuro debe verificar primero qué interfaces reales expone Orbis/`libkernel`/GoldHEN sin asumir sysfs/drm/ioctl de Linux ni selectores propietarios NVIDIA (`SS0`/`SS1`).

---

## 2. Inventario verificado del motor, modelos, kernels y presupuestos

| Área | Evidencia exacta en fuente | Estado |
|---|---|---|
| **Backbone 9B** | `qwen3.5-9b-q4s.bin` + `qwen3.5-9b-mtp.bin` (`#ifdef GARLIC_SPEC`, `build_chat.py`, `chat/engine.h`), `PMQ5` 32 capas (`8` full + `24` DeltaNet), `vocab` `248320 -> 248070` | **Medido en 1.49** (`4510/4512 MiB` directos con Voice + MTP + arena 16 MiB) |
| **Backbone 4B** | `qwen3.5-4b-q4i.bin` (`-DGARLIC_4B`, sin MTP head, `PMQ5` `hidden=2560`, `inter=9216`, `2259.3 MiB` región GPU) | Compila con OpenOrbis (`--4b`); ejecución física PS4 **PENDING_HARDWARE** |
| **Voz (ASR / TTS)** | `parakeet-v3-q4i.bin` (`338 MiB` en flexible RAM), `chatterbox-t3.bin` (`320 MiB`), `chatterbox-s3gen-mf.bin` | Operativo en 1.49 |
| **Kernels GCN** | SWAR `q4s`/`q3s`, KV 4-bit TurboQuant `8192+8192` (`kv_split`), `k_lora_mv` / `k_lora_mvr` (`chat/engine.c:210-211`) | **Medido en 1.49** (Base+MTP y 2 LoRAs en NORMAL K0) |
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
| **GPU-04: cómputo vs memoria** | ¿Cómo escalan prefill, decode y MTP vs contexto y carga? | **Medido** ([gpu04-context-sweep-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu04-context-sweep-149.json), `15` corridas `45..6,384` prompt tokens): prefill escala casi linealmente de `0.617 s` (`45` tok, `13.70 ms/tok`) a **`66.332 s`** (`4,635` tok, `14.31 ms/tok`) y **`94.517 s`** (`6,384` tok, `14.81 ms/tok`, +`12 %` por atención en las 8 capas full); decode MTP alcanza **`51.036 tok/s`** (`repetitive` `100 %` accept -> `43.171 tok/s` a `6,384` tok), **`47.068 -> 41.732 tok/s`** (`code` `88.41 %` accept) y **`30.918–33.541 tok/s`** (`prose` `43–50 %` accept), con `gpu_verify_share = 91.0–91.7 %` | Perfiles por kernel (`q4s` vs `q3s` y `k_lora_mv` LoRA×MTP) pendientes en `1.50+` |

---

## 4. Trazabilidad completa P0–P3 y Adaptive Runtime (`PR-00..PR-27`)

| Prioridad / Fase | PR | Módulo(s) / Evidencia | Host | Gate Hardware PS4 |
|---|---|---|---|---|
| `P0-01`..`P0-03` | `PR-00`..`PR-03` | `telemetry.{h,c}`, `api.{h,c}`, `api_proto.{h,c}`, `firewall.{h,c}` | **PASS** | Activo en consola `1.49` |
| `P1-01` / Fase 1 | `PR-04` + `8865018` + `PR-24` + `PR-28..30` | `lora.{h,c}`, `pc/import_lora.py` (split `w_in` + qualified + sparse), `pc/lora_census_scanner.py`, `pc/lora_quality_eval.py` (`--swap-chain`, `chaincheck-rag`) | **PASS** | **`§6 #1` PASS (`3/3` Apache-2.0 en PS4 `1.49`)**: `chart-qa-real` (`14.45–14.66 tok/s`), `qwen35-9b-terse` (`+16.67 %` `math-terse`, `17.86–18.29 tok/s`), `chaincheck-judge` (`11/12 = 11/12`, `2/12` divergentes, `15.75–15.77 tok/s`); swap rotativo `8` saltos (`13,271,552 -> 0 B`) + fragmentación `409` registrada en `1.49` + guarda overflow `409` fail-closed PASS ([lora-hotswap-3spec-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-3spec-149.json), [lora-quality-eval-chaincheck-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-quality-eval-chaincheck-149.json)); `PR-30` compilado en `1.50` local |
| `P1-02` | `PR-05`..`PR-06` | `spec_bench.{h,c}`, `spec_control.{h,c}`, `spec_trace.{h,c}`, `pc/spec_sampling_oracle.py` | **PASS** | **`LoRA x MTP` unvalidated** (`503` fail-closed activo) **PENDING** |
| `P1-03` | `PR-07a1..a3`..`PR-08` | `kvcache.{h,c}`, `kvcache_journal.{h,c}`, `kvcache_registry.{h,c}` (`H1–H10`) | **PASS** | Durabilidad FS PS4 (`§5.6`) y `4B 64 MiB` **PENDING** |
| `P1-04` | `PR-09` | `thermal_gov.{h,c}` | **PASS** | **Experimento B** (sensores/umbrales PS4) **PENDING** |
| `P1-05` | `PR-10` | `ds4_feedback.{h,c}` | **PASS** | **Experimento C** (`scePadSetLightBar`/vibración) **PENDING** |
| `P1-06` | Aplazado (§2) | `Self-Tuning GPU` | Excluido | Requiere `GPU-01..04` completos |
| `P2-01`..`P2-03`, `P2-06`..`P2-10` | `PR-11`..`PR-18` | `memory_rag`, `tool_runtime`, `sidecar`, `sofa_mode`, `bg_sched`, `cpu_auditor`, `time_travel`, `duplex_voice` | **PASS** | Integración física D/D5/FS consola **PENDING** |
| `P2-04` / Release `1.50` | `PR-27` + `PR-33` | `POST /v1/sidecar`, [pc/validate_150_hardware.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_150_hardware.py), `build_chat.py` `1.50` instalado | **PASS** (`62/63`+`1040`) | **`0/160` `503 busy` y aislamiento CPU (`0–31 ms`) en `1.50` PS4** ([validate-150-hardware-2026-11-23.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/validate-150-hardware-2026-11-23.json)); fixture `200` con `/data/garlic_sidecar_clients.txt` **PENDING** |
| `P3-01..03, 07..08, 12` | `PR-19`..`PR-22` | `worm_archive`, `moe_cache`, `game_gen`, `neural_desktop`, `gameplay_index`, `cluster_coord` | **PASS** | Gates físicos BD-R / DMA / captura / LAN cluster **PENDING** |
| Fase 0 / Fase 2 | `PR-23`..`PR-24` + `PR-29` | `capability_router.{h,c}`, `pc/adaptive_bench_harness.py`, `pc/ps4_gpu_profiler.py` | **PASS** | **`GPU-01`, `GPU-02` (`+15.55 ms` mediana) y `GPU-04` medidos en `1.49`**; `GPU-03`, `Slim/Pro`, registros `SCLK`/C-state **PENDING** |
| Fase 4 (Expert Library) | `PR-25` + `PR-29` + `PR-32` + `PR-33` | `expert_catalog.{h,c}`, `pc/expert_catalog_tool.py`, `GET /v1/experts` + `POST /v1/experts/route` | **PASS** | **Catálogo `3/3` (`1.49`), `PR-30` `12` saltos sin defrag y rutas HTTP `/v1/experts*` en PS4 `1.50` PASS** |
| Fase 3 (Quant/Memoria) | `PR-26` + `PR-34` | `quant_budget.{h,c}`, `pc/quant_sensitivity_planner.py`, [pc/quant_error_eval.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/quant_error_eval.py) | **PASS (`Medido_Host`)** | **`q3i` `-22.22 %` bytes (`18 MiB/capa`, `15.71 dB` gaussian vs `11.94 dB` outliers, [quant-q4-vs-q3i-host-eval.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/quant-q4-vs-q3i-host-eval.json))**; benchmark GCN `q3s` en PS4 **PENDING** |
| `P3-04..06`, `P3-09..11` | Gates duros | Pixel Shader JIT, Audio 3D, Cámara, Standby propio, Copiloto framebuffer, Kernel Fusion | Fuera de código host | Bloqueados hasta demostrar acceso/perfil en consola |

---

## 5. Matriz de compatibilidad PS4 (§8 del backlog) y criterios §6

| Área | PS4 Base (`1.49`) | PS4 Slim | PS4 Pro | Evidencia requerida |
|---|---|---|---|---|
| **Arranque/runtime** | **Medido** (`fw 13.508.001`, boot `51 s`, `4494/4512 MiB` + `16 MiB` LoRA arena = `4510/4512 MiB`) | Pendiente | Pendiente | Arranque, carga y sesión prolongada |
| **GPU/inferencia** | **Medido**: `100ciclosPS4` PASS; `GPU-04` prefill `13.2–14.8 ms/tok` (`45..6384` tok) y decode MTP `30.9–51.0 tok/s`; `GPU-01` drift `-0.15 %` en `24×192` tok; `GPU-02` wake delta `+15.55 ms` (`+0.74 %`, sin penalización en `2–30 s`); LoRA Normal K0: `chart-qa-real` `14.45–14.66`, `chaincheck-judge` `15.75–15.77`, `qwen35-9b-terse` `17.86–18.29 tok/s` (`0.39×–0.79×` vs Base) | Pendiente | Pendiente (`45–56 tok/s` README) | Tokens/s, prefill, decode, `100ciclosPS4` y estabilidad |
| **Memoria disponible** | **Medido**: arena LoRA sin fuga (`13,107,456 B` en `100` ciclos; swap 3 especialistas `8` saltos `13,271,552 -> 0 B` con fallback defrag en `1.49` + guarda overflow `409` fail-closed); `flex_free = 30,408,704 B` invariable en `GPU-01/02/04` | Pendiente | Pendiente | Pico real, límites y no crecimiento tras swaps |
| **Calidad & Seguridad** | **Medido**: `3/3` especialistas Apache-2.0 (`qwen35-9b-terse` `+16.67 %` en `math-terse`, `6/6` divergentes, `6/6` restaurado; `chart-qa-real` `7/10 = 7/10`, `10/10` restaurado; `chaincheck-judge` `11/12 = 11/12`, `2/12` divergentes `cc08`/`cc09`, `12/12` restaurado); carrera `503 busy`, `/v1/sidecar` y `PR-30` en **`1.50` local** (aún no desplegado) | Pendiente | Pendiente | Despliegue e inspección `1.50` en PS4, `4B`, Exp. B/C/D/D5 |

**Estado global §6:** **`§6 #1 (3 LoRAs intercambiables y validados) = PASS (3/3 Apache-2.0 en 1.49 y 12 saltos directos PR-30 en PS4 1.50)`**, **`host_reproducibility = PASS`**, **`memory_non_growing = PASS (100 ciclos + PR-30 12 saltos 0 defrag + flex 30,408,704 B estacionario 0 deriva en 1.50)`**, **`measured_performance = PASS (9B Base+MTP, GPU-01/02/04, 3 LoRAs Normal K0 y CPU routes 0–31 ms bajo carga GPU en 1.50)`**, **`quality_improvement = PASS parcial (1/3 LoRAs mejora neta: qwen35-9b-terse +16.67 %; chart-qa-real empate 7/10; chaincheck-judge empate argmax 11/12)`**; permanecen **`PENDING_HARDWARE`** **`USB-KBM.elf`/`Garlic-PS.elf` (`XCP_BTN_PS` + `elfldr`)**, **`LoRA x MTP`**, **`4B` físico (`1.17`)**, **PS4 Slim / Pro**, lectura directa de registros **`SCLK`/C-state/térmicos**, benchmark GCN **`q3s` mixto**, fixture `/v1/sidecar` `200`, durabilidad FS **`§5.6`** y **Experimentos B/C/D/D5**.
