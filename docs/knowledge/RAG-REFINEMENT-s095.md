# Refinamiento determinista de fusión RRF, abstención en pretérito y unidades de telemetría (`s095`)

Fecha local: 27 de noviembre de 2026 (`PR-77`, continuación de `s094`/`856e64d`, prioridades `P2-01`, `P2-03`, `P0-01`).
Recibo verificable: [router-fusion-refinement-s095.json](../validation/router-fusion-refinement-s095.json).

## 1. Tres correcciones sobre hallazgos documentados (`s091`–`s094`)

1. **Especificidad de lote por palabra exacta en `pc/rag_fusion_diag.py`** (hallazgo `elec-capacitor-phase` de `s093`):
   - El cálculo previo de coincidencias discriminantes usaba prefijos de 5 letras (`norm_tokens`), haciendo que términos en español (`corriente`, `voltaje`, `impedancia`, `capacitor`) empataran falsamente con prefijos ingleses (`curre`, `volta`, `imped`, `capac`).
   - Se incorporó `exact_words()` (palabras completas y singularización simple, excluyendo título y términos comunes al lote) con atenuación de dos niveles (`0.15x` / `0.35x`).
2. **Abstención en pretérito en `pc/rag_router.py`** (hallazgo `abs-glucose` de `s091`):
   - `_ABSENCE_PATTERNS` ahora cubre conjugaciones de pretérito (`"no envié"`, `"no compartí"`, `"no proporcioné"`, `"no subí"`, `"no te pasé"`, `"no conecté"`).
3. **Unidades explícitas en telemetría PS4 en `pc/rag_tools.py`** (hallazgo `api_finish_stop` en `s094`):
   - `run_console_telemetry()` emite `api_finish_stop_requests_count` y `api_finish_length_requests_count` manteniendo compatibilidad previa.

## 2. Evaluación en nuevo conjunto reservado (`Medido (host)`)

Conjunto inédito [router-fusion-heldout-s095.json](../../tests/data/router-fusion-heldout-s095.json) (`0` preguntas reutilizadas de `s090`/`s091`/`s093`), recibo completo en [eval-s095.json](../../build/hardware-s095/eval-s095.json):

- **Fusión léxica (`12` casos / `12` dominios en SQLite `s083`)**: **`12/12`** en top-8 (frente a `11/12` base).
- **Router determinista (`24` casos nuevos)**: **`21/24` (`87.5%`)**, `route_accuracy = 95.83%`, **`6/6`** en abstención en pretérito, **`6/6`** en dominios (`critical_tier_only` exacto), **`3/3`** fuera de dominio, `0/9` falsos positivos RAG en abstención/OOD, `0` permisos concedidos, mediana `1,682 µs`.
  - **Hallazgos honestos en los 3 fallos nuevos**: `tool-ps4-tele` escribió `"estadísticas de latencia de la consola PS4"` (sustantivo métrico antes de `"PS4"`); en `amb-tie-carp-eng` y `amb-multi-agri-bot` sí detectó ambos candidatos esperados en `candidate_domains`, pero la razón de puntuación `4/8 < 0.7` no activó la bandera `ambiguous`.
- **Replays post-hoc (separados del conjunto reservado)**: `s091` sube de **`47/48 → 48/48`**; `s093` sube de **`15/16 → 16/16`** (`+elec-capacitor-phase`); `s090` se mantiene en **`19/20`** (`0` regresiones).
- **Suite completa host**: **`99/99`** pruebas superadas ([host-final.log](../../build/hardware-s095/host-final.log)).
