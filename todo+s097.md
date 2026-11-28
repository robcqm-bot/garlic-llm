# Continuidad `s097` — Validación Viva en PS4 de Sidecar IPC y SDK Selftest (`PR-79`)

- **Predecesor**: `s096` / commit `c4a1e2b` (`PR-78`).
- **Alcance ejecutado (`P2-04 / P2-05 / P0-03`)**:
  1. Conexión y autenticación viva sobre la consola PS4 (`192.168.137.2:8080`) usando la clave real autorizada.
  2. Validación viva de recarga en caliente de políticas y clientes en `/v1/sidecar/reload` sobre hardware real con restauración limpia posterior (fail-closed restaurado).
  3. Ejecución directa en PS4 viva de las operaciones IPC del sidecar (`ping`, `capabilities`, `memory-query`) y verificación de controles negativos (rechazo 401 ante credenciales inválidas y 403 ante denegación por firewall).
  4. Agregado CLI `--selftest` determinista en [pc/sidecar_sdk.py](pc/sidecar_sdk.py) e integrado en la suite de pruebas en [tests/sidecar_sdk_test.py](tests/sidecar_sdk_test.py).

## Evidencia separada

- **`Medido (PS4 live hardware)`**:
  - `/v1/sidecar/reload`: `HTTP 200` (`fw_rules: 1`, `clients: 1`).
  - `/v1/sidecar`: `ping` OK (v1), `capabilities` OK (ops: ping, capabilities, memory-query; gpu_queue_isolated: true), `memory-query` OK (`direct_total_bytes: 4831838208`, `flex_available_bytes: 30408704`).
  - Controles negativos: 401 para apps no registradas o tokens erróneos; 403 ante regla denegada.
  - Limpieza confirmada en PS4: recarga post-test restaurada a `clients: 0`, `fw_rules: 0`.
  - Recibo verificable: [docs/validation/sidecar-live-ps4-s097.json](docs/validation/sidecar-live-ps4-s097.json) y reporte en [docs/knowledge/SIDECAR-LIVE-s097.md](docs/knowledge/SIDECAR-LIVE-s097.md).
- **`Medido (host)`**:
  - `--selftest` en `sidecar_sdk`, `rag_tools`, `rag_fusion_diag`, `rag_router`: `PASS`.
  - Suite de pruebas de host (`python tests/run.py`): **`99/99`** pruebas superadas.
- **`Pendiente`**:
  - Siguiente línea en catálogo según secuencia: P2-06 (Modo Sofá multiusuario) o P2-07 (Background Scheduler).
