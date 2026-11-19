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

## 2026-11-18 — normal contra fijo

Tras recuperar la consola de un apagado bloqueado, se confirmó el arranque
con K=0. **Normal: 150/150 peticiones sin errores**, 30 por escenario, sin ciclos
especulativos. Fuente: `2026-11-18-normal-k0.json`; procedencia y salvedades en
`2026-11-18-normal-console.json`. No se hicieron compilaciones ni selftests
durante esta tanda.

| Carga | Normal, tok/s cliente | Fijo K=2, tok/s cliente | Ganancia observada del fijo |
|---|---:|---:|---:|
| Corto | 19.820 | 29.985 | +51.29% |
| Repetitivo | 24.075 | 45.365 | +88.43% |
| Impredecible | 23.475 | 27.870 | +18.72% |
| Código | 19.875 | 27.680 | +39.27% |

Contexto largo genera sólo tres tokens. Comparar su espera inicial es más útil:
TTFT normal **15.854 s**, fijo **16.481 s**. No calcular porcentajes de throughput
con los valores 0.18/0.19 redondeados a dos decimales.

Los 60 pares con temperatura cero (contexto largo y repetitivo) dieron textos
idénticos. Es evidencia greedy para esas cargas, no equivalencia distribucional
general. Las condiciones fueron secuenciales, no intercaladas; no hay registro
térmico. Estas diferencias son preliminares y no cierran el Gate adaptativo.

El primer request normal partió de un contador cero omitido por la API: el
cliente antiguo lo marcó estimado aunque eventos, delta y contador final
coincidieron en **34 tokens**. Se conservó ese flag original en el reporte y se
registró la comprobación aparte. El cliente ya interpreta la omisión sólo en
BEFORE; AFTER debe acreditar el contador. Selftest cubre el caso de dos eventos
que representan tres tokens y evita fingir exactitud si AFTER carece del contador.

## Perfil adaptativo v1

Perfil experimental registrado antes de ejecutar en
`2026-11-18-adaptive-v1-config.txt`: K=1..3, inicio 2, ventana 4, permanencia 8,
warmup mínimo 2, umbrales 0.3/0.75, márgenes 5% y draft/verify <=0.5.
Se redujo el warmup respecto al ejemplo de operación para limitar su coste en
respuestas cortas. Son parámetros de prueba, no calibración cerrada.

Se confirmó el arranque adaptativo antes de medir. Fuentes:
`2026-11-18-adaptive-v1.json` y `2026-11-18-adaptive-v1-console.json`.
**150/150 peticiones sin errores de API; Gate de aceptación NO superado.**

| Carga | Fijo K=2, tok/s cliente | Adaptativo v1, tok/s cliente | Cambio observado |
|---|---:|---:|---:|
| Corto | 29.985 | 28.310 | -5.59% |
| Repetitivo | 45.365 | 46.055 | +1.52% |
| Impredecible | 27.870 | 24.620 | -11.66% |
| Código | 27.680 | 23.815 | -13.96% |

Son tasas de petición completa, con prefill: respuestas estocásticas de distinta
longitud impiden atribuir todo el cambio al decode. Como comprobación auxiliar,
la mediana aproximada de `api_tokens_per_second`, calculada por diferencias de
sumas de muestras redondeadas, fue fijo/adaptativo: corto 47.652/43.433;
repetitivo 51.227/52.146; impredecible 31.175/27.285; código 40.467/39.766.
No tratar estas reconstrucciones como muestras exactas del servidor.

El controlador sí operó: K solicitado 1..3, 106 aumentos, 66 reversiones,
56 reducciones y 28 fallbacks; estos últimos en 28/30 requests impredecibles.
No hubo ninguna mejora mediana >=5% sobre fijo en throughput cliente. El p95
cliente de intervalos entre eventos de la carga repetitiva pasó de 54.9 a
58.8 ms (+7.10%); son eventos SSE, no timestamps GPU por token.

En contexto largo, fijo/normal respondieron `100` (tres tokens), y el adaptativo
`30` (dos). No comparar 0.18/0.12 tok/s como si fuera una regresión de velocidad
con igual cantidad de salida. Repetitivo conservó el mismo texto en los 30 pares.

