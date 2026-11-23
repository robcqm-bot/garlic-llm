# Garlic Adaptive Runtime — Auditoría Fase 0, Matriz P0–P3 y Puertas de Hardware

> **Propósito:** Auditoría técnica verificada en repositorio (*Fase 0* de la propuesta *Garlic Adaptive Runtime*) sin modificar el backlog congelado (`Garlic_LLM_Backlog_y_Especificaciones_v1_0.docx`) ni declarar capacidades de hardware sin medición física en PS4.

---

## 1. Decisión de entorno de ejecución (resuelta por evidencia en código)

**Decisión confirmada en el repositorio:** **100 % Orbis OS / Homebrew PS4 (GoldHEN fake `.pkg`) compilado con el toolchain OpenOrbis**, más módulos portables C99/Python ejecutados y verificados en host (`tests/run.py` + `zig cc`). No existe runtime ni driver de PS4 Linux en el proyecto.

Evidencia verificada en código:
- [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py): empaqueta `IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (`Garlic LLM` v1.49, 9B) y `IV0000-PSAI00002_00-PS4LOCALAICHAT02.pkg` (`Garlic LLM 4B` v1.17, `--4b`), enlazando `-lkernel`, `-lSceGnmDriver`, `-lSceVideoOut`, `-lScePad`, `-lSceUserService`, `-lSceSysmodule`, `-lSceImeDialog`, `-lSceCommonDialog`, `-lSceAudioIn`, `-lSceAudioOut`, `-lSceSystemService`, `-lSceNet`.
- [chat/engine.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/engine.c): asigna VRAM/WC-Garlic mediante `sceKernelAllocateDirectMemory(..., ALIGN_2MB, 3, &off)` y envía comandos GCN con `sceGnmSubmitCommandBuffers` y `sceGnmDrawInitDefaultHardwareState350`.
- **Consecuencia para Fase 2 (`GPU-01..GPU-04`):** toda telemetría o control GPU futuro debe verificar primero qué interfaces reales expone Orbis/`libkernel`/GoldHEN sin asumir sysfs/drm/ioctl de Linux ni selectores propietarios NVIDIA (`SS0`/`SS1`).

---

## 2. Inventario verificado del motor, modelos, kernels y presupuestos (Fase 0)

| Área | Evidencia exacta en fuente | Estado |
|---|---|---|
| **Backbone 9B** | `qwen3.5-9b-q4s.bin` + `qwen3.5-9b-mtp.bin` (`#ifdef GARLIC_SPEC`, `build_chat.py`, `chat/engine.h`) | Operativo (medido en 1.49 en s059) |
| **Backbone 4B** | `qwen3.5-4b-q4i.bin` (`-DGARLIC_4B`, sin MTP head, `build_chat.py`, `chat/engine.h`) | Operativo |
| **Voz (ASR / TTS)** | `parakeet-v3-q4i.bin`, `chatterbox-t3.bin`, `chatterbox-s3gen-mf.bin` (`build_chat.py`) | Operativo |
| **Kernels GCN** | SWAR `q4s`/`q3s` (`shaders/spec.h`), KV 4-bit TurboQuant `8192+8192` (`kv_split`), `k_lora_mv` / `k_lora_mvr` (`chat/engine.c:210-211`) | Compilado y verificado en 1.49 (base+LoRA normal) |
| **Presupuesto arena LoRA** | `LORA_DEFAULT_MIB = 16u` (9B, `chat/main.c:2058`), `64u` (`GARLIC_4B`, `chat/main.c:2056`), `LORA_MAX_BIN = 64 MiB` (`chat/lora.h:33`), `LORA_MAX_RANK = 64` | Verificado en host; ceiling PS4 sostenido pendiente (`100ciclosPS4`) |
| **Módulos LoRA soportados** | Cerrados a `wgu`, `wdown`, `wo`, `wout`, `wqkv`, `w_in` (`chat/lora.h:48`) y match exacto de arquitectura (`PMQ5`/`PMDL`, `chat/main.c:2079`) | Censo PEFT `2026-11-22`: `10/10` candidatos HF rechazados as-is (`in_proj_*`, regex, tamaño `> 16 MiB` o base distinta) |
| **Guardia GPU pending** | `eng.gpu_pending` bloquea reciclado/retiro y detiene CPU (`chat/api_run.inc:425`, `tests/engine_gpu_pending_test.c`) | Verificado en host |
| **Carrera post-200 `503 busy`** | `active` + `api_release_busy(job)` antes de `200 OK` / `[DONE]` (`8865018`, `chat/api.c`, `chat/api_run.inc`, `chat/main.c`) | Verificado en host (`462` + `1040` checks); validación PS4 pendiente en `1.50+` |

