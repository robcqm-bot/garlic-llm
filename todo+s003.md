# todo+s003.md — Documento de continuidad del proyecto Garlic LLM

**Sesión:** 2026-11-17 (s003, misma jornada que s001/s002) · **Estado:** Autoritativo
**Predecesor:** `todo+s002.md` (histórico; su §G queda sustituido por este documento)
**Copia de trabajo:** `D:\GarlicLLM\garlic-llm` (NTFS) · **Canónica:** USB `E:\GarlicLLM\garlic-llm` (origin, updateInstead)

## A. Visión general

Igual que s002 §A. Backlog v1.0 congelado (31 líneas). La secuencia de PRs avanza: PR-00 y PR-01 cerrados (s001/s002), **PR-02 (P0-03 Firewall Semántico) implementado y auditado en s003** — pendiente solo de merge definitivo al flujo normal.

## B. Decisiones técnicas nuevas (s003)

| # | Decisión | Motivo |
|---|---|---|
| B12 | Firewall = motor portable sin consumidor aún (`chat/firewall.h/.c`); ningún egress nuevo | El backlog coloca P0-03 antes de las capacidades que crearán egress; P2-03/P2-04 tendrán como criterio de aceptación que su egress pase por `fw_check` |
| B13 | Política fail-closed: sin archivo o con cualquier línea inválida → todo denegado; línea inválida rechaza la política entera | Regla del backlog: la autorización es determinista y externa al modelo; un archivo roto no abre huecos |
| B14 | Patrones: literal con un único `*` en cualquier campo (sin regex); capacidades de conjunto cerrado (`api`, `egress-lan`, `egress-wan`, `python-net`, `sidecar`, `tool:<nombre>`) | Determinista y auditable a simple vista |
| B15 | Audit log append-only JSONL (`fw_decision_json` devuelve la línea completa con `\n`), validado en tests con el parser JSON del propio proyecto (`json_parse`) | Mismo formato que `telemetry`; sin dependencia de validadores externos |
| B16 | `fw_redact(text, n, cap)`: la sustitución nunca desborda — una ocurrencia cuyo reemplazo no cabe se deja literal | Hallazgo P1-2 del auditor: la primitiva puede crecer el texto y necesita capacidad explícita |
| B17 | Métricas `fw_allowed`/`fw_denied` en `/v1/stats`: **aplazadas al primer consumidor real** de `fw_check` | Hallazgo P1-3: openapi documentaba claves que el código jamás emitiría (sin llamadores no hay métricas) |

## C. Completado en s003

1. **P3 de las auditorías de s002 cerrados:** normalización de nombres de métrica en `telemetry.c` (bug latente real: nombres largos creaban entradas duplicadas; commit `da3d167`), `api_spec_kept` exacto en `test_spec`, umbral de gaps documentado en `bench.py`.
2. **Diseño de PR-02 aprobado por el propietario** (`docs/design/P0-03-firewall-semantico.md`) e **implementado**:
   - `chat/firewall.h/.c`: `fw_load` (parser fail-closed, CRLF/ LF/ sin `\n` final, blancos finales consumidos, límites 64 reglas / 16 redact / 95 bytes por campo), `fw_check` (primera coincidencia, default-deny, cuota diaria por regla), `fw_redact(text, n, cap)` (literal, nunca desborda), `fw_decision_json` (JSONL completa con `\n`, reloj inyectable).
   - `chat/main.c`: `firewall` global + `fw_config()` al arranque (sin archivo o vacío = política vacía cargada, todo denegado).
   - `tests/firewall_test.c`: 67 checks (parsing válido/inválido ×14, CRLF/blancos/última línea, límites 64/16/95, decisiones y orden, cuota y su agotamiento, determinismo ×1000, redacción con `cap`, JSONL validado con `json_parse` — deny, allow y default-deny, comillas).
   - `tests/run.py`: firewall_test registrado → **4/4 PASS (85+118+21+67 = 291 checks)**.
   - `chat/assets/openapi.json`: descripción de `/v1/stats` sin las métricas aplazadas (B17).
