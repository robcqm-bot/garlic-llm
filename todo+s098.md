# Continuidad `s098` — Portes Upstream, Agent API con Firewall, Prompt Cache y Referencias P3 (`PR-80`)

- **Predecesor**: `s097` / commit `06d7f38` (`PR-79`).
- **Alcance ejecutado (Paquetes 1, 2 y 3)**:
  1. **Paquete 1 — Estabilidad y memoria upstream (`24e0d53`, `6cfc1ad`, `1620b87`)**:
     - [chat/main.c](chat/main.c): habilitado `__libc.threads_minus_1 = 1` al inicio de `main()` para activar los spin-locks de Newlib/FreeBSD antes de crear hilos `scePthreadCreate`.
     - [chat/tokenizer.c](chat/tokenizer.c): agregado `bpe_long` en ventanas de `4096` bytes (`BPE_MARGIN=512`) para pre-tokens mayores a `512` bytes sin truncamiento, conservando saturación segura bajo OOM.
     - [chat/api_transport.c](chat/api_transport.c): dimensionamiento exacto 1× `head_len + content_length` al crecer el buffer HTTP en `api_transport_read()`.
  2. **Paquete 2 — Agent API con Firewall y Prompt Prefix Cache (`69727cf`, `7f48df2`, `9e6a1ff`, PR #24 / PR #25)**:
     - [chat/api_proto.h](chat/api_proto.h) y [chat/api_proto.c](chat/api_proto.c): soporte de `stream_options.include_usage`, `tools`/`tool_choice`, `reasoning_content` (`api_json_completion_ex`, `api_json_chunk_ex`), `api_json_usage_chunk`, extractor `api_extract_tool_calls` (Qwen3.5 XML y JSON) y caché LRU de prefijos de 2 ranuras (`ApiPromptCache`).
     - [chat/firewall.h](chat/firewall.h) y [chat/firewall.c](chat/firewall.c): agregado `fw_filter_tool_calls()` (`default-deny` sobre capacidad `"tool"` + redacción en vuelo `fw_redact_ex` sobre argumentos).
     - Ampliadas pruebas unitarias en [tests/tokenizer_test.c](tests/tokenizer_test.c), [tests/api_transport_test.c](tests/api_transport_test.c), [tests/api_proto_test.c](tests/api_proto_test.c) y [tests/firewall_test.c](tests/firewall_test.c).
  3. **Paquete 3 — Referencias P3**:
     - [docs/knowledge/UPSTREAM-PR-REFERENCES-s098.md](docs/knowledge/UPSTREAM-PR-REFERENCES-s098.md) con análisis de PR #24 (`P3-01` MoE), PR #21 (`P3-07` Clúster) y PR #25 (`32K`/`keepctx`).
     - Actualizada la rama pública sanitizada `community-contributions` en `robcqm-bot/garlic-llm` y abierto el Issue `#28` en `leonardo-alegria/garlic-llm`.

## Evidencia separada

- **`Medido (host)`**:
  - `tests/tokenizer_test.c`: **`39,614` checks, `0` fallos** en `tests/run.py` (**`39,770` checks, `0` fallos** con `--asset chat/assets/tokenizer.bin`).
  - `tests/api_transport_test.c`: **`53` checks, `0` fallos**.
  - `tests/api_proto_test.c`: **`147` checks, `0` fallos**.
  - `tests/firewall_test.c`: **`85` checks, `0` fallos**.
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s098/host-suite`): **`99/99`** pruebas superadas.
- **`Pendiente (PS4 live hardware)`**:
  - Compilación PKG OpenOrbis e inyección de prueba viva en PS4 con `__libc.threads_minus_1 = 1` y las nuevas primitivas Agent API/Prompt Cache en `api_run.inc`.
