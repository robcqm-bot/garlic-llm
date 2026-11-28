# Continuidad `s100` — Validación Viva en PS4 (`Garlic-LLM 1.61`) de `s098` + `s099` (`PR-82`)

- **Predecesor**: `s099` / `74ba0f8` (`build_chat.py` v1.61, código `950408b`).
- **Binario verificado en consola real (`192.168.137.2:8080`)**:
  - Paquete `/data/pkg/Garlic-LLM-1.61.pkg` (`41,418,752` bytes, `sha256: ef8def224b785f27c49d8bba2275337716629845eb00fdb8634dad6ce6315112`).
  - Modelo nativo: `Qwen3.5-9B`, `memory.direct_pool_total`: `4,831,838,208` bytes, `memory.flexible_pool_available`: `34,603,008` bytes.
  - Firma de log verificada en `/data/ps4ai_log.txt`: `api: prefill next_token=... (start=0), bench_mode=-1`.

## Evidencia separada (`Medido (PS4 live hardware 1.61)`)

Recibo verificable: [docs/validation/live-ps4-1.61-s100.json](docs/validation/live-ps4-1.61-s100.json).

1. **Rechazo de alias de ruta (`Luckydynasty`)**:
   - `GET //v1/models` → **`HTTP/1.1 400 Bad Request`**.
   - `GET /v1/../v1/models` → **`HTTP/1.1 400 Bad Request`**.
2. **Validación de esquemas `tools` (`psychoastronaut`)**:
   - Esquema inválido (`{"type":"bogus"}`) → **`HTTP 400`** (`Unsupported tool parameter schema type.`).
   - Esquema válido (`{"anyOf":[{"type":["string","null"]},{"type":"integer"}]}`) → **`HTTP 200`** (`"OK"`).
3. **Tokenizador `bpe_long` (>512 B, `6cfc1ad`)**:
   - Pre-token continuo de `700` bytes (`"a" * 700`) → **`HTTP 200`**, `prompt_tokens: 105`, `completion_tokens: 2`.
4. **Streaming + `stream_options.include_usage`**:
   - **`HTTP 200`**, `5` eventos SSE, chunk final `{"choices":[],"usage":{"prompt_tokens":18,"completion_tokens":2,"total_tokens":20}}` antes de `data: [DONE]`.
5. **Reutilización `keepctx` en `Qwen3.5-9B` (hallazgo medido)**:
   - Turno 1 respondió `"OK"`, Turno 2 recordó `"GARLIC-99"` (`HTTP 200`), pero **`api_prompt_cache_hits` delta = `0`** (`reused_tokens_delta = 0`).
   - **Causa raíz identificada en hardware**: con `eng.qwen35 == 1`, Turno 1 inserta `THINK + "\n\n" + THINK_END + "\n\n"` antes de `"OK"`, mientras que Turno 2 codifica el mensaje histórico `assistant` sin ese bloque `<think>` vacío, haciendo divergir el prefijo exacto de tokens en `THINK`. Queda pendiente de seguimiento alinear el prefijo hasta `IM_START "assistant\n"` o incluir el bloque vacío en historial.
6. **Firewall Reload + `tool_calls` extremo a extremo**:
   - `/data/garlic_firewall.txt` cargado por FTP (`allow api tool:calculator *`, `deny api tool:shell *`, `redact SECRET_LIVE_99`) → `POST /v1/sidecar/reload` **`HTTP 200`** (`fw_rules: 2, fw_redact: 1`).
   - `POST /v1/chat/completions` con `tools: [calculator]` → **`HTTP 200`**, `finish_reason: "tool_calls"`, `tool_calls: [{"id":"call_0","type":"function","function":{"name":"calculator","arguments":"{\"expr\":\"2+2\"}"}}]`.
   - Limpieza ejecutada y recargada → `fw_rules: 0, fw_redact: 0, clients: 0`.
