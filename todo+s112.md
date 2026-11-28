# Continuidad s112 — Perfiles s111 en codigo, subida PKG 1.69, P3-12 GameGen, P3-02 GameplayIndex y build PKG 1.70

Fecha: 2026-11-28
Commit base: `e36efd4` (`main`)

## Resumen

En `s112` se ejecutaron los tres objetivos solicitados sin modificar ni interrumpir el worker nocturno de PS4 (`PID 9392` en `build/overnight-s107/run_overnight.py`):

1. **Respaldo y subida de `Garlic-LLM-1.69.pkg` a PS4 por FTP**:
   - Respaldo local en [build/chat/Garlic-LLM-1.69.pkg](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/chat/Garlic-LLM-1.69.pkg).
   - Subida completa a `/data/pkg/Garlic-LLM-1.69.pkg` en `192.168.137.2:2121` antes de sobreescribir `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg`.
2. **Cableado de perfiles destilados `s111`**:
   - [pc/garlic_worker.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/garlic_worker.py): `PROMPT_PROFILES` (`worker_rag`, `agent_tools`, `chat_tv`), `resolve_system_prompt(task, profile="auto")`, flag CLI `--profile`, parametro `profile` en `run_single_task`/`run_batch` y validaciones en `--selftest`.
   - [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c): macro `GARLIC_TV_PROMPT_RULES` agregada tras `SYSTEM_PROMPT_TEXT` en `system_ids()`.
3. **Integracion HTTP de los dos modulos P3 restantes y build `1.70`**:
   - **`P3-12` (`game_gen.h`)**: endpoints autenticados `GET /v1/game-gen` y `POST /v1/game-gen` (`api_ggen_status`, `api_ggen_action`) cableados en [chat/api.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.h), [chat/api.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.c), [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c) (`ggen_config()`) y stubs en [tests/api_server_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_server_test.c).
   - **`P3-02` (`gameplay_index.h`)**: endpoints autenticados `GET /v1/gameplay` y `POST /v1/gameplay` (`api_gidx_status`, `api_gidx_action`) cableados en los mismos archivos (`gidx_config()`), con `ExpD_capture_gate=0` fail-closed para ingesta en vivo hasta verificacion de captura en hardware.
   - [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py) actualizado a `VERSION = "1.70"` y `REMOTE = "/data/pkg/Garlic-LLM-1.70.pkg"`.

## Evidencia y estado

### Medido
- **Subida FTP `1.69`**: `BACKUP_OK build\chat\Garlic-LLM-1.69.pkg bytes=41484288`, `FTP_UPLOAD_OK remote_bytes=41484288`, `sha256: aa3ab4cd46512f7ae93d03315761fd4704dd56927b57bcdf14cceba2d460bc8d`.
- **Suite host completa tras las ediciones finales**: `python tests/run.py --build-dir build/hardware-s112/host-suite` -> **`100/100 tests passed`**:
  - `game_gen_test.c`: `44 checks, 0 failed`.
  - `gameplay_index_test.c`: `26 checks, 0 failed`.
  - `api_server_test.c`: `soak: 2.2s / 2s, 111 requests, 0 unexpected failures, 1 restarts | 563 checks, 0 failed`.
  - `pc/garlic_worker.py`: `PASS pc/garlic_worker.py (SELFTEST PASS)`.
- **Compilacion y subida FTP `1.70`**: `python build_chat.py` -> `exit 0`, respaldo [Garlic-LLM-1.70.pkg](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/chat/Garlic-LLM-1.70.pkg) (`41,484,288` bytes, `sha256: de93cdb014c3f0d60968dc92279259864e27774e1e3d5c5be12b83d2d04b4018`) y subida FTP a `/data/pkg/Garlic-LLM-1.70.pkg` (`remote_bytes=41484288`).
- **Verificacion en hardware real PS4 (`Garlic-LLM 1.70` en `192.168.137.2:8080`, evidencia en [hw-verify-1.70.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s112/hw-verify-1.70.json))**:
  - `GET /health` -> `200` (`api_job_state: "idle"`), `GET /v1/voice/duplex` -> `200` (`initialized: true`), `GET /v1/moe` -> `200` (`initialized: true`, `budget_bytes: 33554432`), `GET /v1/cluster` -> `200` (`initialized: true`, `ps4-local`, `usable_vram_mb: 4608`).
  - `GET /v1/game-gen` -> `200` (`initialized: true`, `max_tokens_cap: 128`, `max_latency_ms: 2500`); `POST /v1/game-gen` con `app_id/token` no registrado -> `403` (`ggen_rejected`, `err-sidecar` fail-closed); `action`/`kind` invalidos -> `400`.
  - `GET /v1/gameplay` -> `200` (`initialized: true`, `capacity: 64`, `capture_route_verified: false`); `POST /v1/gameplay` `ingest_live` -> `403` (`gidx_rejected`, `err-capture-gate` fail-closed); ciclo completo `record_offline` (`200`, `id=1`, `count=1`) -> `query` (`200`, `count=1`) -> `delete` (`200`, `count=0`).
  - Inferencia viva con `pc/garlic_worker.py`: `--profile worker_rag` (`ok=true`, `38` tok, `13.66 tok/s`) y `--profile chat_tv` (`ok=true`, `41` tok, `11.98 tok/s`).
- **Pausa y reanudacion del worker nocturno PS4**: pausa limpia de `PID 9392` tras **`188/597`** completadas (`365,397` tokens descargados en `garlic-results.jsonl`) antes de instalar `1.70`.

### Calculado
- `GARLIC_TV_PROMPT_RULES` (~300 B) cabe junto a `SYSTEM_PROMPT_TEXT` dentro de `sys_ids[1024]` en `chat/main.c` `system_ids()`.

### Pendiente
- Habilitar `ExpD_capture_gate` y ruta de audio duplex solo cuando existan capturas reales verificadas en hardware de captura/microfono PS4; mientras tanto ambos permanecen fail-closed (`403`).
