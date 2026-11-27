# Continuidad `s093` — Fusión RRF léxica con reparación de kerning y descenso estructural (`PR-75`)

- **Predecesor**: `s092` / commit `d200ab0` (`PR-74`, herramientas deterministas con firewall, puente Sidecar y deduplicación RRF `14/20 → 16/20`, `99/99` suite host).
- **Alcance ejecutado (`P2-01`)**:
  1. [pc/rag_fusion_diag.py](pc/rag_fusion_diag.py): agregados `repair_kerning`, `norm_tokens`, `structural_penalty`, `fuse_recorded_batches(..., lexical_rerank=True)` y evaluador SQLite `evaluate_heldout_fusion`.
  2. [pc/rag_assistant.py](pc/rag_assistant.py): agregada bandera opt-in `--lexical-fusion` (`lexical_rerank=False` por defecto para compatibilidad exacta con `s090`/`s092`).
  3. [tests/data/fusion-heldout-s093.json](tests/data/fusion-heldout-s093.json): nuevo conjunto reservado de 16 casos bilingües en 16 dominios distintos del corpus congelado `s083-knowledge-v3.sqlite` (`0` preguntas reutilizadas de `s090` o `s091`).
  4. [tests/rag_tools_test.py](tests/rag_tools_test.py): pruebas unitarias de reparación de *kerning*, penalización estructural, fusión léxica en `rag_assistant.py` e invariantes del dataset `s093`.

## Evidencia separada

- **`Medido (host)`**:
  - `pc/rag_fusion_diag.py --selftest`: `PASS` (`GOLD1, GOLD2` en top-2 con `lexical_rerank=True`).
  - Replay post-hoc sobre `s090` (20 casos): **`14/20` (base) → `16/20` (`dedup_only`) → `19/20` (`lexical_rrf`)**, `0` regresiones; recupera `beans-quick-method`, `bond-coupon-price`, `compendium-gifts`, `counter-zero` y `swot-boundaries`.
  - Evaluación reservada SQLite (`fusion-heldout-s093.json`, 16/16 en `raw`): **`13/16` (base) → `15/16` (`dedup_only`) → `15/16` (`lexical_rrf`)**; receipt en [build/hardware-s093/fusion-eval-s093.json](build/hardware-s093/fusion-eval-s093.json).
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s093/host-suite`): **`99/99`** pruebas superadas ([build/hardware-s093/host-final.log](build/hardware-s093/host-final.log)).
- **`Pendiente (PS4 live hardware)`**:
  - Evaluación viva extremo a extremo en `Qwen3.5-9B` (`API 1.60`) con `--auto-route --firewall-policy --lexical-fusion` para medir impacto conjunto en precisión final de respuesta y latencia (consola fuera de línea desde `s092`).
- **Hallazgo negativo**:
  - En `elec-capacitor-phase`, el pasaje oro (`Kb655e8fe1903d6ca`) quedó fuera del top-8 en los tres modos de fusión por solapamiento parcial sobre `"capacitor"` entre lotes españoles no idénticos. No se alteró el algoritmo ni el dataset tras medirlo.

## Siguiente paso recomendado (`s094`)

1. Con la PS4 encendida manualmente en `API 1.60` (`Qwen3.5-9B`), ejecutar verificación viva acotada de los casos recuperados (`variance-denominator` con `tool:calculator`, `beans-quick-method`, `bond-coupon-price`, `counter-zero` y `console_telemetry`) junto con controles negativos de firewall (`default_deny`).
2. Evaluar si `P2-01` requiere recuperación densa/híbrida ligera o expansión bilingüe ajustada para casos tipo `elec-capacitor-phase` / `stack-ventilation` antes de decidir especialización (`P1` / adaptadores).
