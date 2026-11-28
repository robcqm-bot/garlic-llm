# PR-02 — Firewall Semántico (P0-03): diseño para aprobación

Estado: **propuesta, pendiente de aprobación del propietario** · 2026-11-17 · Basado en el backlog v1.0 (P0-03, PR-02) y la auditoría del entorno actual.

## 1. El problema que resuelve

Garlic hoy **no hace ninguna conexión saliente**: la API solo escucha en la LAN, y el MicroPython embebido no tiene módulos de red (verificado: `chat/assets/py/` y `chat/py/mp/extmod/` sin sockets). Pero el backlog coloca P0-03 **antes** de las capacidades que crearán egress (P2-03 herramientas, P2-04 Sidecar, P2-07 scheduler): la decisión del backlog es construir primero el **punto único de autorización determinista**, para que ninguna función futura pueda emitir datos sin pasar por él.

Reglas del backlog que este diseño materializa:
- La decisión de autorización es **determinista y externa al modelo**; el LLM puede sugerir, nunca autorizar.
- Tool Calling ≠ permiso de ejecución: identidad, alcance, argumentos, **cuota** y política se verifican en runtime.
- Egress (glosario): tráfico o datos que **salen** del dispositivo o de la LAN.

## 2. Alcance de PR-02

**Construye el motor** (portable, testeado en host, patrón `api_proto.c`/`telemetry.c`) y su **registro de auditoría**. **No integra todavía ninguna capacidad de red** — no existe — y no añade ninguna. Los PRs de P2-03/P2-04 tendrán como criterio de aceptación que todo su egress pase por `fw_check`.

### Archivos
| Archivo | Contenido |
|---|---|
| `chat/firewall.h/.c` | Motor: carga de política, decisión, cuota, redacción, línea de auditoría |
| `tests/firewall_test.c` | Tests de host (parsing, orden, wildcards, default-deny, cuota, redacción, JSONL) |
| `chat/main.c` | Carga de `/data/garlic_firewall.txt` al arranque (si existe; sin archivo o vacío = todo denegado). Las métricas `fw_allowed`/`fw_denied` en `/v1/stats` llegan con el primer consumidor real de `fw_check` (P2-03/P2-04), no en este PR |
| `chat/assets/openapi.json` | Métricas nuevas documentadas |

## 3. Política: `/data/garlic_firewall.txt`

Texto plano, editado por el usuario en la consola. Si el archivo no existe → **todo denegado** (fail-closed, y una línea en el log lo dice). Si una línea es inválida → se rechaza la política **entera** (no en silencio la línea).

```
# firewall de Garlic: primera regla que coincida gana; lo no permitido está denegado
# permitir:  allow <usuario|*> <capacidad> <patrón> [cuota/día]
# denegar:   deny  <usuario|*> <capacidad> <patrón>
# redacción: redact <patrón literal>
allow *                          egress-lan   *
deny  *                          egress-wan   *
allow alexa                      tool:volume  *
allow *                          tool:volume  *            50
redact 192.168.1.5
```

- **Capacidades v1 (conjunto cerrado):** `api` (la API OpenAI local), `egress-lan`, `egress-wan`, `tool:<nombre>`, `sidecar`, `python-net`. Una capacidad desconocida en el archivo → política rechazada.
- **Usuarios:** hoy Garlic es mono-usuario (P2-06 traerá identidad por mando); `*` cubre al usuario actual. El campo existe desde v1 para no cambiar el formato luego.
- **Patrones:** literal con un único comodín `*` (sin regex: determinista, auditable a simple vista).
- **Cuota:** opcional por regla allow (veces/día); contador en memoria de la sesión (se reinicia al reiniciar la app — documentado; persistencia queda para v2 si el uso la pide).

## 4. API del motor (contrato)

```c
typedef struct { int allow; int rule; char reason[80]; } FwDecision;   // rule: nº de línea, -1 default-deny

int        fw_load(Fw* fw, const char* text);            // 0 = política válida; <0 = inválida (fw->error)
FwDecision fw_check(Fw* fw, const char* user, const char* capability, const char* target);
size_t     fw_redact(const Fw* fw, char* text, size_t n); // quita los patrones `redact` de text (in situ)
void       fw_decision_json(Sb* out, const Fw* fw, const FwDecision*, const char* user,
                            const char* capability, const char* target);
                                                          // una línea JSONL completa (con 
) para el audit log
```

- `fw_check` es **determinista**: mismas entradas → misma salida (test de 1000 llamadas), con la excepción declarada de los contadores de cuota — la misma llamada tras los mismos gastos da la misma decisión. Cero dependencias del modelo o de la UI.
- Flujo obligatorio del llamador (se documentará en `firewall.h`): `fw_check` → si allow, `fw_redact` sobre lo que vaya a salir → `fw_decision_json` al audit log → métrica `fw_allowed`/`fw_denied`.
- **Audit log:** `/data/garlic_audit.txt`, append-only, una línea JSONL completa (con `
`) por decisión (`{"ts":…,"allow":…,"rule":…,"user":…,"capability":…,"target":…,"reason":…}` — el mismo formato JSONL de `telemetry`), validada en los tests con el parser JSON del propio proyecto. Nunca se reescribe ni se rota desde el código.

## 5. Redacción (v1, honesta)

Patrones literales de la política (`redact <texto>`) que se sustituyen por `[redacted]` antes de cualquier egress. Sin ML ni detección de PII genérica — v1 cubre lo determinista (direcciones de la consola, claves, nombres). La redacción semántica compleja queda fuera de este PR y del backlog actual.

## 6. Lo que NO hace este PR

- No crea ninguna conexión saliente ni módulo de red nuevo.
- No expone el firewall en la API REST (solo sus métricas en `/v1/stats`).
- No persiste cuotas ni decide nada en base al LLM.
- No toca la UX de la consola (la política se edita en el archivo, como la clave de API).

## 7. Criterios de aceptación

1. Default-deny verificado por test (sin archivo, sin regla → deny con reason).
2. Determinismo: 1000 `fw_check` con las mismas entradas → misma decisión (test).
3. Política con cualquier línea inválida → rechazada entera (test con 6 variantes).
4. Cuota agotada → deny con reason distinto del deny por regla (test).
5. Redacción quita todos los patrones, incluidos solapados (test).
6. JSONL de auditoría válido, una línea por decisión, allow y deny (test + validación JSON).
7. `python tests/run.py` 4/4 PASS (se añade firewall_test a la tabla de `run.py`).
8. `python build_chat.py` sigue en verde (integración en main.c compila).
9. El LLM no aparece en ninguna ruta de decisión (revisión estructural, no solo de intención).
