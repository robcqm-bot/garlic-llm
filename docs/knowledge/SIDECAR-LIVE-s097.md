# Validación Viva en PS4 de Sidecar IPC y Recarga en Caliente (`s097`)

Fecha local: 27 de noviembre de 2026 (`PR-79`, continuación de `s096`/`c4a1e2b`, prioridades `P2-04`, `P2-05`, `P0-03`).
Recibo verificable: [sidecar-live-ps4-s097.json](../validation/sidecar-live-ps4-s097.json).

## 1. Evidencia en Hardware Real (`Medido (PS4 Live Hardware)`)

- **Objetivo**: Conexión a la consola PlayStation 4 en `192.168.137.2` ejecutando GarlicLLM con `Qwen3.5-9B`.
- **Autenticación HTTP**:
  - Solicitudes no autenticadas rechazadas con **`HTTP 401 Unauthorized`** (`Missing or wrong API key`).
  - Clave API autorizada validada desde `/data/garlic_api_key.txt`.
- **Carga y Recarga en Caliente de Políticas**:
  - Despliegue seguro vía FTP (puerto 2121 GoldHEN) de políticas en `/data/garlic_firewall.txt` (`allow live_sdk_principal sidecar live_sdk_app` + `redact SECRET_FOR_SDK`) y clientes en `/data/garlic_sidecar_clients.txt`.
  - Invocación de `POST /v1/sidecar/reload`: respuesta exitosa **`HTTP 200`** con `{"ok":true,"fw_rules":1,"fw_redact":1,"clients":1,"rejected":0}`.
- **Operaciones IPC Sidecar Ejecutadas**:
  - `ping`: **`HTTP 200`** `{"ok":true,"op":"ping","version":1}`.
  - `capabilities`: **`HTTP 200`** `{"ok":true,"op":"capabilities","version":1,"ops":["ping","capabilities","memory-query"],"gpu_queue_isolated":true}`.
  - `memory-query`: **`HTTP 200`** `{"ok":true,"op":"memory-query","version":1,"direct_total_bytes":4831838208,"flex_available_bytes":30408704,"direct_ok":true,"flex_ok":true}`.
- **Controles Negativos de Seguridad**:
  - Aplicación no registrada (`rogue_app`): rechazada con **`HTTP 401`** (`Invalid sidecar app credentials`).
  - Token erróneo para app registrada: rechazado con **`HTTP 401`**.
  - Principal no autorizado: bloqueado con **`SidecarDeniedError`** / **`HTTP 403`**.
- **Limpieza**: Archivos de prueba removidos de `/data` y recarga en caliente ejecutada, retornando `clients: 0` y `fw_rules: 0` (fail-closed restaurado).

## 2. Validación en Host (`Medido (host)`)

- Incorporado método determinista `--selftest` en [pc/sidecar_sdk.py](../../pc/sidecar_sdk.py) cubriendo validaciones de parámetros, despacho a través de puente con redacción automática `<redacted>` y bloqueo por denegación del firewall.
- Ampliada suite unitaria en [tests/sidecar_sdk_test.py](../../tests/sidecar_sdk_test.py) (7/7 pruebas superadas).
- Suite completa host (`python tests/run.py`): **`99/99`** pruebas superadas.