---

## 3. Protocolo experimental GPU (observación antes de control)

| Experimento | Pregunta técnica | Condición para avanzar | Política de seguridad |
|---|---|---|---|
| **GPU-01: frecuencias** | ¿La GPU reduce SCLK durante inferencia sostenida? | Telemetría reproducible | Medido tok/s sostenido `1.49` sin caída (`+2.2%..+4.9%` en 10 corridas post-100 ciclos); falta lectura directa registro SCLK |
| **GPU-02: estados energéticos** | ¿Las transiciones GFX/SDMA introducen latencia? | Correlación medible transición ↔ tok/s | Medición pasiva antes de fijar perfiles (**PENDING**) |
| **GPU-03: Compute Units** | ¿Existen CUs activas limitadas por política Orbis? | Evidencia real en HW + control recuperable | **No asume desbloqueo físico de CUs ni selectores NVIDIA `SS0/SS1`** (**PENDING**) |
| **GPU-04: cómputo vs memoria** | ¿Qué kernels están acotados por frecuencia vs ancho de banda VRAM? | Perfil por operación (`q4s`, TurboQuant, `k_lora_mv`) | Base 9B+MTP medido: prefill `0.38–0.51 s`, GPU draft `229–282 ms`, verify `2505–3136 ms`, `swar tune` arranque documentado |

Los resultados deberán separarse por modelo físico (**PS4 base**, **PS4 Slim**, **PS4 Pro**).

---

## 4. Trazabilidad completa P0–P3 (`PR-00..PR-23`)

| Prioridad | PR | Módulo(s) / Evidencia | Host | Gate Hardware PS4 |
|---|---|---|---|---|
| `P0-01`..`P0-03` | `PR-00`..`PR-03` | Telemetría `telemetry.{h,c}`, transporte `api.{h,c}`, auth/proto `api_proto.{h,c}`, firewall `firewall.{h,c}` | **PASS** | Activo en consola `1.49` (firewall requiere `/data/garlic_firewall.txt`) |
| `P1-01` | `PR-04` + `8865018` | `lora.{h,c}`, `lora_profile.{h,c}`, `api_release_busy` (`1.50+`) | **PASS** | **`100ciclosPS4` PASS** ([LORA-REUSE-100-149-HARDWARE.md](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/LORA-REUSE-100-149-HARDWARE.md), `403` checkpoints `13107456 B` estable); calidad held-out (`3` LoRAs) **PENDING** |
| `P1-02` | `PR-05`..`PR-06` | `spec_bench.{h,c}`, `spec_control.{h,c}`, `spec_trace.{h,c}`, `pc/spec_sampling_oracle.py` | **PASS** | **`LoRA x MTP` unvalidated** (`503` fail-closed activo) **PENDING** |
| `P1-03` | `PR-07a1..a3`..`PR-08` | `kvcache.{h,c}`, `kvcache_journal.{h,c}`, `kvcache_registry.{h,c}` (`H1–H10`) | **PASS** | Durabilidad FS PS4 (`§5.6`) y `4B 64 MiB` **PENDING** |
| `P1-04` | `PR-09` | `thermal_gov.{h,c}` (3 estados + histéresis + JSONL) | **PASS** | **Experimento B** (sensores/umbrales reales PS4) **PENDING** |
| `P1-05` | `PR-10` | `ds4_feedback.{h,c}` | **PASS** | **Experimento C** (hardware `scePadSetLightBar` / vibración) **PENDING** |
| `P1-06` | Aplazado (§2) | `Self-Tuning GPU` | Excluido | Requiere `P1-01/02/03` + `GPU-01..04` |
| `P2-01`..`P2-02` | `PR-11` | `memory_rag.{h,c}` (`GMDB` v1 + SHA-256 + RAG híbrido) | **PASS** | Validación persistencia `/data` PS4 **PENDING** |
| `P2-03` | `PR-12` | `tool_runtime.{h,c}` | **PASS** | Pruebas end-to-end consola **PENDING** |
| `P2-04`..`P2-05` | `PR-13` | `sidecar.{h,c}`, `pc/sidecar_sdk.py`, [SIDECAR-SDK.md](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/SIDECAR-SDK.md) | **PASS** | Endpoint HTTP `/v1/sidecar` en consola **PENDING** |
| `P2-06` | `PR-14` | `sofa_mode.{h,c}` | **PASS** | **Experimento D5** (ruta de audio privado) **PENDING** |
| `P2-07` | `PR-15` | `bg_sched.{h,c}` (consola encendida + créditos térmicos) | **PASS** | Integración loop consola **PENDING** |
| `P2-09` | `PR-16` | `cpu_auditor.{h,c}` (sync crítico + cola µs) | **PASS** | Perfil coste CPU Jaguar real **PENDING** |
| `P2-08` | `PR-17` | `time_travel.{h,c}` (snapshots + COW sobre `KvReg`) | **PASS** | Integración motor en consola **PENDING** |
| `P2-10` | `PR-18` | `duplex_voice.{h,c}` (turnos/barge-in/AEC + latencia) | **PASS** | **Experimento D5** audio dúplex físico **PENDING** |
| `P3-03` | `PR-19` | `worm_archive.{h,c}` (`GWRM` v1 + HMAC-SHA256 RFC 4231) | **PASS** | Grabación BD-R / clave hardware **PENDING** |
| `P3-01` | `PR-20` | `moe_cache.{h,c}` (LRU con pines + prefetch acotado) | **PASS** | Prefetch DMA real / perfil MoE PS4 **PENDING** |
| `P3-12` / `P3-08` | `PR-21` | `game_gen.{h,c}`, `pc/neural_desktop.py` | **PASS** | Sidecar en vivo PS4 **PENDING** |
| `P3-02` / `P3-07` | `PR-22` | `gameplay_index.{h,c}`, `cluster_coord.{h,c}` | **PASS** | **Experimento D** captura + clúster físico LAN **PENDING** |
| Adaptive Fase 0 | `PR-23` | `capability_router.{h,c}`, `pc/adaptive_bench_harness.py`, esta auditoría | **PASS** | Fases 1–4 sobre PS4 física **PENDING** |
| `P3-04..06`, `P3-09..11` | Gates duros | Pixel Shader JIT, Audio 3D, Cámara, Standby propio, Copiloto framebuffer, Kernel Fusion | Fuera de código host | Bloqueados hasta demostrar acceso/perfil en consola (sin evidencia, cerrar) |

