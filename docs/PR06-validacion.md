# PR-06: operación y validación pendiente en PS4

El modo fijo sigue siendo predeterminado. Las mediciones1.23 y el Gate fallido
del perfil v1 están en `bench/README.md`; diagnóstico1.24 en `bench/same-launch.md`.
El PKG sin `--full` necesita modelos en /data: no conserva los modelos app0
al sustituir una instalación completa.

## Configuración

El archivo existente `/data/garlic_spec.txt` conserva `kmax theta`; K=0 desactiva
spec. Para experimentar con adaptación, añadir `/data/garlic_spec_adaptive.txt`
y reiniciar la app. Ausente o inválido: modo fijo con motivo en el log.
Todas las claves son obligatorias; no hay defaults de calibración.

Ejemplo **experimental, no calibrado**, útil para verificar transiciones:

```ini
k_min=1
k_start=2
k_max=3
window=16
dwell=32
warmup=8
low=0.3
high=0.8
improve=0.05
worsen=0.1
draft_ratio=1
```

`window` y `warmup`: 2..128; `dwell`: window..1000000; límites K: 1..3,
k_min <= k_start <= k_max. Aceptación: 0 <= low < high <= 1. Márgenes relativos
improve/worsen: estrictamente entre 0 y 1; draft_ratio: >0 y <=100.
Decimales sin exponentes, signos ni hexadecimal. Comentarios en líneas separadas
con `#`. LF, CRLF y última línea sin salto admitidos. Rechaza NUL, duplicados,
claves desconocidas, residuos y archivos >4096 bytes.

## Tres condiciones y benchmark

1. Normal: `garlic_spec.txt` con `0 0.5`.
2. Fijo: `2 0.5`, sin archivo adaptativo.
3. Adaptativo: `2 0.5`, archivo adaptativo válido.

Reiniciar la app al cambiar archivos. Las etiquetas del cliente sólo identifican
la condición: no cambian la configuración del motor.

```text
python pc/bench.py --base-url http://IP:8080 --runs 30 --label normal --out normal.json
python pc/bench.py --base-url http://IP:8080 --runs 30 --label fixed --out fixed.json
python pc/bench.py --base-url http://IP:8080 --runs 30 --label adaptive --out adaptive.json
```

Intercalar condiciones y controlar calentamiento/temperatura antes de concluir
rendimiento. Mismos prompts y temperaturas; el cliente ahora envía seed=1.
Benchmark exclusivo: otro cliente contamina los deltas. Incluir al menos las
cinco cargas predefinidas y condiciones de baja aceptación/contexto largo real.

Formato de reporte v2: `inter_event_p50/p95` son intervalos entre eventos SSE de
texto; sustituyen los antiguos `inter_token_*`, que atribuían mal granularidad.
Incluye offsets relativos al primer evento, texto, seed, deltas de contadores
y foto `stats_after`. Esta foto contiene totales de sesión y percentiles sobre
las últimas 512 muestras: no confundirlos con percentiles aislados del request.
La cuenta de tokens proviene de la API; sin ella sólo se cuentan eventos.

`api_token_gap_seconds` mide intervalos por ID de token emitido en el servidor
(también tokens sin pieza UTF-8 completa). Incluye CPU, envío y ráfagas de tokens
aceptados; no es latencia de llegada del cliente ni tiempo puro GPU. Está
acotado por la ventana de telemetría; medir la perturbación antes de comparar.
No se exporta una traza completa de timestamps GPU por token en este PR.

`spec_k_requested/effective` y `spec_draft_seconds/verify_seconds` se publican
por ciclo completado. Draft es coste de pared de su productor, con staging y
copias; verifier es el consumidor. Los totales `spec_gpu_*_ms` conservan su
semántica GPU de PR-05. El draft preparado y no consumido sigue en el coste
total del request, aunque no tenga una observación causal completada.

## Gates pendientes

La base matemática local puede comprobarse con el [oráculo offline](bench/sampling-oracle.md).
Su resultado no cierra el Gate de distribución GPU ni sustituye el protocolo estadístico.

- Mejora mediana >=5% en dos cargas; sin regresión >5% de p95 según backlog.
  Comparar también adaptativo contra fijo y decode normal en toda la matriz.
- K siempre acotado; permanencia, reversión y fallback visibles en métricas.
- Normal local incluye mantenimiento del head durante warmup: es estimación,
  no baseline de decode puro. El A/B con spec apagado es la evidencia decisiva.
- Equivalencia distribucional real: protocolo estadístico preregistrado antes
  del muestreo (tamaño/potencia, tolerancia, categorías y comparaciones).
  Sampler y regla GPU no fueron modificados, pero eso no sustituye este Gate.
- Resync después de fallback, cambio LoRA, modo voz, think y apagado manual;
  errores GPU abortan, sin repetir un bloque parcialmente confirmado.
- Auditoría contractual externa y auditoría acumulada de integración pendientes.

## Revisión suplementaria local

Seguimiento tras medición: el perfil v1 no supera el Gate. El diagnóstico1.24
descrito en `bench/same-launch.md` permite comparar fijo/adaptativo/normal en
un único arranque, sin cambiar sampling ni habilitar adaptación por defecto.
Es una herramienta de aislamiento del PR-06, no evidencia de mejora.

Un agente distinto al autor revisó los cambios. Dos P2 confirmados y corregidos:
apagado manual invalidando draft/head antes de reanudar, y aceptación alta que
impedía fallback pese a decode normal más barato. El segundo tiene regresión
determinista en `spec_control_test`. P3 confirmado: documentar costes causales
en OpenAPI; corregido. Esta revisión no sustituye el auditor externo acordado.
