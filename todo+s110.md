# Continuidad `s110` — Integración `P2-10` Duplex Voice (`/v1/voice/duplex`), `P3-01` MoE Cache (`/v1/moe`) y `P3-07` Cluster (`/v1/cluster`) → Build `1.69` (`PR-92`)

- **Predecesor**: `s109` / commit `09cfbda` (`PR-91`).
- **Alcance ejecutado**:
  1. **`P2-10` Duplex Voice & Barge-In ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `DuplexController` bajo `duplex_mu` (`duplex_config()` en `main()`, con gate Experimento D5 `audio_route_verified=0` fail-closed por defecto).
     - Expuestos `GET /v1/voice/duplex` y `POST /v1/voice/duplex` (`step`, `asr_ready`, `tts_begin`, `tts_end`, `reset`, `set_audio_verified`; mapeo `DUPLEX_ERR_AUDIO_GATE -> 403`, `STATE/BUDGET -> 409`, `ARG/CLOCK -> 400`).
  2. **`P3-01` MoE Streaming Expert Cache ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `MoeCache` bajo `moe_mu` (`moe_config()` en `main()`, `budget_bytes=32 MiB`, `prefetch_step_budget_bytes=8 MiB`, `max_slots=32`).
     - Expuestos `GET /v1/moe` y `POST /v1/moe` (`request`, `unpin`, `queue_prefetch`, `prefetch_step`; mapeo `MOE_ERR_NOT_FOUND -> 404`, `BUDGET/FULL/STATE -> 409`).
  3. **`P3-07` Heterogeneous PS4 LAN Cluster Planner ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `ClusterCoord` bajo `cluster_mu` (`cluster_config()` en `main()`, nodo local `ps4-local`, `4608 MiB`, fallback automático si RTT/overhead excede presupuesto).
     - Expuestos `GET /v1/cluster` y `POST /v1/cluster` (`register`, `heartbeat`, `plan`).
     - Agregados stubs en [tests/api_server_test.c](tests/api_server_test.c).
  4. **Build PS4 `1.69`** ([build_chat.py](build_chat.py)):
     - Actualizado `VERSION = "1.69"` / `REMOTE = "/data/pkg/Garlic-LLM-1.69.pkg"` y compilado local (`41,484,288` bytes, `sha256: aa3ab4cd46512f7ae93d03315761fd4704dd56927b57bcdf14cceba2d460bc8d`).

## Evidencia separada

- **`Medido (host)`**:
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s110/host-suite`): **`100/100 tests passed`** (`duplex_voice_test.c`: `94` checks; `moe_cache_test.c`: `45` checks; `cluster_coord_test.c`: `30` checks; `api_server_test.c`: `563` checks; `pc/garlic_worker.py`: `SELFTEST PASS`).
  - Compilación PS4 OpenOrbis `python build_chat.py` (`1.69`): **`exit 0`**.
- **`Pendiente (PS4 live hardware)`**:
  - Subida e instalación de `1.69` para validación viva conjunta de los endpoints incorporados en `1.65`–`1.69` cuando termine `PID 9392`.
