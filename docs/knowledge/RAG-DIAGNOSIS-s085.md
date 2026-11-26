# Diagnóstico del 4/8

26 de noviembre de 2026. Corpus congelado, sin nuevas fuentes ni instalaciones.
**76 solicitudes en la GPU de PS4**, Qwen3.5-9B/API1.54, sin LoRA.

## Comparación controlada

Se reprodujeron los mensajes exactos base y RAG de s083, temperatura0, semilla17,
512tokens. Orden normal/MTP alternado dentro del mismo arranque, modo confirmado
por telemetría. Las32respuestas completas se revisaron manualmente con los mismos
criterios congelados. Evaluación no ciega, ocho preguntas de desarrollo conocidas;
no es exactitud poblacional. Son contextos guardados, **no una nueva ejecución
integral de recuperación y auditoría**. No se seleccionaron mejores reintentos.

| Ruta GPU | Sin RAG | Con contexto RAG guardado |
|---|---:|---:|
| Normal | 4/8 correctas | **7/8 correctas** |
| MTP fijo | 3/8 correctas,1 por verificar | **4/8 correctas,2 por verificar** |

Normal corrige tres resultados RAG de MTP: evita la falsa linealidad solamente
cerca del punto de saturación de madera; conserva1991/1998 sin mezclar regiones;
y se abstiene sobre la temperatura privada sin inventar capacidades de
«PlayStation Configuration». Música sigue incorrecta: omite las notas pedidas
y añade una afirmación errónea sobre la tercera.

Las ocho respuestas RAG difieren entre modos. Música y finanzas se ejecutaron
tres veces por modo: respuestas idénticas dentro de cada modo, diferentes entre
modos. Es una discrepancia estable de rutas; todavía no localiza el primer kernel,
estado o error numérico causante. La aceptación MTP a temperatura0 exige el argmax
del target; theta solo detiene el borrador, no autoriza aceptación aproximada.

Tiempo de etapa de respuesta: base normal79.280s/MTP62.188s;
RAG normal164.329s/MTP150.596s. No incluye nueva búsqueda/auditoría; no comparar
directamente con600.889s del ensayo integral s084.

## Otros aislamientos

- **Prompt:**24respuestas con instrucción mínima y/o fichas correctas conocidas.
  La instrucción mínima recupera1331/331 y transporte vegetal sin documentos.
  El framing anterior induce incertidumbre y omite cálculos disponibles.
  Aun con ficha correcta, música produce contradicciones. Las fichas son controles
  sintéticos, nunca corpus ni medida de exactitud RAG. Cuatro copias exactas pasan4/4.
- **Recuperación:** música recibe los grados pero falta el ejemplo de notas en el
  texto recuperado. Zelda mezcla tabla de estrenos y bibliografía regional.
  Térmica recibe contexto vacío: respuesta idéntica a su base dentro de cada modo,
  sin ganancia atribuible a RAG. s083 guardó claves candidatas y pasajes elegidos,
  no todos los descartados: no reconstruir sus decisiones retrospectivamente.
  Ahora el asistente conserva los textos candidatos acotados para el próximo gate.
- **Tokenización:**8/8prompts coinciden con el oficial; estrés3/4. El acento combinante
  descompuesto difiere, pero no aparece en estas preguntas. Sondeos intermedios
  inválidos por CRLF de Windows y prefijo omitido se excluyen como evidencia de
  fallo. El comparador final preserva bytes y añade el prefijo correcto.
- **Referencia:** Transformers5.17 instalado ejecutó un forward CPU FP32 por bloques
  sobre los pesos cuantizados existentes. Primer argmax57/«Z» coincide con ambas
  rutas PS4 en un prompt22tokens. Es UN control de cordura: no paridad por capas,
  no comparación BF16 original y no reproduce Q8/TurboQuant. El lector nuevo requiere
  más validación antes de atribuir cualquier diferencia al motor.

## Decisión

El4/8 no condena al modelo original: MTP altera resultados y hay defectos de prompt
y cobertura. Tampoco exonera al motor normal ni demuestra la calidad del original:
falta separar cuantización de ejecución con una referencia independiente amplia.

Mantener el corpus congelado. Usar GPU normal como referencia diagnóstica;
instrumentar el primer token/estado divergente normal versus MTP. Después corregir
cobertura y exigir respuestas completas en preguntas nuevas reservadas. Nunca
rellenar el corpus con soluciones de estas ocho preguntas.

Los cuatro recolectores restauraron el selector a su ausencia original; FTP lo
confirmó al terminar. API idle, mismo9B, LoRA=None. No quedó MTP desactivado
globalmente; sin cambio C, paquete nuevo, cierre/lanzamiento/9090 ni push.
Suite92/92; focos finales6casos diagnósticos y8de asistente PASS.

Respuestas, protocolo, razones de cada nota y hashes:
`docs/validation/native9b-diagnosis-s085.json`. Datos: `build/hardware-s085/`.
Snapshot sin cambios:79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087.
Se conserva este aprendizaje y se mejora el registro de candidatos con regresión.
Próximo ajuste útil: paridad numérica, sin nueva skill ni crecimiento de instrucciones.
