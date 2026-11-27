# Continuidad `s094` — Validación viva en PS4 de herramientas con firewall y fusión léxica (`PR-76`)

- **Predecesor**: `s093` / commit `06929d3` (`PR-75`).
- **Alcance ejecutado (`P2-01 / P2-03 / P0-03`)**:
  1. [pc/rag_live_s094.py](pc/rag_live_s094.py): corredor determinista y reanudable de campaña viva en PS4 con auditoría por llamada de `boot_tsc`, `bench_mode_fixed`, perfil SWAR y restauración en `finally:`.
  2. Campaña viva ejecutada sobre PS4 `API 1.60` / `Qwen3.5-9B` (`boot_tsc=132036160063717`) con 9 casos (`25` llamadas GPU) + re-prueba de esquema real de `/v1/stats` (`1` llamada GPU).
  3. [pc/rag_tools.py](pc/rag_tools.py): ampliación de `run_console_telemetry()` al esquema real de `/v1/stats` (`ts`, `metrics.*`, `memory.*`) tras descubrir en la PS4 viva que las claves planas previas omitían los contadores reales.
  4. [tests/rag_tools_test.py](tests/rag_tools_test.py): prueba unitaria del esquema real de `/v1/stats` y helpers de `rag_live_s094.py`.

## Evidencia separada

- **`Medido (PS4 hardware)`**:
  - `variance-denominator-tool-allow`: `tool:calculator` permitido → respuesta exacta (`4` y `8/3`) con `[S1]`, `[S2]` (`0` citas desconocidas).
  - `variance-denominator-tool-deny`: `default_deny` bloqueó la herramienta sin inyectar salida; el 9B alucinó media `2` y varianzas `5.5` / `3.67`, demostrando el contraste real.
  - `5/5` casos recuperables de `fusion_pool_loss` (`beans-quick-method-lex`, `bond-coupon-price-lex`, `compendium-gifts-lex`, `counter-zero-lex`, `swot-boundaries-lex`) llegaron a `fused` (`5/5`) y `provided` (`5/5`) con `finish_reason="stop"`, `0` citas desconocidas y respuestas completas.
  - `live-python-sandbox`: AST sandbox devolvió `{'b': 2, 'a': 1}` y el 9B lo explicó con `0` citas inventadas.
  - `live-console-telemetry`: tras ajustar el parser real de `/v1/stats`, `telemetry-after-schema-fix.json` entregó tokens, `tok/s` (`36.0419`) y memoria GPU/flexible con `unknown_citations: []` (hallazgo menor restante: 9B interpretó `api_finish_stop: 183` como segundos).
  - Corpus congelado (`s083-knowledge-v3.sqlite` y ZIM) sin cambios y `/data/garlic_bench_mode.txt` restaurado a `None`.
- **`Medido (host)`**:
  - `python pc/rag_tools.py --selftest`: `PASS` (`8/8`).
  - `python tests/run.py --build-dir build/hardware-s094/host-suite`: **`99/99`** pruebas superadas ([build/hardware-s094/host-final.log](build/hardware-s094/host-final.log)).

## Siguiente paso recomendado (`s095`)

1. Renombrar/etiquetar explícitamente los campos de telemetría con unidades/sufijos (`api_finish_stop_requests_count`) para evitar confusiones semánticas de unidades en modelos 9B.
2. Evaluar con el propietario si conviene una **nueva campaña reservada ciega** de `RAG + herramientas + fusión léxica` (preguntas inéditas) frente a `base`, o avanzar al siguiente bloque del backlog (`P2-04` Sidecar en consola / `P1` especialización tras cerrar `P2-01..P2-03`).
