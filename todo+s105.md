# Continuidad `s105` — `pc/garlic_worker.py`, Subida `1.64`, Prueba Live `1.63` (`/v1/scheduler`) y Nota `P3` `Recursive-Self-Improving-Loopers` (`PR-87`)

- **Predecesor**: `s104` / commit `4c30532` (`PR-86`).
- **Alcance ejecutado**:
  1. **Subida de `Garlic-LLM-1.64.pkg` a PS4**:
     - Transferido vía GoldHEN FTP (`192.168.137.2:2121`) a `/data/pkg/Garlic-LLM-1.64.pkg` y verificado tamaño exacto remoto de `41,418,752` bytes (`sha256: dbdd47dff1da1e4d2586691e9865874fe1cf0e22b2d67972a431f136992669c6`).
  2. **Validación viva parcial en PS4 `1.63` ([docs/validation/live-ps4-1.63-s105.json](docs/validation/live-ps4-1.63-s105.json))**:
     - `GET/POST /v1/scheduler` verificado en vivo contra `Garlic-LLM-1.63.pkg` (`192.168.137.2:8080`): `submit` (`200`), `tick` con `console_awake=false` (`paused_standby`), `tick` con `foreground_busy=true` (`deferred_busy`), `tick` normal (`dispatch`), `tick` bajo `thermal_state=protect` (`paused_protect`, `should_yield_running=true`), `complete` (`200`), `cancel` (`200`) y controles negativos `404`/`400`.
     - La prueba de GPU en vivo de `pc/garlic_worker.py` (`POST /v1/chat/completions`) expiró tras `90 s` porque en `/data/ps4ai_log.txt` quedó abierto el cuadro de teclado en pantalla desde `t=65.602 s`, bloqueando `main()` antes de alcanzar `api_take()` (`queued chat cancelled after connection error` en `777.688 s`).
  3. **Worker local de ahorro de tokens ([pc/garlic_worker.py](pc/garlic_worker.py))**:
     - CLI stdlib puro (`summarize`, `extract`, `draft-tests`, `batch`, `--selftest`) apuntando a `/v1/chat/completions` con autenticación Bearer, `scrub_secret()`, recorte determinista `--max-input-chars`, `keepctx` y reintentos acotados ante `503 busy`. Registrado en [tests/run.py](tests/run.py).
  4. **Nota `P3` en Backlog ([docs/design/2026-11-20-backlog-addendum.md](docs/design/2026-11-20-backlog-addendum.md))**:
     - Documentada evaluación de `eelbaz/Recursive-Self-Improving-Loopers` bajo **`P3`** (arquitectura futura 2B–4B *looped* / adaptadores selectivos entrenados en PC; no aplicable directo a `Qwen3.5-9B`).

## Evidencia separada

- **`Medido (PS4 hardware — FTP y `/v1/scheduler` 1.63)`**:
  - `/data/pkg/Garlic-LLM-1.64.pkg` verificado (`41,418,752` bytes).
  - `/v1/scheduler` en vivo `1.63`: `submit`, `paused_standby`, `deferred_busy`, `dispatch`, `paused_protect` (`should_yield_running=true`), `complete`, `cancel`, `404`/`400` superados.
- **`Medido (host)`**:
  - `python pc/garlic_worker.py --selftest`: **`SELFTEST PASS`** (mock HTTP loopback con `503` backoff, `401` scrubbing, `truncate_input`, `summarize`, `extract`, `draft-tests`, `batch`).
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s105/host-suite`): **`100/100 tests passed`**.
- **`Calculado` / `Hipótesis`**:
  - Evaluación de `Recursive-Self-Improving-Loopers` en `P3` y potencial de ahorro de tokens con `pc/garlic_worker.py`.
- **`Pendiente (PS4 live hardware)`**:
  - Smoke live en GPU de `pc/garlic_worker.py` (con la pantalla de chat libre del teclado) y validación viva de `/v1/auditor` tras instalar `Garlic-LLM-1.64.pkg`.
