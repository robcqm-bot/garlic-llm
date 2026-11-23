# Garlic Adaptive Runtime — Auditoría Fases 0–4, Matriz P0–P3 y Evidencia Hardware PS4

> **Propósito:** Auditoría técnica verificada en repositorio (*Fases 0–4* de *Garlic Adaptive Runtime*) sin modificar el backlog congelado (`Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx`) ni declarar capacidades de hardware sin medición física en PS4.

---

## 1. Decisión de entorno de ejecución (resuelta por evidencia en código)

**Decisión confirmada en el repositorio:** **100 % Orbis OS / Homebrew PS4 (GoldHEN fake `.pkg`) compilado con el toolchain OpenOrbis**, más módulos portables C99/Python ejecutados y verificados en host (`tests/run.py` + `zig cc`). No existe runtime ni driver de PS4 Linux en el proyecto.

Evidencia verificada en código:
- [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py): empaqueta `IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (`Garlic LLM` **v1.50** local verificada: `41,353,216` B, SHA-256 `de5f1063...82a49d7`, no subida a consola) y `IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (`Garlic LLM 4B` v1.17: `41,156,608` B, SHA-256 `4f9b4033...32b363d5`), compilando y enlazando los 47 módulos `chat/*.c` (incluyendo todos los módulos portables `PR-00..PR-27`) contra `-lkernel`, `-lSceGnmDriver`, `-lSceVideoOut`, `-lScePad`, `-lSceUserService`, `-lSceSysmodule`, `-lSceImeDialog`, `-lSceCommonDialog`, `-lSceAudioIn`, `-lSceAudioOut`, `-lSceSystemService`, `-lSceNet`.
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
| **Presupuesto arena LoRA** | `LORA_DEFAULT_MIB = 16u` (9B, `chat/main.c`), `64u` (`GARLIC_4B`), `LORA_MAX_BIN = 64 MiB` (`chat/lora.h:33`), `LORA_MAX_RANK = 64` | **Medido `100ciclosPS4` PASS** (`13,107,456` B estable) + **hot-swap directo 2 especialistas** (`13,271,552` B high-water -> `164,096` B -> `0` B) |
| **Módulos LoRA y capas dispersas** | Cerrados a `wgu`, `wdown`, `wo`, `wout`, `wqkv`, `w_in` (`chat/lora.h:48`); `chat/lora.c:465-521` admite bloques por subconjunto de capas (`--allow-sparse-layers` en [pc/import_lora.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/import_lora.py)) | **Censo vivo 2026-11-23 (`30` 9B + `30` 4B)**: `glitch401/qwen3.5-9B-terse` (`r=1`, `down_proj`, `163,916` B, Apache-2.0) + `2` candidatos 4B (`66.2` / `33.1 MB`) |
| **Guardia GPU pending** | `eng.gpu_pending` bloquea reciclado/retiro y detiene CPU (`chat/api_run.inc:425`, `tests/engine_gpu_pending_test.c`) | Verificado en host |
| **Carrera post-200 `503 busy`** | `active` + `api_release_busy(job)` antes de `200 OK` / `[DONE]` (`8865018`, `chat/api.c`, `chat/api_run.inc`, `chat/main.c`) | Verificado en host (`488` + `1040` checks); compilado en **`1.50` local** (`PENDING_HARDWARE` en consola) |
| **Endpoint Sidecar HTTP** | `POST /v1/sidecar` (`api_sidecar_handle`, mutex `sidecar_mu`, `/data/garlic_firewall.txt` + `/data/garlic_sidecar_clients.txt`, fail-closed `403`, aislado de cola GPU) | Verificado en host + OpenOrbis `1.50` local; consola **`PENDING_HARDWARE`** |

---

## 3. Evidencia GPU observada en PS4 `1.49` y protocolo experimental (`GPU-01..GPU-04`)

