# Continuidad s113 — RAG Nativo en Disco PS4 (Lastbook .grag v1), /v1/rag, OpenAPI 1.71 y Worker Daemon

Fecha: 2026-11-28
Commit base: `e4f45dd` (`main`)

## Resumen

En `s113` se ejecuto la integracion nativa de **Lastbook** en disco para PS4 junto con la paridad completa del contrato HTTP:

1. **Worker nocturno persistente + Clon de referencia**:
   - Relanzado [run_overnight.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/run_overnight.py) en segundo plano como daemon (`PID 5788`) sin detenerse al cerrar subshells.
   - Clonado `Immortal-Protocols/lastbook` (`MIT`) con `--depth 1` fuera del repo en `../references/lastbook`.
2. **Empaquetador determinista y formato binario `.grag` v1**:
   - Creado [pc/build_rag_pack.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/build_rag_pack.py) (`--selftest`, `--src`, `--out`) para extraer `content/topics/*.json` (14 guias) + `content/emergency/CL.json` en bloques compactos (`<= 1150` B) con cabecera de `64` B (`magic="GRAG"`, `version=1`), tabla de registros de `128` B y **SHA-256** sobre `[64 .. total_bytes)`.
   - Generado [lastbook.grag](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/rag/lastbook.grag).
3. **Motor C99 nativo de RAG en disco + API HTTP**:
   - Implementado [chat/disk_rag.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/disk_rag.h) y [chat/disk_rag.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/disk_rag.c) (`-std=c99 -Wall -Wextra -Werror`, cero `malloc` por consulta, verificacion SHA-256 al abrir y ranking BM25 con boost de titulo `2.5x` y topico `1.5x`).
   - Cableados `GET/POST /v1/rag` (`api_rag_status`, `api_rag_action` con `query` y `reload` fail-closed contra traversal de ruta) en [chat/api.h](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.h), [chat/api.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/api.c), [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c) (`drag_config()`, cargando `/data/rag/lastbook.grag` o fallback `/app0/assets/rag/lastbook.grag`) y stubs en [tests/api_server_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/api_server_test.c).
   - Pruebas dedicadas en [tests/disk_rag_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/disk_rag_test.c) (ranking agua/heridas/emergencia, filtro por topico y rechazo de packs truncados o alterados).
4. **Contrato OpenAPI `1.71` y Build PKG**:
   - Actualizado [chat/assets/openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json) (`version: "1.71"`) documentando las 30 rutas activas en `chat/api.c` (incluyendo `/v1/router`, `/v1/time-travel`, `/v1/voice/duplex`, `/v1/moe`, `/v1/cluster`, `/v1/game-gen`, `/v1/gameplay` y `/v1/rag`).
   - Creado [tests/openapi_contract_test.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/openapi_contract_test.py) y registrados todos los nuevos tests en [tests/run.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/run.py).
   - Actualizado [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py) a `VERSION = "1.71"`.

## Evidencia y estado

### Medido
- **`pc/build_rag_pack.py`**: `SELFTEST PASS` y empaquetado de `lastbook.grag` con **`219` chunks**, **`192,206` bytes**, `sha256: 2f26a3fca149cb0c823ed221f68b54ff21941dae0af2cf43aa3f5cfbdac14b8f`.
- **Suite host completa tras las ediciones finales**: `python tests/run.py --build-dir build/hardware-s113/host-suite` -> **`103/103 tests passed`**, incluyendo:
  - `disk_rag_test.c`: `29 checks, 0 failed`
  - `api_server_test.c`: `soak: 2.3s / 2s, 129 requests, 0 unexpected failures, 1 restarts | 563 checks, 0 failed`
  - `pc/build_rag_pack.py`: `SELFTEST PASS`
  - `tests/openapi_contract_test.py`: `Ran 3 tests ... OK`
- **Build PKG `1.71`**: `python build_chat.py` -> `exit 0`, generado [IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg) de **`41,746,432` bytes** (`sha256: 205e05ae2abbaa33a023344e6049910ff72d688c7fceec99a8e30d9ff5ea9ace`), empaquetando `assets/rag/lastbook.grag` (`192,206` bytes).
- **Worker nocturno daemon**: según [status.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/status.json), **`PID 5788`** activo en `201/604` completadas (`0` fallos en sesion, `392,448` tokens descargados de la nube, `35.67 s/task`, ETA `3.99` h).

### Pendiente
- En cuanto convenga pausar `PID 5788` o al cierre del lote, subir/instalar `Garlic-LLM 1.71` en PS4 para smoke test en vivo de `GET/POST /v1/rag` y `/openapi.json`.
- Siguiente bloque (`s114`): optimización CPU Jaguar (`P2-09` / `P3-11` en `chat/tokenizer.c` y `chat/cpu_auditor.c`), aprovechamiento de borradores `build/overnight-s107/drafts/` y curado de cambios públicos para `fork/community-contributions`.
