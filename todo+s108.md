# Continuidad `s108` — Integración `P2-03` Tool Runtime (`/v1/tools`) y `P1-05` DS4 Feedback (`/v1/ds4`) → Build `1.67` (`PR-90`)

- **Predecesor**: `s107` / commit `cb65ccb` (`PR-89`).
- **Alcance ejecutado**:
  1. **`P2-03` Firewall-Gated Tool Runtime ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `ToolRuntime` bajo `tool_mu` (`tool_config()` en `main()`, enlazado a `&firewall` con auditoría en log y dos herramientas registradas: `echo` sin confirmación y `console_info` con `requires_confirm=1`).
     - Expuestos `GET /v1/tools` (`api_tools_status`: métricas `total_allowed`, `total_denied`, `total_executed` y lista de herramientas/cuotas) y `POST /v1/tools` (`api_tools_action`: mapeo fail-closed `TOOL_ERR_AUTH`/`DENIED -> 403`, `NOT_FOUND -> 404`, `CONFIRM_REQUIRED`/`QUOTA -> 409`, `ARG`/`BOUNDS -> 400`).
  2. **`P1-05` DualShock 4 Semantic Feedback ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `Ds4Feedback` bajo `ds4_mu` (`ds4_config()` en `main()`, con callbacks virtuales seguros `virtual_pending_exp_c` a la espera de conectar `scePadSetVibration`/`scePadSetLightBar` en Experimento C).
     - Expuestos `GET /v1/ds4` (`api_ds4_status`) y `POST /v1/ds4` (`api_ds4_action`: `emit`, `activity`, `privacy`, `clear_error`, `tick`, `silence`).
     - Agregados stubs en [tests/api_server_test.c](tests/api_server_test.c).
  3. **Build PS4 `1.67`** ([build_chat.py](build_chat.py)):
     - Actualizado `VERSION = "1.67"` / `REMOTE = "/data/pkg/Garlic-LLM-1.67.pkg"` y compilado local (`41,484,288` bytes, `sha256: dac1bd1ec535597a336d057e10a14e31c742426e2a1c4dc58858e7c598d6acd4`).

## Evidencia separada

- **`Medido (host)`**:
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s108/host-suite`): **`100/100 tests passed`** (`tool_runtime_test.c`: `325` checks; `ds4_feedback_test.c`: `173` checks; `api_server_test.c`: `563` checks; `pc/garlic_worker.py`: `SELFTEST PASS`).
  - Compilación PS4 OpenOrbis `python build_chat.py` (`1.67`): **`exit 0`**.
- **`Pendiente (PS4 live hardware)`**:
  - Subida e instalación de `1.67` para validación viva de `/v1/memory`, `/v1/audit/worm`, `/v1/thermal`, `/v1/tools` y `/v1/ds4` una vez concluida la cola en curso en PS4 (`PID 9392`), además del enlazado real `scePadSetVibration`/`scePadSetLightBar` (Experimento C).