3. **Auditoría cruzada del PR-02** (Flash, elección vigente del usuario): veredicto inicial FAIL en `firewall.c` — **3 P1, 3 P2, 6 P3, todos aplicados y verificados**:
   - P1-1 CRLF rechazaba políticas enteras (comparación contra `end` en vez de `lend`) → corregido + tests.
   - P1-2 `fw_redact` sin contrato de capacidad podía desbordar → parámetro `cap` + guardia + tests (límite exacto y salto seguro).
   - P1-3 openapi prometía métricas imposibles → línea revertida + diseño corregido (B17).
   - P2-1 cuota 0 contradictoria (cabecera vs parser) → cabecera corregida. P2-2 blanco tras cuota → cubierto por el fix de P1-1. P2-3 JSONL sin validación real → validación con `json_parse` + líneas allow/default-deny.
   - P3-1…P3-6: wildcards documentados en todos los campos, `\n` en el JSONL, caveat de pureza y firma real en el diseño, huecos de test cubiertos, archivo vacío distinguido en el log.
4. Build de consola verificado tras la integración (PKG generado en D:).

## D. Lecciones nuevas (s003)

- **Parser línea a línea: stripear `\r` para los tokens y comparar el residual contra el fin SIN stripear** es un patrón de bug recurrente (P1-1): unificar el fin de línea (`lend`) en todo el procesamiento.
- **Una API de redacción in situ que puede crecer el texto necesita `cap` explícito** en su firma (P1-2); documentarlo en la cabecera no basta si el contrato no lo impone.
- **No documentar en el contrato público (openapi) lo que el código no puede emitir todavía** — el contrato es deuda aunque diga "cuando los haya".
- El auditor trabaja sobre la copia correcta: declarar dónde está el working tree (D:) en el brief.
- Un test que pinza comportamiento cuanta dos veces mal (11 ≠ 10: contar los bytes del prefijo) — verificar los esperados con un harness antes de fijarlos.

## E. Estado por componente (s003)

| Ruta | Estado | Tests |
|---|---|---|
| `chat/firewall.h/.c` | **Verificado** (host) + compilado en el PKG | `tests/firewall_test.c` (67) |
| `chat/main.c` (`firewall`, `fw_config`) | **Compilado** (PKG) | — |
| `tests/firewall_test.c` | **Verificado** | 67 checks |
| `tests/run.py` | 4/4 PASS | — |
| `docs/design/P0-03-firewall-semantico.md` | Diseño realido con la implementación (4 correcciones del auditor) | — |
| `chat/assets/openapi.json` | Sin métricas aplazadas | JSON válido |
| `toolchain/` (D:) | zig 0.13.0 + OpenOrbis 0.5.4 | — |

## F. Pendiente (priorizado)

1. **PR-02 listo para cerrar**: queda sincronizado al USB (hecho al final de s003). El propietario decide si lo sube a GitHub.
2. **Baseline Medido** (propietario, hardware): `python pc/bench.py --base-url http://<ip-ps4>:8080 --runs 30 --out report.json`.
3. **PR-03/04 (P1-01 LoRA Hot-Swap)** — siguiente de la secuencia del backlog; diseño breve primero (mismo ciclo que PR-02).
4. **PR-05/06 (P1-02)** después. P2-03/P2-04 deberán consumir `fw_check` (criterio de aceptación).
5. CI: primera ejecución real del workflow al hacer push a GitHub.
6. Rotación de la clave OpenAI expuesta en el chat (propietario).

## G. Checklist del próximo sprint (s004)

0. Entorno: trabajar en `D:\GarlicLLM\garlic-llm`; cerrar con `git push origin main`.
1. `python tests/run.py` → 4/4 PASS (291 checks esperados).
2. PR-03 (P1-01 LoRA Hot-Swap): diseño breve (`docs/design/`) para aprobación → implementación → auditoría.
3. Si el propietario trajo el baseline: archivarlo como registro Medido.

## H. Prompt de continuidad (s004)

> Eres el ingeniero responsable de Garlic LLM. Lee `todo+s003.md` (autoritativo) y el backlog DOCX; `python tests/run.py` → 4/4 PASS (291 checks). Trabaja en D:\GarlicLLM\garlic-llm; sincroniza al USB con `git push origin main` al cerrar. PR-02 está cerrado; sigue con PR-03 (P1-01 LoRA Hot-Swap): diseño breve en docs/design/ para aprobación del propietario ANTES de implementar, luego código (núcleo portable + carcasa consola, headers autocontenidos, sin dependencias nuevas), auditoría cruzada (el modelo la elige el usuario), arreglos verificados uno a uno, commit y push. Nunca marques verificado lo no ejecutado; etiqueta toda cifra Medido/Calculado/Hipótesis/Objetivo/Gate.
