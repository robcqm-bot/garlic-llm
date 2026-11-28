# Referencias Upstream y PRs para P3 y Estabilidad (`s098` / `PR-80`)

Fecha local: 27 de noviembre de 2026 (`s098`, continuación de `s097` / commit `06d7f38`).

## 1. Estado de Upstream (`leonardo-alegria/garlic-llm`)

- Commit `HEAD` de upstream al momento de este análisis: `e8263d9` (**v1.20**).
- La rama experimental `v1.21` fue retirada temporalmente en upstream (`e8263d9`) debido a fallos de arranque `CE-41839-5` en algunas consolas mientras se investiga la causa raíz.

## 2. Portes aplicados en `s098` (Paquete 1 + Paquete 2)

1. **Locks de librería C antes de lanzar hilos (`24e0d53`)**:
   - Activación de `__libc.threads_minus_1 = 1;` al inicio de `main()` en [chat/main.c](../../chat/main.c) para proteger `malloc`/`free`/`realloc` y `FILE*` cuando coexisten los hilos `scePthreadCreate` de API, pantalla y voz.
2. **Pre-tokens BPE largos sin truncamiento a 512 bytes (`6cfc1ad`)**:
   - Implementación de `bpe_long` con heap acotado en ventanas de `4096` bytes (`BPE_MARGIN=512`) en [chat/tokenizer.c](../../chat/tokenizer.c), conservando saturación determinista bajo OOM.
3. **Buffer HTTP 1× exacto en `api_transport_read` (`1620b87`)**:
   - Dimensionamiento exacto `head_len + content_length` en [chat/api_transport.c](../../chat/api_transport.c) para evitar duplicaciones innecesarias de memoria flexible en PS4.
4. **Agent API + Firewall Gate + Prompt Prefix Cache (`69727cf`, `7f48df2`, `9e6a1ff`, PR #24, PR #25)**:
   - `stream_options.include_usage`, `tools` y `tool_choice` en [chat/api_proto.c](../../chat/api_proto.c).
   - `reasoning_content` (`api_json_completion_ex`, `api_json_chunk_ex`) y chunk final de uso (`api_json_usage_chunk`).
   - Extractor `api_extract_tool_calls` (formatos Qwen3.5 XML y JSON) combinado con `fw_filter_tool_calls` en [chat/firewall.c](../../chat/firewall.c) para aplicar `default-deny` y redacción `<redacted>` antes de ejecutar cualquier herramienta.
   - Caché LRU de prefijos de 2 ranuras (`ApiPromptCache`, hasta `2048` tokens por ranura).

## 3. Referencias arquitectónicas guardadas para P3 (Licencia GPL-3.0)

- **`P3-01` — MoE Streaming**:
  - Referencia externa: PR #24 de `DJTOMATO` (`chat/engine_maple.inc`, soporte experimental Maple 20B MoE sobre v1.20 estable).
  - Complementa nuestro módulo portable en host [chat/moe_cache.c](../../chat/moe_cache.c) cuando se abra la fase de pruebas de prefetch MoE en PS4.
- **`P3-07` — Clúster PS4 + PS4 Pro**:
  - Referencia externa: PR #21 de `bemor187` (`Darkgarlic cluster 2x`, `chat/cluster.c` / `chat/cluster.h`).
  - Complementa nuestro coordinador portable [chat/cluster_coord.c](../../chat/cluster_coord.c) para distribución de capas/etapas por LAN.
- **Escalado de contexto a 32K y `keepctx`**:
  - Referencia externa: PR #25 de `Zeepyro` (`MAX_SEQ` 32K en shaders + live-fit al arranque + reutilización de sesión viva entre peticiones API).
  - Su adopción en binario de consola queda condicionada a medir el presupuesto VRAM en PS4 base sin romper LoRA hot-swap ni audio.
