# Mediciones de consola

## 2026-11-18 — baseline fijo, Garlic 1.23

**Medido en PS4: 150/150 peticiones sin errores**, 30 por escenario. Conteos de
tokens exactos por deltas de la API. Todas terminaron con `finish_reason=stop`.
Fuente: `2026-11-18-fixed-k2.json`; entorno y procedencia en
`2026-11-18-console.json`. Paquete y código instalados: PR-06, commit `611e8eb`,
K máximo fijo 2, theta 0.5, adaptación desactivada, sin LoRA.

| Escenario | Tokens/s, mediana cliente | Primer token, mediana | Drafts aceptados/propuestos |
|---|---:|---:|---:|
| Corto | 29.985 | 0.364 s | 600/660 (90.91%) |
| Contexto largo | 0.180 | 16.481 s | 60/60 (100%) |
| Repetitivo | 45.365 | 0.414 s | 3390/3420 (99.12%) |
| Impredecible | 27.870 | 0.378 s | 1110/1500 (74.00%) |
| Código | 27.680 | 0.508 s | 810/1200 (67.50%) |

Tokens/s cliente incluye prefill y comunicación. El contexto largo procesa
1,234 tokens de entrada y genera sólo tres: su 0.18 tokens/s no es la velocidad
del decode. Tampoco es una prueba al límite de 16K de contexto.

La aceptación se calculó como Σ`api_spec_kept`/Σ`spec_proposed` por escenario,
no como media de porcentajes. La API confirmó K solicitado siempre igual a 2;
K efectivo varió 0..2 por el comportamiento de la propuesta.

Una primera tentativa quedó esperando dentro del teclado modal de Garlic. Se
canceló, se cerró el modal mediante el mecanismo de pruebas de la app y se
reinició la tanda; esa espera no forma parte del reporte.

Este es un baseline preliminar, no un Gate A/B aprobado: faltan normal y
adaptativo, equivalencia distribucional y medición térmica. La seed repetida
sirve a la comparación de tiempos, no demuestra distribución. Hubo selftests
y compilación de pruebas host durante contexto largo: repetir con PC dedicada
para cerrar un Gate estricto. Los percentiles de stats_after son de la ventana
de sesión de 512 muestras; no son percentiles aislados de cada petición.

## Hallazgos observados

- La arena LoRA de 64 MiB no cabe en este perfil 9B con voz cargada; el log lo
  informa y no se pueden preparar adaptadores. El Gate PR-04 sigue abierto.
- Los registros largos de telemetría se truncaban a 420 bytes y podían incluir
  NUL: corregido en fuente mediante `log_line`, probado en host y compilado a
  ELF; todavía no instalado en la consola de esta medición.
- El cliente ahora conserva checkpoints atómicos, limita fallos consecutivos,
  permite configurar timeout y rechaza SSE truncado. El reporte fijo se generó
  con la versión anterior, cuyo SHA-256 consta en el archivo de entorno.
