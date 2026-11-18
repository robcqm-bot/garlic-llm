# todo+s005.md — Documento de continuidad del proyecto Garlic LLM

**Sesión:** 2026-11-17 (s005, misma jornada que s004) · **Estado:** Histórico; sucesor vigente: `todo+s006.md`
**Predecesor:** `todo+s004.md` (histórico; su §G/§H quedan sustituidos por este documento)
**Copia de trabajo:** `G:\Dev\Projects\GarlicLLM\garlic-llm` (G:, NTFS interno). **Sigue ADELANTE del USB
canónico** — ver §F.1 (ahora 9 commits: `5969ce7` → `9c89aeb`).

## A. Visión general

Backlog v1.0 congelado (31 líneas). PR-00 a PR-04 cerrados y auditados. **s005 implementó PR-05 completo
(P1-02 Adaptive Speculative Decoding, parte instrumentación)** con el ciclo completo: diseño aprobado,
implementación, auditoría externa (pasada directa), los 7 hallazgos verificados y corregidos, suite y ELF
verdes. El siguiente de la secuencia es **PR-06 (P1-02 parte 2: controlador adaptativo de K)**.

## B. Decisiones técnicas nuevas (s005)

| # | Decisión | Motivo |
|---|---|---|
| B26 | Push, no pull: los contadores del head llegan a `/v1/stats` vía `api_tel` al cierre del request, bajo `tel_lock` | Una sola superficie de observabilidad; el hilo del servidor jamás lee `g_spec` directo |
| B27 | El reset existente de `api_chat_end` ES el ciclo por request: la foto (`spec_figures`) se toma justo antes | Sin contadores nuevos ni doble contabilidad; la misma ventana sirve al log y al API |
| B28 | `SPEC_KMAX` y `SpecFigures` viven en `engine.h` (contrato); `spec_figures()` fotografía sin locks | El tope del draft es contrato (PR-06 lo hará configurable); por valor = captura del hilo dueño del motor |
| B29 | **Los per-ciclo son ANILLOS EN ORDEN DE EJECUCIÓN dentro del motor** (j y wall-ms, últimos `SPEC_FIG_RING`=512 ciclos, cronometrados en el TSC del motor, sólo ciclos completados) | Hallazgo P1 del auditor: reinsertar un histograma por buckets reordena la ventana del consumidor y distorsiona el p95 cuando el request la excede (caso numérico: 600 ciclos, 40 drafts tempranos → p95 0 o 1 según orden) |
| B30 | Los costes GPU viajan como **totales en ms enteros** (`spec_gpu_verify_ms`/`spec_gpu_draft_ms`): la media por ciclo es Σms/Σciclos sobre cualquier tramo | Hallazgo P1: publicar media-por-request como muestra única ponderaba un request de 1 ciclo igual a uno de 100 |
| B31 | `spec_kept` NO se emite: `api_spec_kept` ya cuenta lo mismo | Duplicado exacto; unificado a petición del auditor (P2) |
| B32 | `pc/bench.py` sin cambios: los deltas de `/v1/stats` por nombre ya traen los contadores nuevos | Un solo lugar que mantener |

## C. Completado en s005

1. **Diseño PR-05 aprobado** (`docs/design/P1-02-spec-instrumentacion.md`, D1-D7) — commit `08e7129` incluye el
   diseño; estado actualizado a aprobado/corregido.
2. **Implementación** (commit `08e7129`): `SpecFigures` + `spec_figures()`, `SPEC_KMAX` al contrato, histograma
   de j, push a `api_tel` al cierre, openapi en el mismo commit. Suite 442 checks.
3. **Auditoría externa** (pasada directa por el propietario): **2 P1 + 5 P2/P3, todos verificados contra el
   código, todos reales, todos corregidos** (commit `9c89aeb`):
   - P1 orden de los ciclos en la ventana (B29: anillos en orden de ejecución + `test_spec_windows` con el caso
     numérico del auditor: mismo multiset, dos órdenes, p95 0 → p95 1).
   - P1 ponderación de costes GPU (B30: totales ms como contadores).
   - P2 `spec_kept` contradictorio → `api_spec_kept` (B31).
   - P2 criterio "sin spec no emite" era débil → el criterio es **contadores y muestras IGUALES** (test con
     snapshot spec → sin spec → spec).
   - P2 el timing lateral cronometraba pasos de fallback no especulativos → eliminado; la duración por ciclo la
     mide el motor (sólo ciclos completados; error/fallback no registran).
   - P2 ventana de 512 mezcla condiciones → anotado en el criterio Gate y en `checklist_hardware.md`.
   - P3 doble descripción de la reserva → una sola (anillo por ciclo).
   - **Corrección honesta**: el arreglo de la primera llave de s004 había sido a medias y esta pasada lo confirmó
     (quedó corregido y el diseño de PR-05 lo documenta).
4. **Suite 5/5 PASS (450 checks**; api_run_test 118 → 133) · `ps4ai.elf` recompilado (22:52) ·
   `bench.py --selftest PASS` · openapi con el set final de métricas en el mismo commit.