---

## 5. Matriz de compatibilidad PS4 (§8 del backlog) y criterios §6

| Área | PS4 Base | PS4 Slim | PS4 Pro | Evidencia requerida |
|---|---|---|---|---|
| **Arranque/runtime** | Medido en `1.49` (fw `13.508.001`, boot `51 s`, `4494/4512 MiB` + `16 MiB` LoRA arena) | Pendiente | Pendiente | Arranque, carga de modelo y sesión prolongada |
| **GPU/inferencia** | **`100ciclosPS4` PASS** (`1.49`) + `35.6–45.9 tok/s` (`9B+MTP`, `10` corridas sostenidas) | Pendiente | Pendiente (`45–56 tok/s` README base) | Tokens/s, prefill, decode, `100ciclosPS4` y estabilidad |
| **Memoria disponible** | **PASS arena LoRA (`13107456 B` constante en `100` ciclos)**; flex libre `30408704 B`, RAM arranque `37 MiB` | Pendiente | Pendiente | Pico real, límites y no crecimiento tras 100 swaps |
| **Térmico / Audio / Red** | Parcial red (`100` ciclos + `10` corridas sin fallo); térmico/audio **Pendiente** | Pendiente | Pendiente | Experimentos B, C, D/D5, SCLK (`GPU-01..03`) y fix `503 busy` en `1.50+` |

**Criterios globales §6 (`pc/adaptive_bench_harness.py`):** en host quedan verificados la reproducibilidad (`scripts + configs + suite host`), el aislamiento lógico por peso/principal y la recuperación ante fallo; en PS4 física (no-Pro `1.49`) quedó verificado **`memory_non_growing = PASS` (`100` ciclos arena LoRA `16 MiB`)** y **`measured_performance` base (`9B+MTP`)**; permanecen **`PENDING_HARDWARE`** los 3 LoRAs held-out útiles con mejora de calidad, `LoRA x MTP`, perfil `PS4 Slim`/`Pro`, registros térmicos/`SCLK` internos y Experimentos B/C/D/D5.
