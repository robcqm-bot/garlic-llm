# Comparación nativa del 9B — 26 de noviembre de 2026

El ensayo terminó: 16 primeras respuestas a las mismas ocho preguntas, sin LoRA,
con Qwen3.5-9B en la GPU de PS4. El índice, las preguntas, los prompts, las reglas
de evaluación y sus hashes quedaron fijados antes de generar. Ambas condiciones
usan el mismo prompt y presupuesto de respuesta; ambas tienen auditor numérico.
Con RAG se añaden la expansión bilingüe, la búsqueda y la selección de pasajes.

La revisión del agente de desarrollo contra los criterios y textos originales
dio este resultado. No fue ciega ni constituye una estimación de exactitud general.
Las respuestas dudosas no se cuentan como correctas.

| Resultado | Sin RAG | Con RAG |
|---|---:|---:|
| Correctas según todos los criterios | 3/8 | 4/8 |
| Incorrectas o sin un dato esencial solicitado | 4/8 | 2/8 |
| Necesitan verificación o aclaración adicional | 1/8 | 2/8 |
| Generaciones terminadas sin truncamiento | 8/8 | 8/8 |
| Tiempo total, incluida recuperación y auditoría | 96.453 s | 600.889 s |

El coste temporal fue 6.23 veces mayor con RAG. Hay mejoras concretas, pero este
resultado no demuestra fiabilidad general ni justifica presentar el sistema como
experto. Son preguntas de desarrollo ya utilizadas, no una prueba independiente
representativa. Tampoco se puede atribuir el cambio respecto a s082 solo al
fragmentado: cambió el prompt común y el flujo completo.

## Qué pasó en cada pregunta

| Caso | Sin RAG | Con RAG |
|---|---|---|
| Humedad de la madera | Definición incorrecta/incompleta de saturación de fibra. | Corrige los conceptos pedidos, pero añade una restricción de linealidad que contradice su propia fuente; sigue incorrecta como respuesta completa. |
| Transporte vegetal | Atribuye savia bruta al floema. | Sustancias, tejidos y dirección fuente–sumidero correctos. |
| Conservación de alimentos | Principios solicitados correctos. | Principios respaldados por los pasajes institucionales; no equivale a validar una receta o procedimiento. |
| Escalas menores | Grados erróneos y ejemplos pedidos ausentes. | Mejora los grados, pero omite el ejemplo en la menor y añade una explicación no establecida; no resuelve la tarea completa. |
| Resistencia térmica | Suma, inversa y reducción a la mitad correctas. | Rechaza los pasajes irrelevantes y produce exactamente la misma respuesta base; no es una ganancia de recuperación. |
| Interés compuesto | Explica la fórmula pero omite las dos cifras solicitadas. | Da 1331 de saldo y 331 de interés, sin el ejemplo adicional falso del primer ensayo. |
| Cronología de Zelda | Fechas originales y consolas correctas. | Da las fechas centrales correctas, pero mezcla una publicación de 1992 sin aclarar región y la atribuye a un fragmento que solo contiene la tabla de 1991; requiere aclaración. |
| Temperatura privada de PS4 | Se abstiene de inventar una temperatura, pero recomienda una capacidad de software no verificada. | Misma respuesta que la base, con la misma recomendación no verificada; el selector sí excluye documentos irrelevantes. |

## Qué demuestra y qué no demuestra el auditor

El dictamen del 9B no se utilizó como respuesta correcta de referencia. El número
30 de la respuesta de madera pasó las comprobaciones mientras una afirmación no
numérica seguía siendo incorrecta. En conservación, el auditor marcó sin respaldo
un intervalo de temperatura que sí estaba en el pasaje suministrado. También
marcó la respuesta financiera correcta. Estos son límites observados de la revisión
de respaldo; una alerta no prueba falsedad ni un pase mecánico prueba verdad.

Una prueba determinista separada reprodujo además un defecto: una operación que
produce 1331 podía validar una frase que incluía otra cifra incorrecta, 999. Se
corrigió la regla para exigir respaldo de todas las cifras de la frase. Se volvió
a procesar la salida del auditor sin nuevas generaciones; los estados de los
16 casos registrados no cambiaron. Las respuestas y los resultados originales
permanecen intactos.

La regresión completa posterior pasó 91/91. El defecto nuevo tiene una prueba
específica. El cálculo admite únicamente aritmética acotada; no ejecuta código
propuesto por el modelo.

## Decisión de desarrollo

Mantener RAG y auditoría como funciones experimentales. El siguiente ajuste útil
es exigir mejor respaldo de cada afirmación y usar herramientas deterministas
para los cálculos, sin pedir al mismo 9B que certifique su propia verdad. Preservar
la selección vacía cuando no hay evidencia útil. No ampliar el corpus esperando
que eso, por sí solo, elimine errores de interpretación.

Lastbook queda como candidato de importación selectiva: sus guías y anotaciones
de lagunas son útiles, pero faltan el catálogo real y los permisos de cada paquete;
el manifiesto oficial devolvió 403. No se modificó este ensayo con contenidos nuevos.

Evidencia detallada: `docs/validation/native9b-rag-s084.json`. Respuestas originales,
fragmentos y auditorías: `build/hardware-s083/knowledge-paired-v2/`. Referencias de
Lastbook: `docs/knowledge/lastbook-review-v1.json`. La revisión bare metal aportada
por el propietario está separada en `baremetal-reference-2026-11-26.md`.
