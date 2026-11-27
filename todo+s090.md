# s090 — preguntas reservadas 9B base/RAG/oracle completado y evaluado

Fecha local: 27 de noviembre de 2026. Predecesor: `s089`/`bc97e09`. `PR-72` local.
Informes: `docs/knowledge/RAG-HOLDOUT-s090.md`, `docs/validation/native9b-holdout-s090.json`.
Estado: `HOLDOUT_EVALUATION_COMPLETED`.

## Completado (`Medido`)

- **Campaña GPU PS4 (`1.60`, `Qwen3.5-9B`, sin LoRA, `fixed`)**:
  - `boot_tsc=132036160063717` constante en las **110 solicitudes GPU** (22 expansiones, 22 reranks, 66 respuestas).
  - La corrida inicial completó 42/66 respuestas (llamadas `0001`–`0070`) hasta un reinicio de socket en la llamada 71; se reanudó con `build/hardware-s090/resume_holdout.py` sobre el mismo proceso vivo sin alterar ni repetir los 42 registros previos ni los 6 archivos congelados en `pc/`.
  - `verify_native.py` **PASS**: `66/66` respuestas `stop`, 0 `\ufffd`, `each_saved_answer_matches_native_reply: true`, `native_profile_verified: true`, `corpus_unchanged: true`, `wal_empty: true`, `restoration: verified` (selector FTP ausente confirmado).
- **Corpus congelado (verificado antes y después)**:
  - `E:/GarlicKnowledge/experiments/s083-knowledge-v3.sqlite`: 646,807,552 bytes, SHA `79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087`, WAL vacío.
  - `E:/GarlicKnowledge/sources/wikipedia-es-offline-202610/artifact.zim`: 13,298,215,428 bytes, SHA `5601ff9adc204f14e0abbd291287c7b98fc028f4d2d12e9b0181948df6f903c9`.
- **Revisión y evaluación (`pc/rag_holdout_eval.py`)**:
  - Dataset `tests/data/rag-heldout-s090.json` (SHA `90bfbefea...`, 20 verificables + 2 controles sin datos) retirado de holdout tras primera exposición.
  - `masked-records.json` evaluado primero contra rúbrica congelada: `ratings.json` SHA-256 `b9a2256dd75eec96457edf9b41f56e014d5a36166f25d8116978398a3b6a3d71` fijado antes de inspeccionar etiquetas/trazas.
  - `source-reviews.json` SHA-256 `974f8dac2fbb33286e1cbe065484fc220c01f6212a43d1044b61915e652515fc`; salida final `build/hardware-s090/evaluation.json` (SHA `ec8c2f39...`).
  - **Resultados 20 verificables**: `base` **9/20** (3 fallos por citas `[S*]` fabricadas sin documentos), `rag` **15/20** (`10/20` `grounded_correct`, 0 citas fabricadas, **7 mejoras** y **1 regresión** pareada en `bond-coupon-price`), `oracle` diagnóstico **19/20** (solo falla `variance-denominator`).
  - **Controles sin datos (2)**: `base` **2/2**, `rag` **2/2**, `oracle` **2/2**.
  - **Latencia (mediana / suma)**: `base` 7.789 s / 172.779 s; `rag` 59.273 s / 1382.483 s (`7.61x` mediana); `oracle` 12.875 s / 273.218 s.
  - **Diagnóstico por etapa**: `fusion_pool_loss` 6 (`counter-zero`, `macro-water`, `beans-quick-method`, `bond-coupon-price`, `swot-boundaries`, `compendium-gifts`), `retrieval_pool_miss` 1 (`stack-ventilation`), `rerank_input_budget_loss` 0, `reranker_selection_loss` 0, `answer_context_budget_loss` 0, `answer_generation_failure` 3 (`variance-denominator`, `color-attributes`, `zelda-origins`), `oracle_generation_failure` 1 (`variance-denominator`), `correct_without_full_evidence` 5.
- **Suite y builds host**: 97/97 (`build/hardware-s090/host-final.log`), API standalone 1047 PASS, OpenOrbis 9B/4B built (`build9b.log`, `build4b.log`). Sin cambios en C ni binario PS4 (`1.60`).

## Aprendizaje y siguiente trabajo

- **Cuello de botella dominante**: la fusión RRF al top-8 (`fusion_pool_loss`, 6/20 casos con evidencia presente en `raw`) desplaza pasajes clave por ruido léxico antes de llegar al reranker (0/20 pérdidas en reranker y presupuesto). Próximo ajuste candidato (en otro sprint): mejorar fusión/filtrado previo a `rerank_input` (p. ej. ampliar `candidate_k` para rerank o ajustar pesos RRF/filtros de índices/changelog) y revisar negativas numéricas sobre datos explícitos de la pregunta (`variance-denominator`).
- **Tooling**: `pc/rag_holdout.py` y `pc/rag_holdout_eval.py` validados en hardware real y 97/97 tests; no se requiere nueva skill ni automatización adicional.
- **Restricciones vigentes**: corpus congelado en este sprint; LoRAs/persistencia avanzada pausados; no tocar `docs/audit-2026-11-21/` ni claves; no CLOSE/INSTALL/LAUNCH/CLEAN/9090/push. Commit local `main` solamente.