| Experimento | Pregunta técnica | Estado y evidencia real medida en PS4 Base/Slim `1.49` | Política de seguridad / Siguiente |
|---|---|---|---|
| **GPU-01: frecuencias / deriva** | ¿La GPU reduce SCLK durante inferencia sostenida? | **Medido** ([gpu01-sustained-drift-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu01-sustained-drift-149.json)): en `24` corridas consecutivas × `192` tokens (`4,608` tokens) justo tras barrido hasta `6,384` tokens: mediana Q1 **`40.460`** vs Q4 **`40.401 tok/s`** (**`-0.15 %`**; `code` `47.981 -> 47.942 tok/s`, `-0.08 %`; `prose` `32.929 -> 32.878 tok/s`, `-0.15 %`; `verify_ms/ciclo` `+0.12 %`; `flex_free = 30,408,704 B` constante). Sin throttling observable; falta lectura directa de registro `SCLK` | Observación pasiva sin tocar relojes (**SCLK directo PENDING**) |
| **GPU-02: estados energéticos** | ¿Las transiciones GFX/SDMA introducen latencia? | Variación inter-corrida Q1/Q4 mínima (`< 0.2 %`); falta correlación por transición de anillo GFX/SDMA interna | **PENDING_HARDWARE** |
| **GPU-03: Compute Units** | ¿Existen unidades disponibles desactivadas por política? | Sin acceso verificado a máscaras CU desde homebrew Orbis; **no asume desbloqueo físico de CUs ni selectores NVIDIA `SS0/SS1`** | **PENDING_HARDWARE** |
| **GPU-04: cómputo vs memoria** | ¿Cómo escalan prefill, decode y MTP vs contexto y carga? | **Medido** ([gpu04-context-sweep-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/gpu04-context-sweep-149.json), `15` corridas `45..6,384` prompt tokens): prefill escala casi linealmente de `0.617 s` (`45` tok, `13.70 ms/tok`) a **`66.332 s`** (`4,635` tok, `14.31 ms/tok`) y **`94.517 s`** (`6,384` tok, `14.81 ms/tok`, +`12 %` por atención en las 8 capas full); decode MTP alcanza **`51.036 tok/s`** (`repetitive` `100 %` accept -> `43.171 tok/s` a `6,384` tok), **`47.068 -> 41.732 tok/s`** (`code` `88.41 %` accept) y **`30.918–33.541 tok/s`** (`prose` `43–50 %` accept), con `gpu_verify_share = 91.0–91.7 %` | Perfiles por kernel (`q4s` vs `q3s` y `k_lora_mv` LoRA×MTP) pendientes en `1.50+` |

---

## 4. Trazabilidad completa P0–P3 y Adaptive Runtime (`PR-00..PR-27`)

| Prioridad / Fase | PR | Módulo(s) / Evidencia | Host | Gate Hardware PS4 |
|---|---|---|---|---|
| `P0-01`..`P0-03` | `PR-00`..`PR-03` | `telemetry.{h,c}`, `api.{h,c}`, `api_proto.{h,c}`, `firewall.{h,c}` | **PASS** | Activo en consola `1.49` |
| `P1-01` / Fase 1 | `PR-04` + `8865018` + `PR-24` | `lora.{h,c}`, `pc/import_lora.py` (`--allow-sparse-layers`), `pc/lora_census_scanner.py`, `pc/lora_quality_eval.py` | **PASS** | **`100ciclosPS4` PASS** (`chart-qa-real`); **Hot-swap directo 2 especialistas + mejora held-out `qwen35-9b-terse` (`+16.67 %` exactitud en `math-terse`, `6/6` divergentes, `6/6` base restaurado, `13,271,552 -> 164,096 -> 0 B`) PASS** ([lora-hotswap-2spec-terse-149.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-hotswap-2spec-terse-149.json)); falta **3.er especialista compatible** |
| `P1-02` | `PR-05`..`PR-06` | `spec_bench.{h,c}`, `spec_control.{h,c}`, `spec_trace.{h,c}`, `pc/spec_sampling_oracle.py` | **PASS** | **`LoRA x MTP` unvalidated** (`503` fail-closed activo) **PENDING** |
| `P1-03` | `PR-07a1..a3`..`PR-08` | `kvcache.{h,c}`, `kvcache_journal.{h,c}`, `kvcache_registry.{h,c}` (`H1–H10`) | **PASS** | Durabilidad FS PS4 (`§5.6`) y `4B 64 MiB` **PENDING** |
| `P1-04` | `PR-09` | `thermal_gov.{h,c}` | **PASS** | **Experimento B** (sensores/umbrales PS4) **PENDING** |
| `P1-05` | `PR-10` | `ds4_feedback.{h,c}` | **PASS** | **Experimento C** (`scePadSetLightBar`/vibración) **PENDING** |
| `P1-06` | Aplazado (§2) | `Self-Tuning GPU` | Excluido | Requiere `GPU-01..04` completos |
| `P2-01`..`P2-03`, `P2-06`..`P2-10` | `PR-11`..`PR-18` | `memory_rag`, `tool_runtime`, `sidecar`, `sofa_mode`, `bg_sched`, `cpu_auditor`, `time_travel`, `duplex_voice` | **PASS** | Integración física D/D5/FS consola **PENDING** |
| `P2-04` / Release `1.50` | `PR-27` | `POST /v1/sidecar` (`chat/api.{h,c}`, `chat/main.c`), `openapi.json`, `build_chat.py` `1.50` local PKG | **PASS** (`488`+`1040`) | Despliegue e inspección `1.50` en PS4 **PENDING_HARDWARE** |
| `P3-01..03, 07..08, 12` | `PR-19`..`PR-22` | `worm_archive`, `moe_cache`, `game_gen`, `neural_desktop`, `gameplay_index`, `cluster_coord` | **PASS** | Gates físicos BD-R / DMA / captura / LAN cluster **PENDING** |
| Fase 0 / Fase 2 | `PR-23`..`PR-24` | `capability_router.{h,c}`, `pc/adaptive_bench_harness.py`, `pc/ps4_gpu_profiler.py` | **PASS** | **`GPU-01` y `GPU-04` medidos en `1.49`**; `GPU-02/03`, `Slim/Pro` **PENDING** |
| Fase 4 (Expert Library) | `PR-25` | `expert_catalog.{h,c}` (`33` checks `-Werror`), `pc/expert_catalog_tool.py` | **PASS** | Validación con ≥ 3 especialistas en consola **PENDING** |
| Fase 3 (Quant/Memoria) | `PR-26` | `quant_budget.{h,c}` (`30` checks `-Werror`), `pc/quant_sensitivity_planner.py` | **PASS (`Calculado`)** | **`q3s` mixto `18 MiB/capa` calculado (`4510 -> -18n MiB`)**; benchmark PS4 GCN **PENDING** |
| `P3-04..06`, `P3-09..11` | Gates duros | Pixel Shader JIT, Audio 3D, Cámara, Standby propio, Copiloto framebuffer, Kernel Fusion | Fuera de código host | Bloqueados hasta demostrar acceso/perfil en consola |

