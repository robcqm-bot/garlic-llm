# Continuidad s116 — Prioridad a Calidad de Respuesta en PS4 9B (`GARLIC_TV_PROMPT_RULES`) y Subida PKG 1.73

Fecha: 2026-11-28
Commit base: `44b8999` (`main`)

## Resumen y Hallazgo Negativo en Hardware

- **Hallazgo negativo (`Medido` en uso real en consola `1.72`)**: limitar el prompt del sistema de TV (`GARLIC_TV_PROMPT_RULES` en [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c) y `PROMPT_PROFILES["chat_tv"]` en [pc/garlic_worker.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/garlic_worker.py)) con `"default to 2-4 crisp sentences"` y `"refuse in one plain sentence"` **redujo la calidad y utilidad de las respuestas** en `Qwen3.5-9B`, cortando explicaciones antes de desarrollar detalles útiles aunque la consola disponía de presupuesto suficiente.
- **Corrección en `1.73`**:
  - En [chat/main.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/main.c) (`GARLIC_TV_PROMPT_RULES`) y [pc/garlic_worker.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/garlic_worker.py) (`PROMPT_PROFILES["chat_tv"]`), se retiró el tope artificial de `2-4` frases y se instruyó explícitamente a priorizar **precisión, claridad y profundidad completa** escalada a la pregunta (tolerando errores de dictado STT, igualando el idioma del usuario y declarando incertidumbre sin inventar hechos).
  - Se mantienen separados los perfiles compactos (`worker_rag`, `agent_tools`) en `pc/garlic_worker.py` para tareas automáticas donde sí interesa extracción JSON o viñetas densas.
- Actualizados [build_chat.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build_chat.py) y [openapi.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/assets/openapi.json) a `"1.73"`.

## Evidencia y estado

### Medido
- **Comprobación previa en PS4 `1.72`**: `GET /health` -> `200`, `GET /openapi.json` -> `200` (`version: "1.72"`, `31` rutas).
- **Suite host completa tras las ediciones finales**: `python tests/run.py --build-dir build/hardware-s116/host-suite` -> **`105/105 tests passed`** (`pc/garlic_worker.py`: `SELFTEST PASS`; `tests/openapi_contract_test.py`: `Ran 3 tests OK`).
- **Build y subida FTP `1.73`**: `python build_chat.py` -> `exit 0`, respaldo [Garlic-LLM-1.73.pkg](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/chat/Garlic-LLM-1.73.pkg) (**`41,746,432` bytes**, `sha256: 3d22e7a34ba55b695a9475a8ce2a984c885fa9e32926d3b5bc4896ebcdd224ec`) y transferencia FTP a **`/data/pkg/Garlic-LLM-1.73.pkg`** (`remote_bytes=41746432`).
- **Worker nocturno pausado con checkpoint**: `412` tareas exitosas de `604` en [garlic-results.jsonl](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/garlic-results.jsonl) (`814,295` tokens descargados de la nube).

### Pendiente
- Instalar `/data/pkg/Garlic-LLM-1.73.pkg` en la PS4, verificar la mejora cualitativa de respuestas y el botón PS en teclado/mouse (`Win` / `Pause` / `Clic central`), y reanudar [run_overnight.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/run_overnight.py) por las `192` tareas restantes.
