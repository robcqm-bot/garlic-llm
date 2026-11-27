# Paridad C/Python de Firewall, Puente Sidecar Completo y Enrutamiento (`s096`)

Fecha local: 27 de noviembre de 2026 (`PR-78`, continuación de `s095`/`ec9af37`, prioridades `P2-04`, `P0-03`, `P2-01`).
Recibo verificable: [sidecar-firewall-parity-s096.json](../validation/sidecar-firewall-parity-s096.json).

## 1. Paridad completa con `chat/firewall.h` y `chat/sidecar.c`

- **`FirewallPolicy` en [rag_tools.py](../../pc/rag_tools.py)**:
  - Acepta directivas `redact <literal>` (rechazando comodines `*` dentro del literal) e integra los literales en `FirewallToolRuntime`.
  - Soporta un comodín `*` en cualquier posición del campo (`prefix*suffix`) y rechaza políticas con más de un `*` por campo, coincidiendo con [firewall.h](../../chat/firewall.h).
- **`SidecarToolBridge` en [sidecar_sdk.py](../../pc/sidecar_sdk.py)**:
  - Cubre las 5 operaciones IPC (`ping`, `capabilities`, `completion`, `memory_query`, `event_emit`) más `reload`.
  - Aplica en host los mismos límites que [sidecar.c](../../chat/sidecar.c): cuota por petición `max_tokens_per_req` (`SidecarQuotaError`), tasa deslizante de 60 s `max_reqs_per_min` (`SidecarRateError`), redacción de secretos previa al envío, y compatibilidad directa con reglas de consola C (`allow <principal> sidecar <app_id>`).

## 2. Ajuste del router y verificación (`Medido (host)`)

- En [rag_router.py](../../pc/rag_router.py), se añadió el patrón inverso de telemetría (sustantivo métrico antes de `PS4`/`consola`) y el umbral de ambigüedad secundaria (`ranked[1] >= 4` y `>= 50%` del dominio principal).
- **`Medido (host)`**:
  - `--selftest` en `rag_tools`, `rag_router` y `rag_fusion_diag`: **PASS**.
  - Replays post-hoc del router (separados de las mediciones originales congeladas `47/48` en `s091` y `21/24` en `s095`): **`48/48`** en `s091` y **`24/24`** en `s095` (`0` permisos concedidos, `0` falsos positivos RAG).
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s096/host-suite`): **`99/99`** pruebas superadas ([host-final.log](../../build/hardware-s096/host-final.log)), incluyendo las nuevas pruebas de paridad Sidecar/Firewall en [sidecar_sdk_test.py](../../tests/sidecar_sdk_test.py), [rag_tools_test.py](../../tests/rag_tools_test.py) y [rag_router_test.py](../../tests/rag_router_test.py).
- **`Pendiente (PS4 live hardware)`**:
  - Prueba viva de extremo a extremo contra `/v1/sidecar` y `/v1/sidecar/reload` en la consola real (`WinError 10061` desde `s095`).
