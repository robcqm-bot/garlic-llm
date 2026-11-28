# Continuidad `s101` — Fix `keepctx` para `Qwen3.5-9B` e Integración de `P2-06` Modo Sofá (`/v1/sofa`) (`PR-83`)

- **Predecesor**: `s100` / commit `fd81247` (`PR-82`).
- **Alcance ejecutado**:
  1. **Alineación `keepctx` para `Qwen3.5-9B` ([chat/api_run.inc](chat/api_run.inc))**:
     - En `api_prompt()`, cuando `eng.qwen35 != 0` y un mensaje histórico tiene `role == "assistant"` (sin prefijo `<think>` explícito), inserta el mismo bloque vacío `THINK + "\n\n" + THINK_END + "\n\n"` que genera el turno vivo, logrando coincidencia exacta token-a-token para reutilización append-only de prefijo KV/DeltaNet.
     - Ampliado `test_agent_api_run_features()` y ajustado `test_prompt_budget()` en [tests/api_run_test.c](tests/api_run_test.c) para validar `keepctx` tanto en `eng.qwen35 == 0` como en `eng.qwen35 == 1`.
  2. **Backlog `P2-06` — Modo Sofá Multiusuario (`/v1/sofa`, [chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `SofaContext` bajo `sofa_mu` (`sofa_config()` en `main()`, `idle_lock_ms = 300000`, `private_audio_gate_passed = 0` respetando el gate del Experimento D5).
     - Expuestos `GET /v1/sofa` (`api_sofa_status`) y `POST /v1/sofa` (`api_sofa_action`: `bind`, `unbind`, `focus`, `unlock`, `check_access`, `request_private_audio`) aislados de la cola GPU y protegidos por `api_auth_ok`.
     - Agregados stubs de prueba en [tests/api_server_test.c](tests/api_server_test.c).
  3. **Build PS4 `1.62`** ([build_chat.py](build_chat.py)):
     - Compilado limpio de [build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg](build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg) (`VERSION = "1.62"`).

## Evidencia separada

- **`Medido (host)`**:
  - `tests/api_run_test.c`: **`1,064` checks, `0` fallos** (cubre `keepctx` en `eng.qwen35 = 0` y `1`).
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s101/host-suite`): **`99/99`** pruebas superadas.
  - Compilación PS4 OpenOrbis `python build_chat.py` (`1.62`): **`exit 0`**.
- **`Pendiente (PS4 live hardware)`**:
  - Subir/instalar `Garlic-LLM-1.62.pkg` y verificar en vivo `keepctx` con `cache_hits_delta >= 1` en `Qwen3.5-9B` + `GET/POST /v1/sofa`.
