# Continuidad `s104` — Subida `1.63`, Nota `llm.asm` en Backlog e Integración `P2-09` Auditor CPU (`/v1/auditor`) (`PR-86`)

- **Predecesor**: `s103` / commit `3ea961a` (`PR-85`).
- **Alcance ejecutado**:
  1. **Subida de `Garlic-LLM-1.63.pkg` a PS4**:
     - Subido vía GoldHEN FTP (`192.168.137.2:2121`) a `/data/pkg/Garlic-LLM-1.63.pkg` y verificado tamaño exacto remoto de `41,418,752` bytes (`sha256: 8c9573c526c09471e43dc7d644f53a09ab0db65984e1a77861b9338b302a90cc`).
     - La API HTTP en `192.168.137.2:8080` devolvió `WinError 10061` al momento de la subida (aplicación no abierta aún en consola; pendiente instalación manual desde Package Installer).
  2. **Análisis técnico `llm.asm` / bare-metal en Backlog** ([docs/design/2026-11-20-backlog-addendum.md](docs/design/2026-11-20-backlog-addendum.md)):
     - Evaluado `alesha-pro/llm.asm` (OS x86-64 bare-metal + hipervisor AMD SVM Ring -1 AVX2): ubicado bajo **`P3`** (rama exploratoria fuera de `.pkg`: PS4 Linux headless `kexec` + `amdgpu` como única vía arquitectónica para recuperar ~2–2.5 GB GDDR5 manteniendo aceleración GPU GCN) y **`P2-09` / `P3-11`** (micro-kernels CPU zero-overhead y localidad TLB aplicables a tareas Jaguar como `bpe_long` y `CpuAuditor`, manteniendo `libSceGnmDriver` como motor obligatorio para `9B` al carecer Jaguar de AVX2/FMA).
  3. **`P2-09` Auditor Asimétrico CPU ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `CpuAuditor` bajo `aud_mu` (`aud_config()` en `main()` con `&firewall`, `aud_clock_us`, `require_valid_json_for_critical=1`, `max_json_depth=8`, `block_injection_markers=1`, `drop_oldest_on_async_full=0`).
     - Expuestos `GET /v1/auditor` (`api_auditor_status`: pendientes, reglas, config, `p95_cpu_us`, `max_cpu_us` y contadores) y `POST /v1/auditor` (`api_auditor_action`: `check_critical` fail-closed `200`/`403`, `enqueue`, `drain`, `add_pattern`).
     - Agregados stubs en [tests/api_server_test.c](tests/api_server_test.c).
  4. **Build PS4 `1.64`** ([build_chat.py](build_chat.py)):
     - Actualizado `VERSION = "1.64"` / `REMOTE = "/data/pkg/Garlic-LLM-1.64.pkg"` y compilado local limpio (`41,418,752` bytes, `sha256: dbdd47dff1da1e4d2586691e9865874fe1cf0e22b2d67972a431f136992669c6`).

## Evidencia separada

- **`Medido (FTP PS4)`**:
  - `/data/pkg/Garlic-LLM-1.63.pkg` transferido y verificado (`41,418,752` bytes exactos).
- **`Medido (host)`**:
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s104/host-suite`): **`99/99`** pruebas superadas (`cpu_auditor_test.c`: `116` checks, `0` fallos; `api_server_test.c`: `563` checks, `0` fallos).
  - Compilación PS4 OpenOrbis `python build_chat.py` (`1.64`): **`exit 0`**.
- **`Calculado` / `Arquitectura`**:
  - Evaluación de CPU AMD Jaguar sin AVX2/FMA (~1–2 tok/s en CPU para `4B`/`9B`) y viabilidad de recuperación de ~2–2.5 GB GDDR5 solo vía PS4 Linux headless (`kexec` + `amdgpu`), no mediante `.pkg` o Ring -1 en Orbis OS.
- **`Pendiente (PS4 live hardware)`**:
  - Validación viva en consola de `/v1/scheduler` (`1.63` o `1.64`) y `/v1/auditor` (`1.64`) tras instalación manual desde GoldHEN Package Installer.