5. Kit de auditoría de integración preparado (`G:\Dev\Projects\GarlicLLM\auditoria_integracion\`) — pendiente de
   correr cuando vuelva la cuota de API o antes del despliegue (§F.4).

## D. Lecciones nuevas (s005)

- **Cuando una métrica se agregará en una ventana limitada, el ORDEN de inserción es parte del contrato.**
  Un histograma agrupado pierde el orden; la corrección (anillo por ciclo dentro de quien tiene el reloj) es
  más simple que cualquier esquema de pesos, y la prueba del caso numérico del auditor la pina para siempre.
- **Las medias por request no son medias por ciclo**: si el consumidor va a dividir Σ/Σ, viajan los totales
  (en unidades enteras si el canal no lleva decimales), no las medias precalculadas.
- **El criterio correcto de "no emite" es invariante de contadores/muestras, no ausencia de claves** — las
  claves persisten de requests anteriores y la ausencia sólo se ve en una sesión limpia.
- La auditoría puede caer sobre el DISEÑO aprobado (no sólo el código): el diseño se corrige en el mismo PR y
  la corrección queda registrada en su §7, con el caso numérico del auditor convertido en test.
- `build_chat.py` en esta máquina compila el ELF pero el paso final del PKG sigue fallando por falta de dotnet
  (esperado; anotado desde s004).

## E. Estado por componente (s005)

| Ruta | Estado | Tests |
|---|---|---|
| `chat/engine.h` (SPEC_KMAX, SpecFigures, spec_figures) | **Compilado** (ELF) + contrato probado vía mock | `tests/api_run_test.c` (133) |
| `chat/engine_spec.inc` (anillos j/wall-ms, reset, spec_figures) | **Compilado** (ELF) | los números reales: Gate hardware |
| `chat/api_run.inc` (timing retirado, emisión de figuras) | **Verificado** (host, vía mock) | idem |
| `chat/assets/openapi.json` (descripción de /v1/stats con el set final) | Emite lo que documenta | JSON válido |
| `pc/bench.py` | sin cambios; `--selftest PASS` | — |
| Suite completa | **5/5 PASS (450 checks)** | — |
| `auditoria_integracion/` + `auditoria_pr05/` (fuera del repo) | Paquetes listos; la integración pendiente de correr | — |

## F. Pendiente (priorizado)

1. **SINCRONIZAR AL CANÓNICO**: G: quedó 9 commits adelante del USB (E:\ de la otra máquina). Propietario.
2. **PKG + eboot al día** (máquina con dotnet): `python build_chat.py` completo.
3. **Gates de hardware acumulados** (propietario, con `checklist_hardware.md` y bench):
   - PR-04: 100 ciclos reales, coherencia con adaptador, tok/s ± LoRA (≤10 %), arena_high_water plano.
   - PR-05: acceptance rate, costes GPU por ciclo y latencia por bloque **Medidos** con mtp.idx presente vs
     ausente; contrastar `api_spec_kept` con `Σ spec_accepted_prefix` (la identidad que el auditor dejó
     unconfirmed) — cortando por generación o por error.
   - Auditoría de integración (`auditoria_integracion/`): correrla cuando la cuota de API vuelva o con paquetes
     directos, antes del primer despliegue real.
4. **PR-06 (P1-02 parte 2: controlador adaptativo de K)** — diseño breve primero para aprobación. Ya tiene su
   entrada de datos servida: la distribución de prefijos en orden de ejecución y los costes por ciclo.
5. **Rotar la clave OpenAI** (agotada y expuesta).
6. CI: primera ejecución real al hacer push a GitHub.

## G. Checklist del próximo sprint (s006)

0. Entorno: `G:\Dev\Projects\GarlicLLM\garlic-llm` (o la copia canónica tras sincronizar). Verificar
   `git log --oneline -2` → `9c89aeb` o posterior.
1. `python tests/run.py` → 5/5 PASS (450 checks esperados); `python pc/import_lora.py --selftest` → PASS;
   `python pc/bench.py --selftest` → PASS.
2. PR-06 (P1-02, controlador): diseño breve en `docs/design/` para aprobación ANTES de implementar. Entradas:
   `SpecFigures` (§B28/B29), umbrales a calibrar con bench (no constantes universales), K_min/K_max
   configurables, histéresis, cambio de K sólo entre bloques, fallback limpio. Auditoría cruzada al cierre
   (API si hay cuota; si no, paquetes directos como en s004/s005).
3. Si el propietario trajo evidencia de hardware: archivarla Medido y cerrar los Gates que dependan de ella.

## H. Prompt de continuidad (s006)

> Eres el ingeniero responsable de Garlic LLM. Lee `todo+s005.md` (autoritativo) y el backlog DOCX;
> `python tests/run.py` → 5/5 PASS (450 checks). PR-05 está cerrado y auditado (Gates de hardware anotados en
> §F.3). Sigue con **PR-06 (P1-02, controlador adaptativo de K)**: diseño breve en docs/design/ para aprobación
> del propietario ANTES de implementar — el controlador consume SpecFigures (D4 de PR-05), no puede alterar la
> regla de aceptación, actualiza K sólo entre bloques, con K_min/K_max e histéresis, y su objetivo es no ser
> más lento que el spec fijo de referencia. Luego código (núcleo portable testeable + carcasa consola, sin
> dependencias nuevas), auditoría cruzada (API si hay cuota; si no, paquetes directos), arreglos verificados
> uno a uno, commit local. Nunca marques verificado lo no ejecutado; toda cifra etiquetada
> Medido/Calculado/Hipótesis/Objetivo/Gate. Sincroniza a la copia canónica al cerrar.

## I. Registro de uso de la clave de auditoría

- s001-s003: ~66,625 tokens (detalle en s003).
- s004: **0 tokens** — cuota agotada (429, ventana ~119 h); auditoría de PR-04 e integración pasadas directas.
- s005 (2026-11-17): **0 tokens** — auditoría de PR-05 (ronda única) pasada directa por el propietario desde
  `auditoria_pr05/paquete_pr05.md`.
