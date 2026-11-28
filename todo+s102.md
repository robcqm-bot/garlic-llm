# Continuidad `s102` — Validación Viva en PS4 (`Garlic-LLM 1.62`) de `keepctx` `Qwen3.5-9B` y `P2-06` Modo Sofá (`PR-84`)

- **Predecesor**: `s101` / commit `b7fda11` (`PR-83`).
- **Binario verificado en consola real (`192.168.137.2:8080`)**:
  - `/data/pkg/Garlic-LLM-1.62.pkg` (`41,418,752` bytes, `sha256: 57027bb06aa2358ce0aac3b308c2fb7698941d534e40bbd6078d47a0e0a3fa62`).
  - Log de arranque verificado: `[garlic    1.307] sofa_mode: initialized (pads=4, D5_private_audio=0)`.

## Evidencia separada (`Medido (PS4 live hardware 1.62)`)

Recibo verificable: [docs/validation/live-ps4-1.62-s102.json](docs/validation/live-ps4-1.62-s102.json).

1. **`keepctx` en `Qwen3.5-9B` vivo (hit real de KV + DeltaNet)**:
   - Turno 1 (`28` prompt tokens + `1` completion token = `29` tokens en vivo): `api: prefill next_token=3793 (start=0)` → `"OK"`.
   - Turno 2 (`55` prompt tokens): `api: prefill next_token=238180 (start=29)` → omitió `engine_reset(&eng)`, reutilizó los **`29`** tokens previos (prefill solo de `26` tokens nuevos) y recordó **`"GARLIC-162"`** con **`api_prompt_cache_hits` delta = `1`** *(nota: `api_prompt_cache_reused_tokens` reportó delta `0` en `/v1/stats`, mientras el log real de PS4 confirma `start=29`)*.
2. **`P2-06` Modo Sofá Multiusuario (`/v1/sofa`)**:
   - `GET /v1/sofa`: **`HTTP 200`**, `initialized: true`, `active_pad: -1`, `private_audio_gate_passed: false`.
   - `bind` pad `0` (`alice`, `private`, `allow_tools: true`) y pad `1` (`bob`, `public`, `allow_tools: false`) → **`HTTP 200`**.
   - `focus` pad `0` → **`HTTP 200`**, `active_pad: 0`.
   - Aislamiento multiusuario (`check_access` a recurso privado de `alice`): pad `1` (`bob`) rechazado con **`HTTP 403`** (`allowed: false`); pad `0` (`alice`) permitido con **`HTTP 200`** (`allowed: true`).
   - Gate hardware Experimento D5 (`request_private_audio` pad `0`): rechazado fail-closed con **`HTTP 403`** (`err_audio_gate`).
   - Limpieza posterior (`unbind` pad `0` y `1`): **`HTTP 200`**, `pads: []`.
