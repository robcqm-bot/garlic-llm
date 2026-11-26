# Paridad greedy corregida y validada en GPU1.58

26 de noviembre de2026. Corpus congelado. Predecesor:s086/dbef943.

## Medido en PS4/API1.57

Identidad9B y LoRA=None comprobadas. Se ejecutó1solicitud `fixed_probe`, seguida
de51solicitudes normal/fixed/fixed_legacy sobre16entradas congeladas y control de
primer token. Ambos recolectores terminaron y restauraron el selector original.

El sondeo usa6geometrías reales, cada una con2,3y4filas:18combinaciones,
2,732,544valores por ruta. Legacy difiere en1,541,906valores, máximo absoluto
1.90734863e-6. El producto canónico tiene **cero diferencias de bits**.
Estos son errores numéricos de vectores, no porcentaje de respuestas correctas.

Sin embargo, solo **2/16respuestas completas** coinciden entre normal y fixed;
el control de primer token coincide. MTP propuso2448borradores y aceptó1426:
no se simuló igualdad desactivando la especulación. El gate devuelve
`NOT_VALIDATED`. Igualar los productos no bastó para igualar el modelo completo.
No convertir estas pruebas de paridad en una nueva nota de exactitud RAG.

En los dos casos con texto idéntico, el tiempo total de respuesta fixed/normal fue
14.782/11.812s y14.625/12.516s. El candidato1.57 pierde rendimiento en esos casos;
no generalizar un porcentaje con el resto de respuestas de longitud distinta.

También se verificaron localmente32768filas de la tabla de embeddings MTP contra
las filas correspondientes del modelo:0diferencias. No hay escalas fp16 subnormales
en las248320filas del embedding principal. Esto descarta esas dos hipótesis en
los archivos locales; no es una comparación de embeddings ejecutados en GPU.

Datos: build/hardware-s086/gpu-probe-157.jsonl, gpu-paired-157/,
gpu-evaluation-157.json y embedding-check.json. El1.57 no queda aprobado.

## Candidato1.58: hacer común la aritmética restante

Normal y target utilizaban kernels compilados distintos para convolución,
DeltaNet, normalización, SiLU y sigmoid, además de sumar el residual en puntos
distintos. Bajo compilación fast-math, equivalencia algebraica no prueba igualdad
de bits. Todavía no se atribuye el fallo a un único kernel.

Con el head residente, normal ahora usa los mismos kernels por filas que el
target, con una fila. La convolución comparte forward/commit y un contador GPU
constante1; DeltaNet comparte el mismo kernel para salida y estado. Normalización,
SiLU y sigmoid también comparten código compilado. El target hace producto y suma
residual separados como normal. Matrices siguen con la reducción single-row.
Sin head residente se conserva la ruta original; unload borra el marcador antes
de que voz reutilice sus buffers. La ruta4B permanece sin head compartido.

`normal_legacy` conserva el normal previo y `fixed_157` el target de1.57, además
de `fixed_legacy`. Estos controles permiten separar los cambios dentro del mismo
arranque. No afirmar que normal1.58 conservará cada bit/respuesta de normal1.57.

El sondeo `fixed_probe` añade un reporte por operación:
`/data/garlic_mtp_ops_probe.jsonl`. Compara convolución y DeltaNet, tanto salida
como estado confirmado, desde el mismo estado sintético no nulo; también compara
producto/suma separados frente a acumulación. Las comparaciones compartidas usan
una y tres filas. Solo toca estado de una capa tras reset y lo pone de nuevo a
cero antes del prefill. Los valores sintéticos nunca entran al corpus ni a notas
de calidad del modelo. El evaluador1.58 exige ambos sondeos, casos congelados,
respuestas completas e igualdad exacta con especulación activa.

## Medido en PS4/API1.58

Los sondeos matriciales canónicos mantienen0diferencias de bits. El control antiguo
produce608148diferencias en este arranque. El sondeo por operación muestra:

| Operación | Referencia antigua frente a target | Kernels compartidos |
|---|---|---|
| Convolución, salida/estado | 0diferencias en el sondeo | 0 |
| DeltaNet, salida | 1038/4096valores distintos, máximo1.1920929e-7 | 0 |
| DeltaNet, estado confirmado | 0diferencias en el sondeo | 0 |
| Producto más residual | 0diferencias en el sondeo | 0 |

DeltaNet reproduce la discrepancia incluso con una fila, desde el mismo estado;
por tanto, no se explica solo por acumulación temporal o por aumentar el batch.
Se localiza otra inconsistencia en su ruta de salida compilada separadamente;
no se identifica aún la instrucción aritmética concreta dentro del kernel.
Convolución/residual no se etiquetan como causas probadas: se alinearon para que
ambas rutas compartan la aritmética. No se descartaron otras diferencias para todo
input imaginable; el gate completo comprueba las entradas declaradas.

El gate corto de música/finanzas pasa. El gate completo también pasa:
**16/16entradas (8preguntas × base/RAG) con respuestas normal/fixed idénticas**,
temperatura0,seed17,max512. Las16generaciones completas terminan en stop.
El control de primer token coincide y se mantiene separado del denominador.
MTP propone2494borradores y acepta1417: la igualdad no procede de desactivarlo.
La ruta fixed_legacy difiere de normal en16/16entradas.

Música y finanzas se ejecutan tres veces por modo, contando gate corto, entrada
RAG del gate completo y repetición final. Mensajes idénticos y respuestas idénticas
dentro de cada modo en las tres ejecuciones. Evaluaciones completas y repetición
devuelven PASS con ambos sondeos y hashes de mensajes del plan congelado.

Tiempo total de respuesta para las16entradas y2664tokens idénticos: normal249.640s,
MTP fijo289.844s, **16.1% más tiempo**. Incluye prefill y sobrecarga del recolector,
no es throughput puro del kernel ni una campaña térmica. No se declara aceleración.
La corrección recupera consistencia; falta recuperar la ventaja de rendimiento.

## Entrega y siguiente paso

Paquete1.58 transferido por FTP,41,418,752bytes, SHA-256 completo verificado:
`c5e782bd52a92626ffb3cd5829812bcf22c2a2d36e27f5a4400fc787f170cae2`.
Ruta:/data/pkg/Garlic-LLM-1.58.pkg. Usuario instaló y abrió el paquete.
Compilaciones OpenOrbis9B/4B pasan; suite final94/94, APIstandalone1047checks.
Evaluador13casos PASS y recolector8PASS; parser38checks. Engine compila C99
Wall/Wextra/Werror para9B/4B con M_PI explícito: la comprobación C99 sin esa
compatibilidad falló en dos usos FFT/ASR preexistentes, no se alteró ese código.

Postflight: API1.58 idle,9B,LoRA=None, selector restaurado a su ausencia original.
Corpus SHA revalidado sin cambios. Se ejecutaron122solicitudes GPU entre1.57/1.58;
los fallos de1.57 se conservan. Evidencia: docs/validation/native9b-mtp-s087.json
y build/hardware-s087/gpu-evaluation-158.json.

Siguiente ajuste útil: recuperar agrupación/velocidad sin cambiar la topología
aritmética y exigir estos mismos gates, añadiendo preguntas reservadas antes de
afirmar calidad general. Se mantiene el corpus congelado. No es validación de
temperaturas distintas de0, LoRAs, todos los contextos posibles o del4B en consola.

Corpus/LoRAs/persistencia avanzada/multimodelos siguen congelados. Sin dependencias,
pesos, payload9090 ni instalación remota nuevos. Aprendizaje: un sondeo de productos
puede pasar mientras el modelo completo sigue divergiendo. Se conserva el fallo y
se amplía el gate por operación, que exige borradores reales y no oculta fallos;
no se justifica una nueva skill. Ningún corpus nuevo ni dependencia añadida.
