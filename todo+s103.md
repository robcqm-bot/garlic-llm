# Continuidad `s103` — Integración de `P2-07` Background Scheduler y Créditos Térmicos (`/v1/scheduler`) (`PR-85`)

- **Predecesor**: `s102` / commit `b1f43a7` (`PR-84`).
- **Alcance ejecutado**:
  1. **`P2-07` Background Scheduler ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c))**:
     - Integrado `BgSched` bajo `sched_mu` (`sched_config()` en `main()`, `max_credits = 100`, `initial_credits = 50`, `normal_recharge_per_sec = 5`, `preventive_recharge_per_sec = 1`).
     - Expuestos `GET /v1/scheduler` (`api_sched_status`) y `POST /v1/scheduler` (`api_sched_action`: `submit`, `tick`, `complete`, `cancel`), solo con consola encendida (`console_awake`), respetando `api_busy` y estados térmicos (`normal`/`preventive`/`protect`).
     - Agregados stubs en [tests/api_server_test.c](tests/api_server_test.c).
  2. **Build PS4 `1.63`** ([build_chat.py](build_chat.py)):
     - Compilado limpio de [build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg](build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg) (`VERSION = "1.63"`).
  3. **Sincronización pública**:
     - Rama sanitizada `robcqm-bot/garlic-llm:community-contributions` actualizada con `s101`–`s103` (`0` hits de privacidad) y seguimiento en `leonardo-alegria/garlic-llm#28`.

## Evidencia separada

- **`Medido (host)`**:
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s103/host-suite`): **`99/99`** pruebas superadas (incluye `bg_sched_test.c`: `290` checks, `0` fallos).
  - Compilación PS4 OpenOrbis `python build_chat.py` (`1.63`): **`exit 0`**.
- **`Pendiente (PS4 live hardware)`**:
  - Prueba viva de `GET/POST /v1/scheduler` al instalar `Garlic-LLM-1.63.pkg`.
