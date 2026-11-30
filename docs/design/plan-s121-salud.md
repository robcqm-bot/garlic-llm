# Plan s121+ — Salud del proyecto (adenda al backlog v1.1 → v1.2)

Autor: auditoría s120 (Claude Opus). Aprobado por el propietario: "arréglalo todo; bare metal después".
Fuera de alcance: bare metal (queda como P1-07 *propuesta*, sin ejecutar). Congelado: funciones nuevas P2/P3
hasta cerrar F0–F5.

## Reglas de ejecución (para el agente)

- Continuidad: `garlic-llm\todo+s120.md` y este plan. Un `todo+sNNN.md` por sesión, como siempre.
- Orquestación por costo (ver `..\CLAUDE.md`): Garlic worker → `rapido` (Haiku) → `implementador` (Sonnet) →
  sesión principal (Opus) solo para diseño, decisiones y revisión de diffs de riesgo.
- Toda cifra etiquetada Medido/Calculado/Hipótesis/Objetivo/Gate. Nunca marcar verificado lo no ejecutado.
- Commit por fase con `python tests/run.py` en verde antes de cada uno. CRLF preservado.
- Sin dependencias nuevas sin autorización. No tocar `secrets_local\` ni la keystore.
- **Gates del propietario** (detenerse y preguntar): lista de funciones a apagar (F1.2), cualquier cambio de
  formato en `/data`, cualquier push a un remoto que no sea suyo, instalación en consola si hay riesgo de perder
  datos de `/data`.

## F0 — Cierre de s120 (bloqueante)

1. `git apply --include=.github/* ..\s120-auditoria.patch`; `python tests/run.py` → todo PASS en Windows.
2. Commit (lista exacta en `todo+s120.md` §Commit) y push si el remoto es del propietario.
3. `python build_chat.py --upload` → PKG 1.76; verificar `remote_bytes` y sha256.
4. Instalar `garlic-chat-release-s006.apk` en el Pixel por adb inalámbrico ✅ (actualización in-place sobre
   s002, misma firma, `lastUpdateTime` Medido). Probar conexión (perfil Proxy TLS): pendiente.

**Aceptación**: commit en `main` ✅; CI de GitHub verde ✅ (run `46377916157`, success, ~2.5 min); PKG 1.76 en
`/data/pkg/` ✅ (sha256 verificado por FTP); garlic-chat s006 en el Pixel ✅; instalación del PKG en la consola
y prueba de conexión del Pixel contra 1.76: pendientes del propietario (ver `todo+s120.md` §Cierre).

## F1 — Recorte estructural

1. **Partir `chat/main.c` (260 KB)** en módulos por responsabilidad, sin cambiar comportamiento:
   arranque/ciclo principal, rutas API de control (`api_*_action`), UI de chat, voz, LoRA/expertos, RAG,
   subsistemas experimentales. Respetar la regla del proyecto: los `.inc` heredan identificadores del incluidor;
   headers autocontenidos. Objetivo: ningún archivo > 60 KB.
2. **Interruptores de compilación** `GARLIC_EXPERIMENTAL_*` para lo que no es núcleo. Primero inventario de uso
   real (log de la consola, `garlic-chat`, `pc/garlic_worker.py`) → **propuesta de lista al propietario (Gate)**.
   Candidatas a apagar por defecto: sofá, clúster, game-gen, gameplay, time-travel, WORM, moe, duplex.
   Núcleo que no se toca: chat, voz, Python, API de chat/stats/health/openapi, LoRA/expertos, RAG, worker.
3. Rutas apagadas responden `404` con el formato de error estándar; `openapi.json` se genera acorde.

**Aceptación**: build de consola idéntico en comportamiento para el núcleo (suite host verde + prueba en consola
de chat, voz, API, LoRA activate/deactivate, RAG query); tamaño del binario y RAM libre al arrancar Medidos
antes/después; ningún archivo de `chat/` > 60 KB salvo tablas generadas.

## F2 — Regresión automatizada en consola

`pc/console_regression.py` (stdlib, reutiliza `garlic_worker`/`bench.py`): instala o verifica versión vía API,
corre una batería fija de ~20 min — health, tokens/s decode y prefill (30 corridas), chat con/sin streaming,
cancelación, 503 por ocupado, LoRA activate/deactivate, RAG query, expertos reload, soak de 10 min — y produce
`build/regression-<version>/report.json` + veredicto PASS/FAIL contra umbrales guardados del baseline 1.75.

**Aceptación**: corre sin intervención con la consola encendida y la API activa; detecta una regresión
inducida (p. ej. API con clave incorrecta, LoRA inexistente) como FAIL; baseline 1.75 y 1.76 registrados.

## F3 — Ruta de modelo nuevo reproducible

Documento `docs/MODEL-PIPELINE.md` + script único que encadena descarga (hash fijo) → conversión
(`convert_qwen35_local.py`, `convert_9b_q4s.py`) → índices → kernels → paridad contra referencia
(`mtp_parity_eval`, `quant_error_eval`) → paquete. Versionar los hashes de entrada y salida.

**Aceptación**: reconstruir los assets actuales del 9B desde cero da sha256 idénticos a los publicados
(Medido); el documento basta para que otra instancia cambie de modelo sin leer sesiones previas.

## F4 — Recuperación

1. Watchdog en la app: si el motor no completa un paso en N s o el GPU queda `pending`, registrar, liberar y
   volver a estado usable sin reiniciar la consola cuando sea posible (Gate: no prometer lo que el hardware no
   permita; medir).
2. Rollback: `build_chat.py --upload` conserva el PKG anterior en `/data/pkg/previous/`.
3. `pc/backup_data.py`: respaldo por FTP de `/data` relevante (catálogo, LoRA, memoria, WORM, config, clave
   **sin imprimirla**) a una carpeta fechada fuera del repo; restauración inversa con verificación sha256.

**Aceptación**: respaldo+restauración verificados (Medido); rollback documentado y probado una vez.

## F5 — Continuidad canónica y limpieza

1. `STATE.md` único en la raíz de GarlicLLM: versión en consola, último commit, pendientes, reglas. Todos los
   agentes (Claude Code, Z Code, Codex, Antigravity) lo leen y actualizan. `CONTINUA_AQUI.md` → apunta a él.
2. `git mv todo+s*.md docs/sesiones/` (el último queda referenciado desde `STATE.md`).
3. Fuera del repo: borrar APKs s001–s005; comprimir `auditoria_*` en `archivo\auditorias-2026-11.zip`; borrar
   `build-tmp-s119\`. Listar antes de borrar; nada de `secrets_local` ni keystore.

**Aceptación**: raíz del repo legible; `STATE.md` correcto; espacio liberado Medido.

## Backlog v1.2 (adenda)

| ID | Prio | Línea |
|---|---|---|
| P0-04 | P0 | Salud estructural: partir main.c, interruptores experimentales (F1) |
| P0-05 | P0 | Regresión automatizada en consola (F2) |
| P1-07 | P1 | Bare metal: recuperar la VRAM reservada por el sistema — **solo prueba de concepto medida; posterior** |
| P1-08 | P1 | Ruta de modelo nuevo reproducible (F3) |
| P1-09 | P1 | Recuperación: watchdog, rollback, respaldo /data (F4) |
| P1-10 | P1 | Continuidad canónica entre agentes (F5) |

## Costo estimado (Calculado, API, precios 2026-11)

Supuestos: Opus 5.5 $4/$20, Sonnet 5.5 $2/$10, Haiku 5.5 $0.10/$0.50 por MTok entrada/salida; 85 % de la entrada
servida de caché (lectura $0.20 Opus, $0.10 Sonnet, $0.01 Haiku); volúmenes son Hipótesis por fase.

| Fase | Entrada | Salida | Costo escalera | Todo en Fable 5.2 |
|---|---|---|---|---|
| F0 | 2.0 M | 80 K | ~$1 | ~$6 |
| F1 | 13 M | 610 K | ~$12 | ~$42 |
| F2 | 6 M | 290 K | ~$5 | ~$20 |
| F3 | 4 M | 200 K | ~$4 | ~$13 |
| F4 | 4 M | 190 K | ~$4 | ~$13 |
| F5 | 1.5 M | 70 K | ~$0.5 | ~$5 |
| **Total** | **~30 M** | **~1.4 M** | **~$28** (sin caché: ~$80) | **~$99** |

Con suscripción (Pro/Max) no se paga por token: el mismo volumen consume límites de uso. Garlic worker reduce la
entrada en las fases con muchos logs (F2, F4) — registrar `total_cloud_tokens_offloaded`.

Plan vigente: Pro. No se paga por token; el volumen consume límite de 5 h y semanal. Ejecutar con Sonnet por
defecto, Opus solo en revisión/diseño; F1 en 2–3 ventanas. Bare metal (P1-07): evaluar subir a Max un mes al
iniciarlo (Fable incluido hasta 50 % del límite semanal); primero A0+A1 (~5 % del costo total) y decidir con la
medición de VRAM.
