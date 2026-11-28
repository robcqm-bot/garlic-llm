# Continuidad `s109` — Integración `P2-05` Capability Router (`/v1/router`) y `P2-08` Time Travel (`/v1/time-travel`) → Build `1.68` (`PR-91`)

- **Predecesor**: `s108` / commit `86b0fc5` (`PR-90`).
- **Alcance ejecutado**:
  1. **`P2-05` Adaptive Capability & LoRA Router ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `CapabilityRouter` bajo `router_mu` (`router_config()` en `main()`, perfil `PMQ5`, `arena_budget_bytes=16 MiB`, `CAP_MOD_VALID_MASK`).
     - Expuestos `GET /v1/router` (`api_router_status`: conteo y contadores `routed_base`/`routed_lora`/`routed_rag`/`routed_tool`/`rejected_registrations`) y `POST /v1/router` (`api_router_action`: `register`, `set_enabled`, `route`, mapeando `CAP_ERR_NOT_FOUND -> 404` y conflictos de presupuesto/arquitectura `-> 409`).
  2. **`P2-08` Time Travel KV Snapshots & Rollback ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrados `KvReg tt_kv_reg` (`4 MiB`) + `TtStore tt_store` bajo `tt_mu` (`tt_config()` en `main()`).
     - Expuestos `GET /v1/time-travel` (`api_tt_status`) y `POST /v1/time-travel` (`api_tt_action`: `create`, `list`, `restore`, `delete` con mapeo `TT_ERR_AUTH -> 403`, `TT_ERR_NOT_FOUND -> 404`, `TT_ERR_FULL`/`HAS_CHILDREN`/`INCOMPAT -> 409`).
     - Agregados stubs en [tests/api_server_test.c](tests/api_server_test.c).
  3. **Build PS4 `1.68`** ([build_chat.py](build_chat.py)):
     - Actualizado `VERSION = "1.68"` / `REMOTE = "/data/pkg/Garlic-LLM-1.68.pkg"` y compilado local (`41,484,288` bytes, `sha256: 3eb1af41535b5830795e4aa9c6caeb722090ac51c65ff8bea0cdb78a8974e5f8`).

## Evidencia separada

- **`Medido (host)`**:
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s109/host-suite`): **`100/100 tests passed`** (`capability_router_test.c`: `31` checks; `time_travel_test.c`: `57` checks; `api_server_test.c`: `563` checks; `pc/garlic_worker.py`: `SELFTEST PASS`).
  - Compilación PS4 OpenOrbis `python build_chat.py` (`1.68`): **`exit 0`**.
- **`Pendiente (PS4 live hardware)`**:
  - Subida e instalación de `1.68` para validación viva de `/v1/memory`, `/v1/audit/worm`, `/v1/thermal`, `/v1/tools`, `/v1/ds4`, `/v1/router` y `/v1/time-travel` tras finalizar `PID 9392`.
