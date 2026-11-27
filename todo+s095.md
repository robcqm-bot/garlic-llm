# Continuidad `s095` — Refinamiento RRF por palabra exacta, pretérito en router y unidades de telemetría (`PR-77`)

- **Predecesor**: `s094` / commit `856e64d` (`PR-76`).
- **Alcance ejecutado (`P2-01 / P2-03 / P0-01`)**:
  1. [pc/rag_fusion_diag.py](pc/rag_fusion_diag.py): agregada función `exact_words()` para especificidad de lote (sin truncamiento a 5 letras que confundía cognados español/inglés) + atenuación `0.15x` / `0.35x`.
  2. [pc/rag_router.py](pc/rag_router.py): añadida regla de conjugaciones en pretérito (`envié`, `compartí`, `proporcioné`, etc.) a `_ABSENCE_PATTERNS`.
  3. [pc/rag_tools.py](pc/rag_tools.py): añadidos `api_finish_stop_requests_count` y `api_finish_length_requests_count` en `run_console_telemetry()`.
  4. [tests/data/router-fusion-heldout-s095.json](tests/data/router-fusion-heldout-s095.json): nuevo conjunto reservado disyunto (`24` casos router + `12` casos fusión SQLite en 12 dominios, `0` preguntas reutilizadas).
  5. [tests/rag_router_test.py](tests/rag_router_test.py) y [tests/rag_tools_test.py](tests/rag_tools_test.py) ampliados.

## Evidencia separada (`Medido (host)`)

- **Conjunto reservado disyunto `s095`** ([build/hardware-s095/eval-s095.json](build/hardware-s095/eval-s095.json)):
  - Fusión léxica top-8: **`12/12`** (base `11/12`, `0` regresiones).
  - Router por reglas: **`21/24`** (`87.5%`; `route_accuracy: 95.83%`; `6/6` pretéritos, `6/6` dominios, `3/3` OOD, `5/6` tool, `1/3` ambiguos con razón `4/8 < 0.7`; `0/9` falsos RAG, `0` permisos).
- **Replays post-hoc sobre conjuntos previos**:
  - `s091` router: `47/48 → 48/48` (`abs-glucose` resuelto).
  - `s093` fusión: `13/16 → 16/16` (`elec-capacitor-phase` resuelto).
  - `s090` fusión: `14/20 → 19/20` (`0` regresiones).
- **Suite completa**: **`99/99`** pruebas C y Python superadas ([build/hardware-s095/host-final.log](build/hardware-s095/host-final.log)).

## Siguiente paso recomendado (`s096`)

- Con la consolidación del ciclo `P0` + `P1-02` + `P2-01` + `P2-03` verificada tanto en host como en PS4 viva (`s090`–`s095`), decidir si el siguiente sprint evalúa **`P2-04` (Sidecar autenticado en PS4 real `/v1/sidecar`)**, una **campaña reservada ciega completa en PS4 `9B` (`base` vs `RAG+léxico+herramientas`)** o si se abre el análisis comparativo de especialización/adaptadores (`P1`).
