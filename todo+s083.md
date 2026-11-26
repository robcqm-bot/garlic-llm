# s083 — estructura de fuentes y revisión numérica

> Seguimiento completado el26-11-2026en todo+s084.md. El estado pendiente que sigue
> corresponde al cierre de preparación anterior a las16respuestas nativas.

Estado: implementación y validación de host terminadas; comparación nativa pendiente
porque la API de PS4 rechaza conexiones. No hay nuevas medidas de calidad del 9B.
Predecesor: todo+s082.md / PR-64. No sustituir los resultados anteriores.

## Alcance vigente
- 9B nativo en GPU de PS4. LoRAs, persistencia avanzada y multimodelos pausados.
- Usuario pidió conservar secciones/tablas, comprobar números y repetir las mismas
  ocho preguntas con y sin RAG. Todas las primeras respuestas deben conservarse.
- Kiwix autorizado solo loopback127.0.0.1:18080; sigue operativo.
- Sin push, despliegues, payload9090 ni cambios en cuarentena remota. No tocar
  docs/audit-2026-11-21 ni claves. BacklogDOCX congelado. Ninguna dependencia nueva.

## Medido en host
- Índice final: E:/GarlicKnowledge/index/library-v3-final.sqlite.
  Perfil v3-sections-stored-fts;98fuentes,195656fragmentos,24dominios.
  100144no históricos,95512históricos.7063tablas/figuras,181contenidos y188412prosa.
  Sin fallos de extracción en la construcción final; integridadSQLite/FTS correcta.
- Snapshot de comparación inmutable:
  E:/GarlicKnowledge/experiments/s083-knowledge-v3.sqlite
  SHA25679bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087.
- Primer prototipo library-v3.sqlite quedó conservado con97fuentes: biología falló
  por bloquesPDF vacíos. No se usará para comparar. El final corrige ese caso y
  conserva indentaciónZIP. Se reconstruyó limpio; no se parchearon resultados.
- v1/v2 y snapshots previos de programación/conocimiento conservados; hashes de
  ambos snapshots s082 comprobados sin cambios.
- Fragmentación por párrafos y encabezados. Tablas separadas con rótulo original;
  nunca prefijadas a una explicación de otra magnitud. Wikipedia conserva secciones
  y tablasHTML. Sin OCR ni garantía de interpretar correctamente todas las columnas.
- FTS con texto propio incluye encabezados sin inconsistencia con contenido externo.
- Reproducción determinista de la cifra falsa anterior15.25: cita rechazada y cálculo
  correcto15.7625 medianteDecimal; no es una nueva medición de GPU.
- Regresión completa91/91 en build/host-s083-fresh-output.log con --build-dir nuevo.
  Pasadas anteriores88/89 y90/91 por PermissionDenied al enlazar el ejecutable viejo;
  logs conservados. PruebaAPI independiente1047/0. No matar procesos ajenos.
- Últimos30casosRAG pasan: conocimiento7,asistente8,Kiwix4,paired2,enrich3,
  estructura2,números4. Logs y resumen en build/hardware-s083/targeted-final.json.
- No hay cambios C ni paquete PS4 nuevo.

## Flujo preparado para GPU
- --rerank selecciona pasajes originales, con sección/tipo de fragmento; permite
  lista vacía si ninguno ayuda. No fuerza documentos irrelevantes.
- --verify-numbers usa el9B para proponer citas y operaciones. La parte determinista
  comprueba todas las IDs, citas literales o solo espacios, cifras y cálculo acotado.
  AST admite solo números y aritmética; no ejecuta código generado.
- Reconoce cardinales básicos ES/EN como entradas de cálculo (por ejemplo tres años).
  Detecta afirmaciones con cifras, no todas las afirmaciones expresadas en palabras.
- La revisión se guarda aparte en numeric_audit; no oculta ni reescribe el borrador.
  Coincidencia de números/citas y dictamenGPU NO son prueba independiente de semántica,
  unidades o fórmula. Límites/truncamientos quedan marcados sin aprobar por omisión.
- Mismo prompt breve180palabras y max512 para ambas condiciones. Auditor numérico
  en ambas; selección/expansión de evidencia solo con RAG. Auditor max768 separado.
- Protocolo y criterios separados, congelados antes de generar:
  docs/knowledge/knowledge-pair-protocol-v2.json y knowledge-assessment-v2.json.
  Criterios no enviados al modelo ni incluidos en corpus. No atribuir cambios frente
  as082 solo al fragmentado: también cambió el prompt común y el flujo completo.
- prepared-comparison.json conserva hashes de índice/protocolo/criterios/software.
  El recolector también guarda prompts y software antes de la primera generación.

## Pendiente nativo: paso siguiente exacto
- API192.168.137.2:8080 rechaza conexiones. Se solicitó una vez al usuario abrir
  GarlicLLM9B y activarAPI conL3. No llegó confirmación y los sondeos siguen cerrados.
- NO se han recopilado respuestas nuevas:0/16. No inventar mejora, regresión ni latencia.
- Al responder la API, verificar modelo Qwen3.5-9B y LoRA=None y ejecutar:
  python pc/rag_knowledge_collect.py --index E:/GarlicKnowledge/experiments/s083-knowledge-v3.sqlite --protocol docs/knowledge/knowledge-pair-protocol-v2.json --kiwix-config docs/knowledge/kiwix-wikipedia-es-v1.json --key-file build/hardware-s057/api-key.txt --out build/hardware-s083/knowledge-paired-v2
- Carpeta de salida aún no creada. Guardar todos los16primeros resultados, evaluar
  manualmente con criterios independientes y conservar truncamientos/veredictos
  numéricos fallidos. No usar el autoauditor como respuesta correcta de referencia.
- Informeactual: docs/validation/native9b-rag-s083.json, estadoHOST_VERIFIED_NATIVE_COMPARISON_PENDING.

## Pregunta de bare metal
- Se discutió viabilidad y posible recuperación de memoria, sin implementar otro runtime.
  Evidencia histórica4512MiB de memoria directa utilizable; recuperar2GB adicionales
  completos sigue sin demostrar. Precedente de transferencia a otro kernel:
  https://github.com/fail0verflow/ps4-kexec. No confundir ese precedente con Garlic
  independiente de Orbis ni atribuir los errores RAG a falta de memoria.

## Aprendizaje y mejora local
- Conservar límites de tablas y encabezados antes de interpretar cifras; la presencia
  de un número en cualquier párrafo no basta para respaldar una afirmación.
- El cálculo seguro y la comprobación literal son herramientas reutilizables; evitar
  hacer crecer una skill cuando estos módulos y pruebas ya contienen la regla.
- Próximo ajuste depende de las medidas nativas: separar recuperación, generación
  y calidad del auditor, incluidos falsos positivos/negativos; no solo contarfragmentos.
- Trabajo de código preparado para commit local; no declarar completa la comparación
  solicitada mientras falten las16respuestas. No crear automatizaciones programadas.
