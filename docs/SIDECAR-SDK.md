# Sidecar Modding API & Python SDK (`P2-04` / `P2-05`)

> **Alcance verificado:** El runtime IPC en C (`chat/sidecar.h`, `chat/sidecar.c`) y el cliente SDK en Python (`pc/sidecar_sdk.py`) están verificados en host mediante pruebas unitarias (`tests/sidecar_test.c`) y servidor HTTP mock (`tests/sidecar_sdk_test.py`). El cableado en vivo del endpoint HTTP `/v1/sidecar` en consola PS4 permanece pendiente de integración y Gates de hardware.

## Contrato C v1 (`SIDECAR_API_VERSION = 1`)

- **Sin asignación dinámica (`malloc`)**: hasta `SIDECAR_MAX_CLIENTS = 16` clientes registrados, `SIDECAR_MAX_PAYLOAD = 2048` bytes de entrada y `SIDECAR_MAX_REPLY = 2048` bytes de respuesta.
- **Autenticación y revocación**:
  - `app_id` validado (`1..47` bytes `[a-zA-Z0-9._:@-]`, sin `..`).
  - `token` (`16..63` bytes ASCII imprimibles sin espacios) comparado en tiempo constante (`ct_token_eq`) y borrado en RAM con `memset` al llamar `sidecar_revoke_client`.
- **Compuerta de seguridad determinista**:
  - Máscara de operaciones permitidas (`allowed_ops_mask` para `SCAR_OP_PING`, `CAPABILITIES`, `COMPLETION`, `MEMORY_QUERY`, `EVENT_EMIT`).
  - Consulta obligatoria a `Fw` (`fw_check(fw, principal, "sidecar", app_id)`) con auditoría JSONL en toda decisión `allow`/`deny`.
  - Cuota `max_tokens_per_req`, tasa por ventana de 60 s (`max_reqs_per_min`), reloj monotónico y redacción fail-closed bidireccional (`fw_redact_ex` → `SCAR_ERR_REDACT_OVERFLOW`).

Ejemplo mínimo de política de firewall:

```text
allow alice sidecar mod_a
deny bob sidecar *
redact SECRET123
```

## SDK Python (`pc/sidecar_sdk.py`)

```python
from pc.sidecar_sdk import SidecarClient

client = SidecarClient("http://192.168.137.2:8080", "mod_a", token)
print(client.ping())
caps = client.capabilities()
mem = client.memory_query("estado")   # la consola despacha ping, capabilities y memory-query
```

- **Seguridad por defecto**: solo permite direcciones loopback/LAN (`allow_remote=False`), nunca expone el token en `__repr__`, `__str__` ni excepciones (`<redacted>`).
- **Operaciones que despacha la consola hoy**: `ping`, `capabilities` y `memory-query` (`chat/sidecar_api.inc`, `sidecar_dispatch`; `capabilities` las lista en `ops`). `completion` y `event_emit` existen en el SDK y en el protocolo, pero la consola las rechaza con `403` (`SidecarDeniedError`) aunque el cliente tenga el permiso: no tienen despachador.
- **Reintentos seguros**: únicamente en operaciones idempotentes (`ping`, `capabilities`); nunca reintenta `completion`, `memory_query` ni `event_emit`.
- **Excepciones tipadas**: `SidecarAuthError` (`401`), `SidecarDeniedError` (`403`), `SidecarQuotaError` (`402`/`413`), `SidecarRateError` (`429`), `SidecarVersionError` (`426`), `SidecarError`.
