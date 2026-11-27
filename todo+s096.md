# Continuidad `s096` — Paridad C/Python de Firewall, Puente Sidecar Completo y Router (`PR-78`)

- **Predecesor**: `s095` / commit `ec9af37` (`PR-77`).
- **Alcance ejecutado (`P2-04 / P0-03 / P2-01`)**:
  1. [pc/rag_tools.py](pc/rag_tools.py): directivas `redact <literal>`, comodín único `*` en cualquier posición y propagación automática de `policy.redact_patterns`.
  2. [pc/sidecar_sdk.py](pc/sidecar_sdk.py): puente completo (`ping`, `capabilities`, `completion`, `memory_query`, `event_emit`, `reload`), cuota por petición, ventana deslizante de 60 s y compatibilidad con reglas C `allow <principal> sidecar <app_id>`.
  3. [pc/rag_router.py](pc/rag_router.py): patrón inverso de telemetría y ambigüedad secundaria `>= 4` (`>= 50%` del primero).
  4. Pruebas ampliadas en [tests/sidecar_sdk_test.py](tests/sidecar_sdk_test.py), [tests/rag_tools_test.py](tests/rag_tools_test.py) y [tests/rag_router_test.py](tests/rag_router_test.py).

## Evidencia separada

- **`Medido (host)`**:
  - `--selftest` en `rag_tools`, `rag_fusion_diag`, `rag_router`: `PASS`.
  - Replays post-hoc del router: `s091` **`48/48`**, `s095` **`24/24`** (`0` regresiones, `0` permisos, `0` falsos positivos RAG).
  - Suite completa host (`python tests/run.py --build-dir build/hardware-s096/host-suite`): **`99/99`** pruebas superadas ([build/hardware-s096/host-final.log](build/hardware-s096/host-final.log)).
- **`Pendiente (PS4 live hardware)`**:
  - Verificación viva contra `/v1/sidecar` y `/v1/sidecar/reload` con `/data/garlic_firewall.txt` y `/data/garlic_sidecar_clients.txt` al arrancar la consola.