---

## 5. Matriz de compatibilidad PS4 (§8 del backlog) y criterios §6

| Área | PS4 Base (`1.49`) | PS4 Slim | PS4 Pro | Evidencia requerida |
|---|---|---|---|---|
| **Arranque/runtime** | **Medido** (`fw 13.508.001`, boot `51 s`, `4494/4512 MiB` + `16 MiB` LoRA arena = `4510/4512 MiB`) | Pendiente | Pendiente | Arranque, carga y sesión prolongada |
| **GPU/inferencia** | **Medido**: `100ciclosPS4` PASS; `GPU-04` prefill `13.2–14.8 ms/tok` (`45..6384` tok) y decode MTP `30.9–51.0 tok/s`; `GPU-01` drift `-0.15 %` en `24×192` tok; LoRA Normal K0 `14.4–17.9 tok/s` (`0.39×–0.79×` vs Base+MTP) | Pendiente | Pendiente (`45–56 tok/s` README) | Tokens/s, prefill, decode, `100ciclosPS4` y estabilidad |
| **Memoria disponible** | **Medido**: arena LoRA sin fuga (`13,107,456 B` en `100` ciclos; hot-swap 2 LoRAs `13,271,552 -> 164,096 -> 0 B`); `flex_free = 30,408,704 B` invariable en `GPU-01/04` | Pendiente | Pendiente | Pico real, límites y no crecimiento tras swaps |
| **Calidad & Seguridad** | **Medido**: `qwen35-9b-terse` `+16.67 %` en `math-terse` (`6/6` divergentes, `6/6` restaurado); `chart-qa-real` `7/10 = 7/10` (`10/10` restaurado); carrera `503 busy` y `/v1/sidecar` en **`1.50` local** (aún no desplegado) | Pendiente | Pendiente | **3.er especialista compatible** (`§6 #1`), despliegue `1.50`, Exp. B/C/D/D5 |

**Estado global §6:** **`host_reproducibility = PASS`**, **`memory_non_growing = PASS (100 ciclos + hot-swap)`**, **`measured_performance = PASS (9B Base+MTP y 2 LoRAs Normal K0 en PS4 Base)`**, **`quality_improvement = PASS parcial (1/2 LoRAs: qwen35-9b-terse +16.67 %; chart-qa-real empate 7/10)`**; permanecen **`PENDING_HARDWARE`** el **3.er especialista LoRA compatible** (para completar 3/3 en §6), validación de **`1.50` en consola** (`503 busy` fix + `/v1/sidecar`), **`LoRA x MTP`**, **`4B` físico**, **PS4 Slim / Pro**, lectura directa de registros **`SCLK`/térmicos** y **Experimentos B/C/D/D5**.
