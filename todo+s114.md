# Continuidad s114 — Optimizaciones CPU Jaguar (P2-09/P3-11), Simulador MoE/Cluster, Worker v2 y Curado Upstream

Fecha: 2026-11-28
Commit base: `0cfa6f0` (`main`)

## Resumen

En `s114` se completaron optimizaciones bit-exactas para AMD Jaguar, herramental derivado de los borradores nocturnos de la PS4 y una curacion limpia en la rama local `community-contributions`:

1. **Optimizaciones CPU Jaguar (`P2-09` / `P3-11`, salida 100% bit-exacta)**:
   - [chat/tokenizer.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/tokenizer.c):
     - En `bpe()` (`n <= 512`), cache local en stack (`pair_rank[512]` y `pair_merged[512]`) recalculando solo los `2` vecinos afectados (`best_i - 1`, `best_i`) por iteracion en vez de re-hashear todos los pares cada vez.
     - En `bpe_heap()`, empaquetado AoS (`BpeNode { id, next, prev }`, 12 B) dentro del mismo bloque `win * 40` sin alterar `ids`, conteo de `malloc` ni saturacion OOM.
     - En `pretoken()`, deteccion directa sin `strlen` para contracciones (`'s`, `'t`, `'re`, `'ve`, `'m`, `'ll`, `'d`).
   - [chat/cpu_auditor.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/cpu_auditor.c):
     - `has_embedded_nul()` usa `memchr`; `fw_check_redaction()` salta por primer byte con `memchr` antes de `memcmp`.
     - `evaluate_payload()` normaliza `payload` a minusculas una sola vez en stack mientras construye una mascara ASCII de `256` bits (`uint64_t present[4]`), y `contains_lower_prefiltered()` descarta en $O(1)$ las reglas cuyos extremos no existen en `payload`.
   - Creado micro-benchmark determinista y prueba de paridad en [tests/jaguar_microbench_test.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/tests/jaguar_microbench_test.c).
2. **Borradores nocturnos de PS4 convertidos en herramientas**:
   - Creado [pc/moe_cluster_sim.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/moe_cluster_sim.py) (stdlib, `--selftest`) calibrado con `I_p3_architecture_deepdives.md` (`MoeCacheSim` LRU 32 MiB / 500 MB/s / 60% overlap + `ClusterSim` PS4 Base+Pro con caida de nodo y fallback por RTT).
   - Actualizado [pc/garlic_worker.py](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/pc/garlic_worker.py) (v2): subcomando `rag` (`POST /v1/rag`), flags `--rag-query` / `--rag-topic` / `--audit` (`POST /v1/auditor` `check_critical` fail-closed `403`) y mocks/selftests loopback ampliados.
3. **Curado publico local (`community-contributions`)**:
   - Portado en rama local `community-contributions` el subconjunto autonomo publico (`chat/tokenizer.c`, `tests/jaguar_microbench_test.c`, `pc/moe_cluster_sim.py`, `pc/garlic_worker.py` y modulos compatibles verificados) dejando fuera toda documentacion privada (`todo+s*`, `dispatch-ledger.json`), sin `push` publico.

## Evidencia y estado

### Medido
- **Micro-benchmark y paridad CPU (`Medido`)**:
  - `tests/run.py` (`-O0` por defecto en host): `jaguar_microbench_test.c`: `tok_bench(real): 26.64 us/call (5.07 MB/s) | aud_bench: 19.34 us/call (7.65 MB/s) | 2227 checks, 0 failed`.
  - Con `-O2` (Zig C99): `tok_bench(real): 3.62 us/call (37.34 MB/s) | aud_bench: 3.54 us/call (41.86 MB/s) | 2227 checks, 0 failed`.
  - `tokenizer_test.c`: `39614 checks, 0 failed`; `cpu_auditor_test.c`: `116 checks, 0 failed`.
- **Suite host completa en `main`**: `python tests/run.py --build-dir build/hardware-s114/host-suite` -> **`105/105 tests passed`** (`pc/garlic_worker.py`: `SELFTEST PASS`; `pc/moe_cluster_sim.py`: `SELFTEST PASS`).
- **Build PKG `1.71` (`Medido`)**: `python build_chat.py` -> `exit 0`, generado `build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg` (`41,746,432` bytes).
- **Worker nocturno daemon**: [status.json](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/build/overnight-s107/status.json) reporta `PID 5788` en **`301/604`** completadas (`0` fallos en sesion, **`600,138`** tokens descargados de la nube, ETA `3.04` h).
