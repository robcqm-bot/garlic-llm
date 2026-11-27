# Fusión RRF con reparación de kerning PDF, cobertura IDF y descenso estructural (`s093`)

Fecha local: 27 de noviembre de 2026 (`PR-75`, continuación de `s092`/`d200ab0`, prioridad `P2-01`).
Recibo verificable: [fusion-lexical-s093.json](../validation/fusion-lexical-s093.json).

## 1. Diagnóstico de la pérdida en fusión (`fusion_pool_loss`)

El análisis de los lotes `raw` congelados en `s090` identificó tres causas deterministas por las que pasajes oro recuperados por SQLite FTS5 caían fuera del top-8 tras la fusión RRF simple:

1. **Duplicación y falsos cognados interlingües**: al consultar corpus predominantemente en inglés con la pregunta original en español (Lote 0) y sus palabras clave en español (Lote 2), ambos lotes devuelven conjuntos de llaves casi idénticos (a veces con permutaciones menores de rango) o basados en un único término compartido (`"nominal"`, `"personal"`, título del libro), desplazando a pasajes sustantivos de rango 5–10 en la expansión inglesa (Lote 4).
2. **Cortes tipográficos (*kerning*) y ligaduras PDF**: fragmentos extraídos de PDFs como `good-and-cheap-university-copy` presentan divisiones de una letra (`"H ow to Cook D ried Beans"`, `"w ater"`, `"m inutes"`) que rompían la coincidencia léxica directa.
3. **Ruido estructural**: encabezados multilingües (`:fragment:0`), objetivos de aprendizaje (`"By the end of this section, you"`), índices alfabéticos con múltiples números de página y listas bibliográficas competían con párrafos explicativos.

## 2. Implementación (`pc/rag_fusion_diag.py` y `pc/rag_assistant.py`)

- `repair_kerning()`, `norm_tokens()` y `structural_penalty()` en [rag_fusion_diag.py](../../pc/rag_fusion_diag.py), integrados en `fuse_recorded_batches(..., lexical_rerank=True)`.
- Deduplicación por conjunto de llaves (`frozenset`) por backend, atenuación (`0.15x`) de lotes de baja especificidad (`<= 1` término discriminante cuando otro lote del mismo backend logra `>= 3`), bono acotado de cobertura léxica ponderada por IDF y penalización estructural determinista.
- Bandera opt-in `--lexical-fusion` (`lexical_rerank=False` por defecto) en [rag_assistant.py](../../pc/rag_assistant.py), preservando compatibilidad exacta con `s090`/`s092`.

## 3. Resultados verificados (`Medido (host)`)

### A. Replay post-hoc sobre trazas congeladas de `s090` (20 casos verificables)
- **Base (`dedup=False`)**: `14/20` supervivencia completa de testigos.
- **`s092` (`dedup=True`)**: `16/20` (`+counter-zero`, `+swot-boundaries`).
- **`s093` (`lexical_rerank=True`)**: **`19/20`** (`+beans-quick-method`, `+bond-coupon-price`, `+compendium-gifts`, `+counter-zero`, `+swot-boundaries`, **0 regresiones**). Único caso sin cobertura: `stack-ventilation`, cuyo pasaje oro no figura en `raw`.

### B. Nuevo conjunto reservado SQLite de 16 dominios (`tests/data/fusion-heldout-s093.json`)
Evaluado sobre el índice congelado `E:/GarlicKnowledge/experiments/s083-knowledge-v3.sqlite` (`SHA-256 79bf8089...`, WAL `0` bytes), sin reutilizar preguntas previas (`0` de `s090`/`s091`):
- **Cobertura en `raw`**: `16/16`.
- **Top-8 base (`dedup=False`)**: `13/16`.
- **Top-8 `dedup_only` (`s092`)**: `15/16` (`+eng-multiple-belts`, `+prog-recursion-advantage`).
- **Top-8 `lexical_rrf` (`s093`)**: **`15/16`**, **0 regresiones**.
- **Hallazgo negativo documentado (`elec-capacitor-phase`)**: en los tres modos el pasaje oro (`Kb655e8fe1903d6ca`, rango 4 en el lote inglés) quedó fuera del top-8 debido a que los lotes 0 y 1 coincidieron parcialmente sobre el término `"capacitor"` devolviendo conjuntos distintos entre sí pero sin superar al umbral de deduplicación.

### C. Suite de pruebas e impacto en hardware
- Suite host (`python tests/run.py --build-dir build/hardware-s093/host-suite`): **`99/99`** pruebas superadas ([host-final.log](../../build/hardware-s093/host-final.log)).
- Impacto de extremo a extremo sobre generación 9B en PS4 viva: **`Pendiente`** (la consola permaneció inaccesible desde `s092`).
