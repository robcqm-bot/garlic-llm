# MTP 1.59 — recuperación de agrupación con aritmética de normal

Fecha local: 26 de noviembre de 2026. PR-70 local; continuación de s087.

## Cambio y contrato

1.58 consiguió paridad greedy en 16/16 entradas, pero consumió 16.1% más tiempo
que normal en aquel arranque. El candidato 1.59 agrupa de nuevo hasta cuatro
filas SWAR reutilizando kernels existentes, con la selección de waves/split de
normal para un token (`v[0]`). Mantiene los kernels compartidos de 1.58 para las
operaciones restantes y su separación de producto y suma residual. No cambia
shaders, pesos, corpus ni el prefill. El autotuning por cantidad permanece en la
ruta histórica de control.

`fixed_serial` conserva la verificación serial 1.58 en el mismo binario y arranque.
El recolector compara normal/fixed/fixed_serial con orden alternado por entrada,
parámetros idénticos, temp0/seed17/max512, sin LoRA. El plan se congeló antes del
primer ensayo GPU 1.59: paridad completa, tokens y borradores equivalentes,
productos/operadores canónicos exactos y al menos 5% menos tiempo total frente
a ambos controles, además de mediana de fixed/normal inferior a uno.

## Evidencia

Paquete 41,418,752 bytes, SHA-256
`48b245d0ac59305ebd24ceff7f1e9ac04b699bf6544312036a21abfe862395e6`.
Transferencia FTP y lectura completa verificadas. Instalación y apertura manuales
confirmadas por el propietario; API 1.59, Qwen3.5-9B, LoRA=None, idle antes del ensayo.

Corpus congelado: 646,807,552 bytes, SHA-256
`79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087`.
Los 16 archivos fuente conservan sus hashes. Todas las inferencias se ejecutan en
la GPU de PS4; el PC orquesta, compara bytes y calcula métricas, sin modelo alojado.

Sondeos: 18 combinaciones matriciales, cero diferencias canónicas; control
histórico 807137 discrepancias. Operadores canónicos cero discrepancias;
DeltaNet histórico 1038 salidas distintas en cada uno de los dos casos, sin
diferencia de estado. Conv y residual no presentan diferencias en este sondeo;
no se les atribuye causa demostrada.

Ensayo corto: dos entradas completas, 315 tokens por modo; respuestas idénticas.
Tiempo normal 36.079s, fixed 32.516s, fixed_serial 40.907s. Reducción de tiempo
9.88% frente a normal y 20.51% frente a serial. Resultado corto PASS; no sustituye
al gate completo ni constituye una evaluación de exactitud temática.

Gate completo PASS: 16/16 entradas completas con respuestas idénticas en los
 tres modos y 2656 tokens de salida por modo. Propuestos 2500, aceptados 1406;
los contadores del candidato y el control serial coinciden por entrada.
Tiempo total normal 247.954s, fixed 217.362s y serial
289.484s: 12.34% menos tiempo que normal y
24.91% menos que serial. La mediana de fixed/normal es
0.8136. Supera el umbral predeclarado del 5% frente a ambos controles.

Repetición final PASS: música y finanzas tienen tres ejecuciones por modo
(corto, entrada RAG del completo y repetición final) con mensajes, sampling,
respuestas, uso y borradores idénticos. Total 70 solicitudes GPU: 1 sondeo,
9 cortas, 51 del gate completo y 9 de repetición. Selector restaurado a ausencia
tras cada colección; postflight 1.59 idle/9B/LoRA=None y hash del corpus intacto.
Recibo estable: `docs/validation/native9b-mtp-s088.json`.
Artefactos locales: `build/hardware-s088/gpu-*159*`, `repeatability-159.json`,
`cross-launch-158-159.json`, `postflight.json`.

## Validación local y límites

Suite host 94/94, API independiente 1047 checks, parser 40 checks, captura de
comandos SWAR 33 checks, evaluador 21 tests, recolector 8 tests. Builds OpenOrbis
9B y 4B PASS. Engine C99 Wall/Wextra/Werror 9B/4B PASS con compatibilidad M_PI
explícita por dos usos FFT/ASR preexistentes; no se alteran esas rutas.

Los tiempos son de respuesta completa e incluyen prefill y sobrecarga del cliente;
no equivalen a throughput puro de decode ni significación estadística. Las ocho
preguntas de desarrollo, en condiciones base/RAG, sirven para paridad y rendimiento;
no son un conjunto reservado ni una medida poblacional de calidad.

Las 16 respuestas completas normales son distintas entre las colecciones 1.58 y 1.59, con mensajes
y sampling iguales. Es una observación entre versiones y arranques: no aísla su
causa. El autotuning permite variantes con tolerancia numérica y constituye una
hipótesis; no se declara causa probada. El control serial y normal en el mismo
arranque separan este problema de la comparación de rendimiento actual.
No se promete reproducibilidad entre arranques, muestreo estocástico, LoRAs o 4B.

## Cierre de sprint

Aprendizaje conservado: mantener la topología de reducción de normal permite
probar agrupación sin asumir igualdad por compartir precisión nominal. El gate
requiere respuestas completas, tokens y contadores de borradores equivalentes;
ninguna aceleración se acredita por truncamiento o cambio de contenido.
Se amplía el evaluador determinista existente; no hace falta una nueva skill.
Siguiente ajuste útil: registrar/contrastar la topología del autotuning entre
arranques y preparar evaluaciones reservadas por tarea según backlog v1.1,
sin ampliar corpus ni activar adaptadores para ocultar errores.