Se hizo un probe separado, fuera de las 150 mediciones, con `max_tokens=1`:
devolvió `3`, sin posibilidad de llamar a `engine_spec_step`/warmup. Evidencia en
`2026-11-18-prefill-one-token.json`. La diferencia ya existe en el prefill;
**su causa sigue sin confirmar**. La revisión de fuente encontró el mismo
camino de prefill para fijo K2 y adaptativo start2; el autotune por arranque
es una hipótesis, no una explicación demostrada. Antes de modificar sampling,
comparar modos dentro del mismo arranque y registrar el token/logits del prefill.

Se restauró la próxima apertura a fijo K2/theta0.5. El archivo experimental quedó
archivado en consola como `/data/garlic_spec_adaptive.v1-tested-20261118.txt`.
El proceso abierto mantiene adaptación hasta cerrar/abrir Garlic. El perfil v1
no se promueve a predeterminado; PR-06 permanece parcial.

## Diagnóstico1.24 dentro de un mismo arranque

### Calibración posterior de profundidades

Protocolo `depth-calibration-1.24.md`;126 peticiones adicionales sin errores,
resumen `2026-11-18-depth-calibration-1.24-summary.json`. HoldK1 pierde en todas
las cargas; holdK3 sólo gana2.42% en repetitivo. HoldK2 pierde16.40% en
impredecible, con fallback3/3. Con warmup8 baja a1/3 y pérdida4.71%; con margen
worsen0.99 baja a0/3 y pérdida3.64%. Los textos estocásticos difieren: no prueba
causa de la referencia ni coste aislado del fallback. Ningún perfil promovido.
FijoK2 restaurado, fixtures ausentes, health200.3 muestras por modo/carga;
bloques de perfiles secuenciales y sin térmica, sólo diagnóstico. Revisión
suplementaria independiente confirmó cálculos y límites; auditoría contractual
pendiente. No cambió el binario ni se necesita otra instalación.

### Primera comparación de modos

Tres reportes `2026-11-18-same-launch-*-1.24.json` y resumen
`2026-11-18-same-launch-1.24-summary.json`:54 peticiones, cero errores,
3 muestras por modo/carga y orden rotatorio, sin reiniciar Garlic.
Prefill9/9: token16/texto1. Greedy18/18: mismo texto entre modos y rondas
en contexto largo y repetitivo. Igualdad no equivale a corrección: el conteo
respondió100 cuando el texto contenía120 repeticiones. La causa de variación
entre arranques no queda demostrada; autotune sigue como hipótesis.

Adaptativo frente a fijo: corto~-4.83%, repetitivo~+1.84%, impredecible~-5.09%,
código~-0.35% (medianas cliente, muestras pequeñas). No alcanza mejora>=5%
en dos cargas ni cierra Gate. En repetitivo9aumentos/7reversiones; cero fallback
en esta muestra1.24, distinto del arranque previo. No comparar ventanas como
si fueran muestras independientes ni extrapolar estos números a térmica.
Contexto largo reporta TTFT, no usar3tokens para comparar decode.
Fixtures retiradas y configuración fija K2/theta0.5 más health200 verificados.

### Histórico de corrección de observabilidad

**Actualización:** la restauración fija ya está confirmada por log y health.
`2026-11-18-fixed-restored-prefill.json` contiene tres probes max_tokens1 del
fijo restaurado; todos devolvieron `3`. Por tanto, ese primer token también
aparece sin adaptación. El protocolo siguiente está en `same-launch.md`.

El log de cada request se emitía antes de añadir sus figuras spec y memoria LoRA
liberada, mezclando ventanas. Se movió la emisión después de esos registros y
antes del reset. Regresión host: 7/7 suites, 566 checks, y revisión independiente
suplementaria PASS; ELF recompilado. Fuente aún no desplegada: la consola y los
tres reportes anteriores corresponden a 1.23. La corrección cambia también el
momento del log respecto al envío de la respuesta; repetir futuras comparaciones
en la misma versión, sin atribuir ese cambio a velocidad GPU.
