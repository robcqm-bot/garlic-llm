# Continuidad `s099` — Cierre completo de Paquete B (`api_run.inc`) y Portes Comunitarios (`PR-81`)

- **Predecesor**: `s098` / commit `d147ed1` (`PR-80`).
- **Alcance ejecutado**:
  1. **Cableado completo del Paquete B en [chat/api_run.inc](chat/api_run.inc) y [chat/main.c](chat/main.c)**:
     - **Reutilización append-only `keepctx` segura para DeltaNet**: mantiene `api_live_ids[0..api_live_len)` y `api_live_lora`; cuando el nuevo prompt extiende exactamente al prefijo vivo bajo el mismo adaptador, omite `engine_reset(&eng)` y prefija solo el sufijo nuevo (`pos0 = api_live_len`), registrando `api_prompt_cache_hits` y `api_prompt_cache_reused_tokens`. Cualquier fallo, desconexión, OOM, `gpu_pending` o cambio de adaptador invalida de inmediato.
     - **Separación `reasoning_content` + `stream_options.include_usage`**: en streaming clasifica tokens `THINK`..`THINK_END` hacia `reasoning_content` y emite `api_json_usage_chunk` antes de `[DONE]` cuando `include_usage == 1`; en no-streaming separa `<think>...</think>`.
     - **`tool_calls` filtradas por `Firewall` (`API_FILTER_TOOLS` -> `fw_filter_tool_calls`)**: en [chat/main.c](chat/main.c) conecta la extracción XML/JSON de Qwen3.5 con `fw_filter_tool_calls(&firewall, "api", ...)` aplicando `default-deny` (`tool:<name>`) y redacción en vuelo, emitiendo `api_json_completion_tools` (`finish_reason: "tool_calls"`).
  2. **Portes únicos de forks comunitarios**:
     - **`psychoastronaut/garlic-llm`**: validación recursiva `api_tool_type_supported` en [chat/api_proto.c](chat/api_proto.c) para tipos JSON Schema en arreglos (`["string","null"]`) y `anyOf`.
     - **`Luckydynasty/garlic-llm`**: rechazo fail-closed de alias de ruta (`..`, `//`, `\`, NUL) en `api_http_parse` ([chat/api_proto.c](chat/api_proto.c)).
     - **`germanf/garlic-llm-oc`**: búsqueda web sin clave API (`parse_duckduckgo_html` + `run_web_search`) registrada como herramienta `web_search` bajo `default-deny` y redacción en [pc/rag_tools.py](pc/rag_tools.py).

## Evidencia separada

- **`Medido (host)`**:
  - `tests/api_proto_test.c`: **`154` checks, `0` fallos**.
  - `tests/api_run_test.c`: **`1,061` checks, `0` fallos** (incluyendo `test_agent_api_run_features`: `keepctx` sin reset, `include_usage`, `<think>` split y `tool_calls` filtrados).
  - `tests/rag_tools_test.py`: **`5/5`** pruebas superadas (incluyendo `web_search` bajo `default-deny` y redacción).
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s099/host-suite`): **`99/99`** pruebas superadas.
- **`Pendiente (PS4 live hardware)`**:
  - Compilación PKG y validación en consola real de `keepctx`, `reasoning_content`, `include_usage` y `tool_calls` filtrados por `/data/garlic_firewall.txt`.
