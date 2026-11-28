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
- **Compilacion PKG `1.70`**: `python build_chat.py` -> `exit 0`, generado [IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg) de `41,484,288` bytes (`sha256: de93cdb014c3f0d60968dc92279259864e27774e1e3d5c5be12b83d2d04b4018`).
- **Worker nocturno PS4**: ultimo `build/overnight-s107/status.json` leido reporto `pid: 9392`, `completed: 182`, `total: 597`, `failed_attempts: 1`, `pending: 415`, `current_id: "hdridx-worm_archive"`, `total_cloud_tokens_offloaded: 354401`, `avg_sec_per_task: 48.42`.

### Calculado
- `GARLIC_TV_PROMPT_RULES` (~300 B) cabe junto a `SYSTEM_PROMPT_TEXT` dentro de `sys_ids[1024]` en `chat/main.c` `system_ids()`.

### Pendiente
- Instalar `Garlic-LLM-1.69.pkg` o subir/instalar `Garlic-LLM-1.70.pkg` en la PS4 y validar en hardware real `/v1/game-gen`, `/v1/gameplay` y las respuestas del perfil TV (`GARLIC_TV_PROMPT_RULES`) una vez termine o se pause el lote `s107` (`PID 9392`).
