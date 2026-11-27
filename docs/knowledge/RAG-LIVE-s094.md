# Validación viva en PS4 `Qwen3.5-9B`: herramientas con firewall y fusión léxica (`s094`)

Fecha local: 27 de noviembre de 2026 (`PR-76`, continuación de `s093`/`06929d3`, prioridades `P2-01`, `P2-03`, `P0-03`).
Recibo verificable: [native9b-live-tools-fusion-s094.json](../validation/native9b-live-tools-fusion-s094.json).

## 1. Condiciones e invariantes de hardware (`Medido (PS4 hardware)`)

- **Consola**: PS4 viva `http://192.168.137.2:8080`, `API 1.60`, `Qwen3.5-9B`, `LoRA = null`, misma sesión (`boot_tsc = 132036160063717`), decodificador `fixed` auditado por `/v1/stats` y `/data/garlic_swar_policy.json` en todas las llamadas (`25` en la campaña + `1` re-prueba de telemetría tras ajuste de esquema).
- **Integridad y limpieza**: corpus congelado (`s083-knowledge-v3.sqlite` SHA-256 `79bf8089...`, WAL vacío; Wikipedia ES offline SHA-256 `5601ff9a...`), Kiwix offline en loopback (`127.0.0.1:18080`) cerrado al concluir, y `/data/garlic_bench_mode.txt` restaurado y verificado a `None` (`restoration: "verified"`).

## 2. Resultados en vivo (`pc/rag_live_s094.py`)

### A. Comparación controlada de firewall (`variance-denominator`)
- **Con `tool:calculator` autorizado (`allow`, `math:stats`)**: se inyecta `<verified_tool_output>` (`mean=3`, `sample_variance=4`, `population_variance=8/3`) junto con el pasaje `Kbb1824fb3b04518f`. `Qwen3.5-9B` respondió de forma completa y precisa (`4` y `8/3` / `2.67`, `[S1]`, `[S2]`, `0` citas desconocidas). En `s090`, tanto RAG como Oracle habían fallado este caso.
- **Control negativo con `FirewallPolicy()` vacía (`default_deny`)**: la herramienta fue bloqueada en host antes de ejecutarse (`tool_allowed: false`, `reason: "default_deny"`, sin `<verified_tool_output>`). Al no disponer de calculadora verificada, el modelo 9B alucinó aritméticamente una media de `2` y varianzas de `5.5` y `3.67`, demostrando en hardware real tanto la necesidad de la herramienta determinista como la eficacia del aislamiento *fail-closed*.

### B. Recuperación y generación sobre los `5/5` casos recuperables de `s090` (`lexical_rerank=True`)
Los cinco casos de `fusion_pool_loss` recuperados en host (`s093`) entraron al conjunto `fused` en vivo (`5/5`) y llegaron hasta `provided`:
- **`beans-quick-method-lex`**: recuperó `K4d85b09c61faedba` (`[S1]`) y respondió correctamente el procedimiento (*10 minutos de hervor*, drenar y cubrir con agua fresca), `0` citas desconocidas.
- **`bond-coupon-price-lex`**: recuperó `K02887477e83e0993` (`[S1..S3]`) y resolvió correctamente el cupón anual de `$80` y precio superior al nominal (corrigiendo la única regresión pareada de `s090`).
- **`compendium-gifts-lex`**: recuperó `K1f6cd164c9651e1e` (`[S1]`, `[S2]`) enumerando los 7 dones del Espíritu Santo.
- **`counter-zero-lex`**: recuperó ambos testigos en `fused` y `K50775a110b11a231` en `provided`, respondiendo igualdad y conversión `dict(c)` con `[S1]`, `[S2]`.
- **`swot-boundaries-lex`**: recuperó `Ka731da4eed6a806f` en `provided` con clasificación completa de los 4 factores FODA citada en `[S1]`, `[S2]`.

### C. Herramientas `python_sandbox` y `console_telemetry` + hallazgo real de hardware
- **`live-python-sandbox`**: `Counter(['b', 'a', 'b'])` evaluado en sandbox AST puro (`{'b': 2, 'a': 1}`), explicado correctamente sin citas inventadas.
- **Hallazgo real en `live-console-telemetry` (`Medido`)**: en la campaña inicial, `run_console_telemetry()` solo leyó claves planas de pruebas sintéticas y omitió el esquema real de `API 1.60` (`/v1/stats` usa `ts`, `metrics.*` y `memory.*`), devolviendo únicamente `{'api_job_state': 'idle', 'status': 'ok'}`; ante esa escasez de datos, el 9B tradujo `"idle"` como servicio inactivo e inventó `[S1]`. Tras ampliar [rag_tools.py](../../pc/rag_tools.py) para extraer `ts_seconds`, `metrics.api_*` y `memory.*_bytes` y repetir la llamada viva en PS4 ([telemetry-after-schema-fix.json](../../build/hardware-s094/telemetry-after-schema-fix.json)):
  - Entregó métricas reales (`api_prompt_tokens: 175458`, `api_completion_tokens: 22823`, `api_tokens_per_second_p50: 36.0419`, `direct_pool_total_bytes: 4831838208`, `flexible_pool_available_bytes: 30408704`) y eliminó la cita inventada (`unknown_citations: []`).
  - **Límite residual observado**: el modelo interpretó `api_finish_stop: 183` como *"183 segundos"* en lugar de conteo de respuestas completadas (`_count`).

## 3. Suite host (`Medido (host)`)

- `python pc/rag_tools.py --selftest`: **PASS** (`8/8`).
- `python tests/run.py --build-dir build/hardware-s094/host-suite`: **`99/99`** pruebas C y Python superadas ([host-final.log](../../build/hardware-s094/host-final.log)).
