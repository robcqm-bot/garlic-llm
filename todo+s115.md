# Continuidad s115 — Verificacion PS4 1.71, Boton PS Nativo en Teclado/Mouse (`ps_client.c`) y Subida PKG 1.72

Fecha: 2026-11-28
Commit base: `b478a8d` (`main`)

## Resumen

1. **Verificacion completa en hardware real de `Garlic-LLM 1.71` (`http://192.168.137.2:8080`)**:
   - Confirmado `/v1/rag` nativo en disco cargando `/app0/assets/rag/lastbook.grag` (`219` chunks, `192,206` B, SHA-256 verificado), consultas BM25 (`water`, `hurt`, `emergency`), rechazo `403` ante path traversal y paridad `openapi.json` `1.71` (`31` rutas).
   - Confirmados `pc/garlic_worker.py` v2 (`rag`, `summarize --rag-query --audit`) y rechazo `403` de `/v1/auditor` (`check_critical`) en `14 us` en CPU Jaguar.
2. **Emulacion nativa del boton PS para teclado y mouse en [chat/ps_client.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ps_client.c)**:
   - Cuando no esta activo `/data/garlic_ps.running` (`!active`), al detectar flanco ascendente de `input_usb_ps_held()` (`Win Izq`/`Win Der`, `Pause/Break` HID `72` o **clic central de mouse**), llama a `sceSystemServiceNavigateToGoHome()` con antirrebote de `1.5 s` y bloqueo tras suspension (`blocked = 1`) para volver al menu Home de PS4 sin DualShock 4 ni daemon externo.
   - Si `/data/garlic_ps.running` (`ready=1`) esta presente, conserva intacta la ruta UDP `GPS1` (`127.0.0.1:17893`).
3. **Version `1.72` compilada y subida por FTP**:
   - Actualizados [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py) y [openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json) a `"1.72"`.
   - Subido por FTP a `/data/pkg/Garlic-LLM-1.72.pkg`.

## Evidencia y estado

### Medido
- **Hardware PS4 `1.71` ([hw-verify-1.71.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/hardware-s115/hw-verify-1.71.json))**:
  - `GET /health` -> `200` (`api_job_state: "idle"`).
  - `GET /openapi.json` -> `200` (`version: "1.71"`, `paths_count: 31`).
  - `GET /v1/rag` -> `200` (`initialized: true`, `doc_count: 219`, `total_bytes: 192206`, `sha256: 2f26a3fca149cb0c823ed221f68b54ff21941dae0af2cf43aa3f5cfbdac14b8f`).
  - `POST /v1/rag`: `"water purification boil"` -> `200` (`count: 3`, `top_id: "water-boil"`); `"bleeding tourniquet"` -> `200` (`top_id: "hurt-bleeding"`); `"ambulance"` + `topic: "emergency"` -> `200` (`topics: ["emergency"]`); `reload` `"/data/../etc/passwd"` -> `403` (`rag_path_forbidden`).
  - `POST /v1/auditor` `check_critical` con marker de inyeccion -> `403` (`verdict: "block"`, `reason: "injection_marker"`, `duration_us: 14`).
  - `pc/garlic_worker.py` v2: `rag` (`count: 2`, `water-boil`) y `summarize --profile worker_rag --rag-query "water boil" --rag-topic water --audit` (`ok: true`, `rag_hits_used: 3`, `audited: true`, `64` tok @ `6.92 tok/s`).
- **Suite host completa tras editar `chat/ps_client.c`**: `python tests/run.py --build-dir build/hardware-s115/host-suite` -> **`105/105 tests passed`**.
- **Build y subida FTP `1.72`**: `python build_chat.py` -> `exit 0` (`41,746,432` bytes, `sha256: 3a31c64c28ffcbbc86615b83230a7e798dc40f1d69fce4bf286f0106e60c64a5`), respaldo [Garlic-LLM-1.72.pkg](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/chat/Garlic-LLM-1.72.pkg) y transferencia FTP a **`/data/pkg/Garlic-LLM-1.72.pkg`** (`remote_bytes=41746432`).
- **Worker nocturno pausado con checkpoint**: `412` tareas exitosas guardadas de `604` en [garlic-results.jsonl](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/garlic-results.jsonl) (`814,295` tokens descargados de la nube).

### Pendiente
- Instalar `Garlic-LLM-1.72.pkg` en la PS4, verificar visualmente que `Win` / `Pause` / `Clic central` devuelve al Home Screen de PS4 desde Garlic, y reanudar [run_overnight.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/run_overnight.py) por las `192` tareas restantes.
