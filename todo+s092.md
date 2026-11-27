# Continuidad `s092` — Herramientas con firewall, puente Sidecar y deduplicación RRF (`PR-74`)

- **Predecesor**: `s091` / commit `903bd4a` (`PR-73`, enrutador determinista por reglas `47/48`, `98/98` suite host).
- **Alcance ejecutado (`P2-01 / P2-03 / P2-04 / P0-03`)**:
  1. [pc/rag_tools.py](pc/rag_tools.py): runtime fail-closed con reglas `allow/deny`, cuotas por regla, redacción de secretos, auditoría JSONL y 3 herramientas acotadas (`tool:calculator`, `tool:python_sandbox` AST sin `exec`/`eval`, `tool:console_telemetry`), más CLI `--selftest`.
  2. [pc/sidecar_sdk.py](pc/sidecar_sdk.py): clase `SidecarToolBridge` que exige política/cuota local antes de invocar `capabilities`, `memory-query`, `event-emit` o herramientas host.
  3. [pc/rag_assistant.py](pc/rag_assistant.py): banderas opt-in `--firewall-policy`, `--principal` y `--dedup-batches` (`dedup_batches=False` por defecto para compatibilidad binaria/firmas de `s090`; inyección `<verified_tool_output>` respetando el límite de 14,500 B UTF-8 en `pack_context`).
  4. [pc/rag_fusion_diag.py](pc/rag_fusion_diag.py): herramienta determinista `--selftest` y replay RRF sobre trazas congeladas de `s090`.
  5. [tests/rag_tools_test.py](tests/rag_tools_test.py) registrada en [tests/run.py](tests/run.py).

## Evidencia separada

- **`Medido (host)`**:
  - `python pc/rag_tools.py --selftest`: `PASS` (`8/8` checks; `sample_variance=4`, `population_variance=8/3` para `1, 3, 5`).
  - `python pc/rag_fusion_diag.py --selftest --heldout-dir build/hardware-s090/gpu-heldout --reviews build/hardware-s090/review/source-reviews.json --out build/hardware-s092/fusion-replay-s090.json`: `PASS`; replay post-hoc recupera `counter-zero` y `swot-boundaries` (**14/20 → 16/20**, `0` regresiones).
  - `python tests/run.py --build-dir build/hardware-s092/host-suite`: **99/99** pruebas superadas ([build/hardware-s092/host-final.log](build/hardware-s092/host-final.log)).
- **`Pendiente (PS4 live hardware)`**:
  - `http://192.168.137.2:8080` devolvió `WinError 10061` (conexión rechazada en `/health`, `/v1/models`, `/v1/lora`) durante la verificación final; queda pendiente probar en vivo con `Qwen3.5-9B` (`variance-denominator` con `--auto-route --firewall-policy` y `console_telemetry`) en el próximo arranque manual de la consola.
- **Hallazgos negativos y límites**:
  - En el replay post-hoc `s090`, 4 casos (`beans-quick-method`, `bond-coupon-price`, `compendium-gifts` por dilución BM25 dentro del top-12 y `stack-ventilation` por ausencia de término clave en `raw`) no se resuelven solo con deduplicación de lotes idénticos.
  - En `tests/rag_holdout_test.py`, el mock local `fused()` no acepta kwargs nuevos cuando `dedup_batches=False`; `rag_assistant.ask()` solo pasa `dedup_batches=True` cuando está activado para preservar compatibilidad total.

## Siguiente paso recomendado (`s093`)

1. Con PS4 arrancada manualmente en `API 1.60` (`Qwen3.5-9B`), ejecutar verificación viva acotada de `pc/rag_assistant.py --auto-route --firewall-policy --dedup-batches` sobre `variance-denominator` (con `tool:calculator`), `counter-zero` y `console_telemetry`, más control negativo con política restrictiva (`default_deny`).
2. Evaluar filtro o reranqueo BM25 por diversidad de fuente / consulta en un conjunto reservado nuevo antes de decidir sobre MLP o reranker ligero.
