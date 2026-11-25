# s082 — 9B, biblioteca curada y RAG local

Estado autoritativo al 25 de noviembre de 2026. La continuidad anterior completa
se conserva en build/hardware-s082/continuity-before-close.md; los estados vivos
antiguos quedaron reconciliados aquí.

## Dirección del propietario
- Priorizar Qwen3.5-9B nativo en GPU PS4. Pausados LoRAs y persistencia avanzada.
- GLM/Fable/Astra/Sol e integraciones de otros modelos pendientes por orden expresa;
  no se hicieron llamadas ni se solicitaron claves de esos servicios.
- Usar PS4 para procesamiento lingüístico; PC para archivos, extracción e índices.
- Kiwix portable autorizado expresamente por el usuario, solo loopback.
- Sin push, despliegue, --upload, payload9090 ni CLOSE/INSTALL/LAUNCH/CLEAN remotos.
  No tocar docs/audit-2026-11-21 ni claves. DOCX del backlog congelado.

## Medido: biblioteca e integración
- Fuentes curadas en E:/GarlicKnowledge. Catalogo docs/knowledge/sources-v1.json.
- library-v2.sqlite completo:98fuentes,158583fragmentos,24dominios;
  75099no históricos y83484históricos separados. Sin fallos de extracción en esta pasada.
- WikipediaES nopic2026-10-09:13298215428B, SHA256 del editor verificado
  5601ff9adc204f14e0abbd291287c7b98fc028f4d2d12e9b0181948df6f903c9.
- Kiwix3.8.1 oficial verificado, activo solo127.0.0.1:18080. Rutas Windows nativas
  necesarias en esta distribución; primer fallo con rutas / preservado.
- pc/rag_kiwix.py verifica UUID/catalogo y lee búsquedas XML y artículos originales;
  solo loopback, sin redirecciones/enlaces remotos, con límites. Conserva edición,
  atribución, URL canónica y hash original. No rehashea13GB por consulta.
- pc/rag_assistant.py integra SQLite+Kiwix; expansión ES/EN y respuesta por GPU9B
  sin LoRA. Wikipedia complementaria; medicine/survival/food_preservation siguen
  institucionales tier<=2. Históricos excluidos por defecto. Integración en clientePC,
  NO una pantalla ni nueva ruta de la app PS4.
- ExtracciónPDF v2 usa bloques de texto:15páginas/3PDF conservaron todos los
  caracteres no blancos,82850->42212caracteres en la muestra. No prueba orden de
  lectura perfecto/tablas/fórmulas; sinOCR. ZIPtexto mantiene indentación.
- Guard de versión rechaza ingerir con otra política en índice existente.
  library-v1 y snapshot de programación intactos. Snapshot nuevo de evaluación:
  E:/GarlicKnowledge/experiments/s082-knowledge-v2.sqlite
  SHA9cd01798f9710220a930c4500a0b39e7134d2a039ed1807ed46f9fa9f48f7a73.
- Pendientes corpus militares descargables autorizados y mayor música. No bypass403.

## Medido: pruebas nativas
- 9B1.54 abierto, API8080; guard modelo exacto Qwen3.5-9B y activeLoRA=None.
  En esta continuación API inicialmente rechazaba conexión; usuario abrió app,
  respondió que cargaba y se esperó respuesta antes de generar. Sin instalación.
- Programación: dos pares, orden base/RAG y RAG/base, mismos3problemas únicos.
  Base0/3 yRAG1/3 en ambos; fuentes de orden inverso idénticas SHA a revisadas.
  SQL60datasetsPASS; C truncado nunca ejecutado; Python falla. No experto general.
- Piloto nuevo8preguntas/16respuestas; mismo prompt,seed17,temp0,max512, orden alterno.
  Base8/8respuestas completas, RAG7/8. Tiempo total81.783s frente317.671s (3.884x).
  Informe cualitativo por caso, sin publicar falsa exactitud agregada de respuestas
  abiertas: docs/validation/native9b-rag-s082.json. No mejora general demostrada.
  Hallazgos: recuperaciónirrelevante, música errónea, definiciónmadera errónea,
  una respuesta truncada y cifra adicional inventada atribuyendo15.25 a un ejemplo
  cuyo cálculo real es15.7625. Identificadores de cita válidos NO implican respaldo.
- Evidencia cruda/plan/mensajes/fragmentos/hash: build/hardware-s082/knowledge-paired-v1.
- Diagnóstico separado GPU rerank:12candidatos excedieron API_MAX_TEXT15000B,
  HTTP400 sinrespuesta; error preservado.8candidatos yguard14500bytes probado.
  GPU seleccionópasajes5,7 ycorrigiódefinición, pero confundiótabla de humedadverde
  con rangosFSP. No plenamente correcto ni incluido en resultados originales.
  --rerank permanece opt-in. Citas siempre originales, no resúmenes generados.
- Piloto previo enriquecimientoGPU8:2/8citas literales estrictas; diagnóstico de
  espacios6/8; dos citas no coincidentes. Ningún candidato promovido al índice.
- Mejora posterior al piloto: mostrar edición y marca histórica en contexto y
  condicionar el aviso histórico a esa marca. No adjudicarle mejora sin ensayo.

## Validación de host y herramientas
- Pasada previa88/88PASS; última completa88/89: única falla enlazar el binario
  api_run_test.exe porPermissionDenied deWindows. Prueba idéntica compilada en ruta
  nueva:1047checks0failed (api-standalone-wikipedia.log). No convertir el log fallido
  en89/89. No matar procesos ajenos ni suponer causa del bloqueo.
- Últimos21casosRAG PASS: conocimiento7,asistente6,Kiwix3,paired2,enrich3.
  Incluyen citasfabricadas, modelo4B, fuentealterada, selectorfuera de rango,
  límiteUTF8, licencias/procedencia, históricos y separación institucional.
- Sin C ni binario nativo modificado; sin paquete nuevo ni dependencia no autorizada.
- Toolowned_temp centraliza limpieza acotada de TemporaryDirectory propietario;
  no reejecuta pruebas ni suprime fallos permanentes. Fuentes generadas solo se
  ejecutaron con revisión/hash en el evaluador de programación existente.
- README de uso y límites en docs/knowledge/README.md.

- Smoke final con código actual: respuesta completa de tres frases sobre cloroplastos,
  combinando Wikipedia offline y OpenStax. CitasS1/S2/S3 comprobadas contra los
  fragmentos originales; correcto en este caso, no prueba general de exactitud.

## Pausas preservadas
- FixFSs081 guardado en build/paused-persistence-s081/maximum-name-fix.patch y
  manifest antes de restaurar únicamente cuatro archivos propios; no retomarlo.
- Experimento4B1.21 de recuperación tras relanzar app se retiene según s080;
  no verificar reboot/powerloss/durabilidad ni promover caps por este trabajo.

## Cierre y próximo ajuste útil
- Conservar evidencia de extracción por versión, rutas Kiwix, límitesUTF8 y diferencia
  entre cita válida y afirmación respaldada. Fuentes originales nunca se reemplazan.
- Mejora local reutilizable: lectorKiwix + selecciónGPU opt-in y pruebas deterministas;
  no hace falta crecer una skill ni crear automatizaciones.
- Siguiente estrategia: fragmentos con encabezados y continuidad de tablas/páginas,
  selección de evidencia y comprobación de afirmaciones numéricas; luego repetir
  comparación congelada antes de ampliar corpus o promover enriquecimiento.
- No usar mejores reintentos para reemplazar primeras respuestas ni sumar repeticiones
  como preguntas independientes. No reclamar embeddings/GPU para I/O/SQLite.
