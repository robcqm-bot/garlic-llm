# Gate `100ciclosPS4` + Observación Fase 0 en PS4 `1.49` (Hardware Real)

2026-11-23 America/Hermosillo. Evidencia estructurada en [lora-reuse-100-149-hardware.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/docs/validation/lora-reuse-100-149-hardware.json).

---

## 1. Gate `100ciclosPS4` (`pc/validate_lora_generation.py --cycles 100`)

Ejecución exclusiva en consola física (`192.168.137.2`, paquete `1.49` SHA-256 `306fd694...812e20`, firmware `13.508.001`, `PS4 Pro hardware 0, Neo mode 0`) tras habilitar la espera acotada `/health == idle` (`idle_wait_polls = 315`):

- **Resultado terminal:** `exit 0`, `complete = true`, `planned_cycles = 100`, `completed_cycles = 100`, `restoration = "verified"`, `cleanup_pending = []`.
- **Invariantes de arena LoRA (`16 MiB`):**
  - `checkpoints_verified = 403`
  - `baseline_arena_high_water = stable_arena_high_water = final_arena_high_water = 13107456` bytes (`0` bytes de crecimiento acumulativo en `100` ciclos `base -> adapter -> base`).
  - Postflight readonly: `/health` = `idle`, `/v1/lora` = `active: null, used: 0, entries: []`, cero residuos en `/data`.
- **Restauración y guardias:** `base_restored_count = 100/100`; `adapter_text_differs_count = 50/100` (coincidiendo exactamente con la rotación de 2 prompts: aritmética `"5"` idéntica en base/adaptador vs prompt descriptivo distinto); negativa `503 lora_spec_unvalidated` verificada con `LoRA + fixed`.
- **Tiempos de pared por fase (`100` muestras cada una):**
  - `base_before`: min `0.5568 s`, mediana `0.8220 s`, max `1.0660 s` (total `80.82 s`)
  - `adapter`: min `0.6666 s`, mediana `0.9985 s`, max `1.3473 s` (total `99.02 s`)
  - `base_after`: min `0.5637 s`, mediana `0.8168 s`, max `1.0336 s` (total `80.59 s`)

Procedencia verificada localmente:
- Raw report: `build/hardware-s060/reuse-100-149-v2.json` (`sha256: dfd29d71...24ed17`)
- Postflight: `build/hardware-s060/reuse-100-149-v2-postflight.json` (`sha256: 7cd246e3...7debbb`)
- Driver: [pc/validate_lora_generation.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/validate_lora_generation.py) (`sha256: 9664e63c...431a7bbe`)
- Adaptador: `chart-qa-real.lora.bin` (`13107360` B, `sha256: 0ce360a4...2ea6fcd`) + `.json` (`826` B, `sha256: 5c7ec095...5e9a2c71a`)

---

## 2. Observación Fase 0 (`GPU-01` + `GPU-04`, 10 corridas sostenidas `max_tokens=128`)

Inmediatamente después de completar los 100 ciclos (`300` generaciones previas), se ejecutaron `10` peticiones secuenciales de `128` tokens (`temperature=0`, `seed=17`, modelo base `Qwen3.5-9B` con MTP habilitado) esperando `/health == idle` entre turnos y midiendo deltas exactos de `/v1/stats` (`build/hardware-s060/phase0-gpu-obs-149.json`, `sha256: f9177c7a...aec90499`):

- **Perfil de memoria al arranque (`ps4ai_log.txt`):**
  - `direct memory 4608 MiB`, `system RAM free 432 MiB`, `CPU TSC 1594.0 MHz`.
  - Modelo base 9B: `4119 / 4512 MiB` direct (TurboQuant 4-bit `16384` tokens, `8192` en voz).
  - Con `T3` (`4439 MiB`) + `Parakeet` (`338 MiB` en flexible memory) + `MTP` (`234 MiB` prestados) + arena LoRA (`16 MiB`): `4494 + 16 = 4510 / 4512 MiB` direct y `37 MiB` RAM libre (`30408704` B libres en flexible pool durante todas las corridas postflight).
- **Rendimiento sostenido (`GPU-01` observable externo):**
  - Prompts de código (`Run 1/6` C99 binary search, `Run 3/8` Python merge): **`42.21–45.91 tok/s`**, aceptación MTP **`78.0–82.3 %`**, prefill `0.380–0.508 s`, decode `2.787–3.032 s`, GPU draft `229–235 ms`, GPU verify `2505–2609 ms` (`48–50` ciclos).
  - Prompts de prosa/lista (`Run 2/7`, `Run 4/9`, `Run 5/10`): **`35.60–37.92 tok/s`**, aceptación MTP **`54.1–58.5 %`**, prefill `0.380–0.414 s`, decode `3.376–3.595 s`, GPU draft `274–282 ms`, GPU verify `3032–3136 ms` (`59–61` ciclos).
  - Comparación pareada pasada 1 vs pasada 2 por prompt: los 5 prompts mantuvieron o mejoraron levemente su rendimiento en la segunda pasada (`+2.2 %` a `+4.9 %`), sin evidencia de estrangulamiento térmico durante esta carga sostenida; la lectura directa de registros internos `SCLK` permanece pendiente para Fase 2.

---

## 3. Límites honestos y Gates aún abiertos
- `100ciclosPS4` valida estabilidad sin fuga de la **arena LoRA (`16 MiB`)** con `chart-qa-real`; el fix C de carrera `503 busy` (`8865018`) vive en código fuente para builds `1.50+` (esta corrida usó `1.49` con sincronización por `/health` en el driver).
- Permanece **`PENDING_HARDWARE`**: calidad held-out comparativa con **3 especialistas LoRA**, **`LoRA x MTP`**, **PS4 Slim / PS4 Pro**, telemetría `SCLK` directa (**`GPU-01..03`**), perfil `4B 64 MiB`, durabilidad FS `§5.6`, y **Experimentos B, C, D y D5**.
