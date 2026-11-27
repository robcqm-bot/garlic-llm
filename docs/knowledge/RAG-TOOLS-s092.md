# Herramientas deterministas con firewall, puente Sidecar y deduplicación RRF (`s092`)

Fecha local: 27 de noviembre de 2026 (`PR-74`, continuación de `s091`/`903bd4a`, prioridades `P2-01`, `P2-03`, `P2-04`, `P0-03`).
Recibo verificable: [firewall-tools-s092.json](../validation/firewall-tools-s092.json).

## 1. Runtime de herramientas con firewall fail-closed (`pc/rag_tools.py`)

Siguiendo la semántica C de [firewall.h](../../chat/firewall.h) y [tool_runtime.h](../../chat/tool_runtime.h), [rag_tools.py](../../pc/rag_tools.py) implementa ejecución determinista gobernada por políticas explícitas:

- **Default deny (`fail-closed`)**: ninguna herramienta se ejecuta sin regla `<allow|deny> <principal> <capability> <target> [quota]` coincidente con cuota positiva o ilimitada (`-1`). Un `deny` explícito siempre prevalece (`reason: "explicit_deny"`), y las sugerencias de [rag_router.py](../../pc/rag_router.py) nunca otorgan permisos (`permission_granted: false`).
- **Auditoría y redacción**: redacta tokens/claves (`Bearer`, `api_key`, `token`, `password`, `secret`, `sk-` y secretos explícitos del llamador) y emite auditoría JSONL estructurada con cuotas restantes y duración en microsegundos.
- **Tres herramientas acotadas y verificables**:
  1. `tool:calculator` (`math:arithmetic`, `math:stats`): aritmética exacta en `Decimal` (exponentes acotados a `[-12, 12]`) y estadística exacta sobre muestras (`mean`, `population_variance` con denominador $N$ y `sample_variance` con denominador $n-1$). Para `1, 3, 5` devuelve `mean = 3`, `sample_variance = 4` (`n-1=2`) y `population_variance = 8/3` (`N=3`), atacando directamente el fallo de generación detectado en `variance-denominator` durante `s090`.
  2. `tool:python_sandbox` (`sandbox:ast_eval`): evaluador AST puro sin `exec`/`eval` con lista blanca de builtins (`len`, `sum`, `min`, `max`, `abs`, `round`, `sorted`, `Counter`, conversiones escalares/colecciones), tope de 128 nodos AST, profundidad 16, 64 ítems y 512 caracteres; rechaza importaciones, accesos a atributos (`.items()`, etc.), lambdas y comprensiones con `unsafe_ast_node`.
  3. `tool:console_telemetry` (`ps4:health_stats`): lectura acotada y solo lectura de `/health` y `/v1/stats` cuando el cliente está presente y autorizado.

## 2. Puente Sidecar (`pc/sidecar_sdk.py`) e integración en `pc/rag_assistant.py`

- `SidecarToolBridge` en [sidecar_sdk.py](../../pc/sidecar_sdk.py) antepone `FirewallPolicy` local (`sidecar:capabilities`, `sidecar:memory-query`, `sidecar:event-emit` y delegación a `FirewallToolRuntime`) con auditoría y error `SidecarDeniedError` ante denegación o cuota agotada.
- En [rag_assistant.py](../../pc/rag_assistant.py), las banderas opt-in `--firewall-policy`, `--principal` y `--dedup-batches` permiten:
  - Inyectar `<verified_tool_output>` cuando la política autoriza la herramienta, respetando estrictamente el tope nativo de **14,500 bytes UTF-8** junto a `<reference_documents>` en `pack_context()`.
  - Activar en `fused(..., dedup_batches=True)` la deduplicación de lotes idénticos `(backend, tuple(keys))` y desempate por mejor rango individual (`best_rank`). Cuando `dedup_batches=False` (por defecto), se conserva exactamente el comportamiento y las firmas previas de `s090`.

## 3. Verificación (`Medido (host)` vs `Pendiente (hardware PS4)`)

- **`Medido (host)`**:
  - `python pc/rag_tools.py --selftest`: **PASS** (`8/8` comprobaciones; `variance(1,3,5)` muestra `4` y población `8/3`; denegación por omisión, cuota agotada, `unsafe_ast_node`, telemetría mock y redacción de secretos).
  - `python pc/rag_fusion_diag.py --selftest --heldout-dir build/hardware-s090/gpu-heldout --reviews build/hardware-s090/review/source-reviews.json --out build/hardware-s092/fusion-replay-s090.json`: **PASS**. En replay post-hoc sobre las 20 preguntas verificables congeladas de `s090`, `dedup_batches=True` eleva la supervivencia completa de testigos en `fused` de **14/20 → 16/20**, recuperando `counter-zero` y `swot-boundaries` con **0 regresiones** (`beans-quick-method`, `bond-coupon-price`, `compendium-gifts` siguen cayendo por dilución BM25 intra-fuente y `stack-ventilation` por vocablo ausente en `raw`).
  - `python tests/run.py --build-dir build/hardware-s092/host-suite`: **99/99** pruebas C y Python superadas ([host-final.log](../../build/hardware-s092/host-final.log)), incluyendo las 4 pruebas unitarias de [rag_tools_test.py](../../tests/rag_tools_test.py).
- **`Pendiente (hardware PS4)`**:
  - El endpoint `http://192.168.137.2:8080` rechazó conexiones (`WinError 10061` en `/health`, `/v1/models`, `/v1/lora`) durante el cierre de `s092`; conforme a las reglas del proyecto no se ejecutó lanzamiento remoto y la prueba viva de `variance-denominator` + `console_telemetry` en el 9B real queda pendiente para el siguiente arranque manual de la consola.
