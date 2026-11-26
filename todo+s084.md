# s084 — comparación nativa terminada y fuentes propuestas por el propietario

Fecha local: 26 de noviembre de 2026. Predecesor: s083 /1841970.
Estado:16/16primeras respuestas recopiladas y revisadas; trabajo local listo para commit.

## Dirección y restricciones
- Mantener9B nativoGPU; LoRAs/persistencia avanzada/multimodelos siguen pausados.
- Ninguna dependencia instalada, ningún paquetePS4 nuevo, sin push ni payload9090.
- No tocar docs/audit-2026-11-21 ni claves; backlogDOCX congelado.
- Baremetal fue una consulta de viabilidad; no se cambió el runtime ni el arranque.

## Medido: comparación v2
- Usuario confirmó9B/API activa. Preflight verificó Qwen3.5-9B, LoRA=None, lectorKiwix200
  y hashes exactos de snapshot/software/protocolo/criterios preparados en s083.
- Se ejecutó el recolector sin modificar código mientras corría.16primeras respuestas,
  mismas8preguntas de desarrollo, orden alternado. Sin repetición para mejorar notas.
- Datos originales y plan: build/hardware-s083/knowledge-paired-v2/.
  Todas las respuestas coinciden con sus SHA; snapshot sigue
  79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087.
- Mismo prompt y presupuesto de respuesta:temp0,seed17,max512; auditor en ambas.
  RAG añade expansión, selección y recuperación. No hay inferencia alojada externa.
- Evaluación manual del agente con criterios congelados, no ciega, sin usar al9B
  como juez: base3correctas/4incorrectas/1porverificar; RAG4correctas/2incorrectas/
  2porverificar. Dudosas no se cuentan como correctas. Son8preguntas ya usadas,
  no una exactitud poblacional ni certificación de experto.
- Generaciones completas8/8en ambas. Tiempo total96.453s base/600.889sRAG =6.23x.
  Generación de respuesta62.592s/151.314s; el resto incluye recuperación y auditoría.
- Mejoras concretas: transportevegetal y resultadofinanciero. Madera y música mejoran
  hechos centrales pero siguen fallando como respuestas completas. Zelda mezcla
  fechas/regiones sin resolver respaldo. Temperatura privada: abstención correcta,
  pero ambas recomiendan una capacidad de software no verificada.
- El selector excluye todos los pasajes de térmica y temperatura privada; esas
  respuestas son idénticas a la base. No atribuirlas a conocimiento recuperado.
- Postflight: API1.54 idle, Qwen3.5-9B yLoRA=None. API documenta reasoning siempre
  apagado y parámetros tools ignorados; este ensayo no mide otras configuraciones.
- Informe: docs/validation/native9b-rag-s084.json. Lectura humana:
  docs/knowledge/RAG-RESULTS-s084.md. s083 dejó de estar pendiente y apunta a s084.

## Auditor numérico: defecto reproducido y límites
- El número30de madera pasa aunque una afirmación no numérica contradice su fuente.
  En conservación marca sin respaldo una temperatura presente enS2; la respuesta
  financiera correcta también queda marcada. Flag no equivale a falso; pase no
  equivale a verdad.
- Contraejemplo determinista: calcular1331permitía validar una frase que incluía999
  como interés sin comprobarlo. Evidencia original reproducida en s084 antes del fix.
- DESPUÉS de terminar la tanda se exige que cada cifra sea entrada respaldada o
  resultado comprobado. Añadida regresión positiva/negativa. Sin código arbitrario.
- Reprocesadas las auditorías ya guardadas, sin generar respuestas nuevas y sin
  modificar colección:0cambios de estado en estos16casos. Ejemplo sintético corregido.
- Regresión completa posterior91/91: build/host-s084-final.log. Números5casos y
  asistente8PASS; totalRAG31casos. Sin cambios C ni instalación en consola.

## Lastbook: verificación de lectura y candidato
- Usuario pidió revisar https://github.com/Immortal-Protocols/lastbook paraRAG.
  Revisión fijada a51658f5c0d442c19c36184794fce511dc5aaf95a.
- Inspeccionadas14guías,819referencias incluyendo repeticiones,223IDs de documento;
  0formas inválidas en campos revisados. No se resolvieron contra el catálogo real.
- Esquema incluye URL,editor,edición,licencia,hash,página; gaps.json registra faltantes
  y desacuerdos. RecuperaciónFTS/BM25+RRF yBGE opcional, actualmenteCPU en código leído.
- Código/documentación originalMIT; manuales/vídeos/mapas/enciclopedias fuera del repo
  conservan permisos propios en los paquetes. No asumir licenciaMIT de todo el corpus.
- Manifiesto oficial devolvió403; sin bypass, sin app/pack descargado ni contenido
  admitido en nuestro índice. OriginalesJSONsolo en build para revisión.
- Candidato fuerte para importación selectiva de fuentes prácticas; falta validar
  catálogo, ediciones, permisos, páginas y duplicados. No modificar el ensayo congelado.
- Informe docs/knowledge/lastbook-review-v1.json; evidencias y hashes en
  build/hardware-s084/lastbook-review/. No pedir instalar su modelo para usar textos.

## Referencia baremetal del propietario
- alesha-pro/llm.asm fase02, revisión48feccbfd57cb669440f31ff64958d95bb8b848e.
  README/boot/drivers leídos y fijados con hashes; no ejecutados.
- Precedente conceptual útil: motor compartido y pruebas de paridad, OS mínimo0.6B.
  ExigeAVX2/FMA ausentes enJaguar; usaMultiboot/dispositivosPC ymapa inicial0–4GiB.
  No mideGPU9BPS4 ni memoria recuperable.24KBdeELF no son toda la memoria del modelo.
- Conservar nuestro motorGCN sería hipótesis de port; GPU autónoma/memoria/arranque
  PS4 siguen sin demostrar. Sin instalación ni cambio de prioridad.
- Nota y fuentes: docs/knowledge/baremetal-reference-2026-11-26.md.

## Aprendizaje y próximo ajuste útil
- Mejor respaldo por afirmación y cálculo determinista antes de ampliar datos o
  confiar en autoauditoría. Una mejora neta de un caso no basta para fiabilidad general.
- Reutilizar guías de lagunas/conflictos como las deLastbook sin convertir referencias
  bien formadas en evidencia semántica validada. Revisar cada fuente crítica original.
- Se conservó el contraejemplo y se mejoró un tool pequeño; no hace falta crecer una
  skill ni crear automatizaciones. RAG/auditor siguen experimentales.
