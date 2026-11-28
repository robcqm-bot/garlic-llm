# Continuidad `s106` — Validación Live `1.64` (`/v1/auditor` + `garlic_worker.py` GPU) e Integración `P2-01`/`P2-02` `/v1/memory` → Build `1.65` (`PR-88`)

- **Predecesor**: `s105` / commit `6a396c4` (`PR-87`).
- **Alcance ejecutado**:
  1. **Validación viva completa de `Garlic-LLM-1.64.pkg` en PS4 ([docs/validation/live-ps4-1.64-s106.json](docs/validation/live-ps4-1.64-s106.json))**:
     - **`P2-09` `/v1/auditor` en CPU Jaguar real**: `GET /v1/auditor` (`200`), `check_critical` con JSON válido (`200 allow`, `7 µs`), `check_critical` con JSON malformado (`403 block invalid_or_deep_json`, `2 µs`), `check_critical` con inyección (`403 block injection_marker`, `12 µs`), `add_pattern` (`200`), `enqueue` (`pending=2`) y `drain` (`200`, `allow` + `flag`, `p95_cpu_us=12`, `max_cpu_us=12`).
     - **`pc/garlic_worker.py` en GPU `Qwen3.5-9B` real**:
       - `summarize`: `143` prompt tokens, `79` completion tokens en `3.953 s` (`19.98 tok/s` end-to-end, `est_cloud_tokens_offloaded=222`).
       - `extract` (JSON estricto): `139` prompt tokens, `49` completion tokens en `3.063 s` (`16.0 tok/s` end-to-end, `est_cloud_tokens_offloaded=188`).
  2. **Integración `P2-01` + `P2-02` Memoria Persistente Aislada y RAG Híbrido (`/v1/memory`)** ([chat/api.h](chat/api.h), [chat/api.c](chat/api.c), [chat/main.c](chat/main.c)):
     - Inicializado `MemStore` estático bajo `mem_mu` con autocarga fail-closed desde `/data/garlic_memory.gmdb` (`mem_config()` en `main()`).
     - Expuestos `GET /v1/memory` (`api_memory_status`) y `POST /v1/memory` (`api_memory_action`: `put`, `get`, `delete`, `search`, `purge`, `gc`, `save`, `reload`), mapeando `MEM_ERR_AUTH -> 403`, `MEM_ERR_NOT_FOUND -> 404` y `MEM_ERR_FULL -> 409`.
     - Agregados stubs en [tests/api_server_test.c](tests/api_server_test.c).
  3. **Build PS4 `1.65`** ([build_chat.py](build_chat.py)):
     - Actualizado `VERSION = "1.65"` / `REMOTE = "/data/pkg/Garlic-LLM-1.65.pkg"` y compilado local (`41,418,752` bytes, `sha256: 6992342235027a2fcf48c742b90a701b633463d48c77534d5da1d5c7936d8d54`).

## Evidencia separada

- **`Medido (PS4 hardware — live `1.64`)`**:
  - `P2-09 /v1/auditor`: `7/7` casos e invariantes (`sync_checks=3`, `sync_blocked=2`, `async_processed=2`, `async_flagged=1`, `p95_cpu_us=12`, `max_cpu_us=12`).
  - `pc/garlic_worker.py`: `summarize` a `19.98 tok/s` (`222` tokens descargados) y `extract` a `16.0 tok/s` (`188` tokens descargados) en `Qwen3.5-9B`.
- **`Medido (host)`**:
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s106/host-suite`): **`100/100 tests passed`** (incluye `memory_rag_test.c`: `369` checks, `0` fallos; `api_server_test.c`: `563` checks, `0` fallos).
  - Compilación PS4 OpenOrbis `python build_chat.py` (`1.65`): **`exit 0`**.
- **`Pendiente (PS4 live hardware)`**:
  - Subida e instalación de `Garlic-LLM-1.65.pkg` para validación viva de `GET/POST /v1/memory`.
