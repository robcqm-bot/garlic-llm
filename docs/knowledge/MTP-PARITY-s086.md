# MTP frente a normal: candidato1.57 y gate pendiente

26 de noviembre de2026. Predecesor:s085/8e9f75e. Corpus congelado.

## Observado en código

`swar_variant` elige `v[n-1]` de la tabla de ajuste por forma. Normal ejecuta
`n=1`; la verificación especulativa procesa hasta cuatro filas juntas. Las variantes
usan distintas cantidades de waves y particiones split-K: cambian el orden de suma
FP32 de los bloques aunque utilicen los mismos pesos y activaciones cuantizadas.
La aceptación greedy exacta se hacía contra ese target batched; no garantiza
igualdad con un target calculado por otra topología de reducción.

Es una inconsistencia concreta entre rutas. **Su contribución a la divergencia de
respuestas s085 sigue pendiente de medición GPU.** No se ha localizado todavía un
primer token/capa divergente ni descartado diferencias adicionales en DeltaNet,
convolución, acumulaciones residuales o compilación fast-math.

## Cambio candidato

Solo durante la verificación del target, `swar_reference` hace cada producto con
el kernel de una fila y la misma variante ajustada que normal. No basta con fijar
la precisión nominal o escoger una variante diferente con igual nombre.
Se conservan el prefill, el borrador MTP, su aceptación y el commit de estado.
La bandera se borra antes del submit y al iniciar cada generación.

El modo explícito `fixed_legacy` conserva el cálculo previo como control negativo.
`fixed_probe` ejecuta, antes de prefill, un sondeo con pesos reales: cada forma
Q4s/Q3s distinta y filas2,3,4, comparada bit a bit contra ejecuciones de una fila.
Usa buffers de trabajo existentes y una referencia CPU pequeña; no escribe pesos
ni estado KV. El reporte solo contiene geometrías, conteos y error máximo:
`/data/garlic_mtp_math_probe.jsonl`. Falla ante valores no finitos, error de GPU o
discrepancias en el producto canónico. No demuestra por sí mismo paridad del modelo.

El coste de leer pesos por cada fila puede reducir o eliminar la ventaja de MTP.
Está pendiente medir latencia y throughput; este candidato prioriza una referencia
aritmética reproducible antes de volver a optimizar la agrupación.

## Validación local ejecutada

- Suite previa92/92 y posterior94/94.
- Captura de la ruta real `engine_swar.inc`:28comprobaciones, sin SDK/GPU;
  comprueba kernel de una fila, offsets, stride, split-K, acumulación y fallback.
- Parser de modos34comprobaciones; compilación C99 Wall/Wextra/Werror.
- Recolector8casos y evaluador10casos, incluyendo rechazos por versión incorrecta,
  falta de especulación, payload cambiado, respuesta truncada y reporte incompleto.
- API standalone1047comprobaciones.
- OpenOrbis9B1.57 y4B1.21 compilados sin upload. El paquete9B final está en
  `build/hardware-s086/Garlic-LLM-1.57.pkg`,41,418,752bytes, SHA-256
  `98b3ddb21b7c819c4f6e849aff1ff7368cf94748500433042e3b8fa23541514e`.

## Hardware: pendiente, no aprobado

El primer intento no pudo conectar con FTP2121; API8080/FTP2121 también dieron
timeout. Al recuperar conexión se completaron6solicitudes GPU sobre1.54: música y
finanzas vuelven a diferir normal/MTP y sus resultados coinciden con s085.
Selector original restaurado y verificado. El candidato ya está en
`/data/pkg/Garlic-LLM-1.57.pkg`, con SHA-256 de lectura completa verificado.
Se solicitó instalación/apertura manual. Aún no hubo inferencia del candidato ni
se ha atribuido el resultado previo7/8 a esta corrección.

Al recuperar acceso:

1. Transferencia y SHA-256 completados; conservar el recibo de s086.
2. Instalación/apertura manual por la cuarentena remota vigente; API activada.
3. Verificar OpenAPI1.57,9B y ausencia de LoRA. Recolectar `fixed_probe` sobre
   `build/hardware-s086/probe-source` y conservar el JSONL original por FTP.
4. Ejecutar `pc/rag_decode_compare.py` con `--expected-version 1.57`,
   `--modes normal fixed fixed_legacy` y `--source build/hardware-s086/frozen-source`.
   El plan fija los16mensajes base/RAG y sus hashes, más control de primer token.
5. Evaluar con `pc/mtp_parity_eval.py --collection DIR --probe FILE --out FILE`
   y `--plan build/hardware-s086/gate-plan.json`.
   Exige igualdad exacta de respuestas completas, restauración del selector,
   propuesta y aceptación MTP reales, productos canónicos idénticos y diferencia
   legacy reproducida. No sustituye una evaluación semántica o paridad por capas.
6. Repetir música/finanzas por modo, medir coste y revisar las ocho preguntas
   originales. Si persiste alguna diferencia, conservarla y aislar DeltaNet/estado;
   no dar por corregida toda la divergencia por pasar el sondeo matricial.

Snapshot SHA-256 revalidado sin cambios:
`79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087`.
No corpus, dependencias, LoRAs, persistencia avanzada, payload9090 ni push nuevos.

## Aprendizaje conservado

La aceptación exacta necesita un target numéricamente consistente con su referencia;
ajustar rendimiento por batch puede romper esa premisa. Se reutilizó el recolector,
se añadió un gate determinista y se extrajo el dispatch real para probarlo sin
duplicarlo. No se justifica otra skill. Próximo ajuste útil: ejecutar el gate físico,
no ampliar corpus ni afirmar calidad sin el resultado.
