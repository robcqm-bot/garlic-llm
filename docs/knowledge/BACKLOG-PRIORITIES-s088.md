# Prioridades operativas aprobadas — s088

Fecha local: 26 de noviembre de 2026.

El propietario autorizó revisar el orden del backlog y aclaró que todo el alcance
permanece. La revisión conserva los 31 IDs, las 26 propuestas originales y los
88 párrafos de especificación; no cancela ninguna línea. El documento vigente es
`G:/Dev/Projects/GarlicLLM/Garlic_LLM_Backlog_y_Especificaciones_v1_1.docx`.
La versión 1.0 permanece intacta como referencia histórica. Recibo verificable:
`docs/validation/backlog-revision-s088.json`; revisión visual completa de 12 páginas.

## Orden de inversión

1. P0 transversal: observabilidad, API y políticas deterministas.
2. P1-02: cerrar recuperación de velocidad MTP conservando paridad greedy.
3. P2-01/P0-01: evaluaciones por tarea, base sin RAG y BM25 de referencia;
   router por reglas antes de MLP o reranking aprendido.
4. P2-03/P2-04: herramientas concretas y Sidecar con validación y cuotas.
5. Especialización: redes pequeñas y 2–3 adaptadores de tareas críticas cuando
   la evaluación demuestre ganancia adicional.
6. P1-03/P2-02: retomar persistencia avanzada y memoria semántica después.
7. Todas las demás líneas continúan según dependencias y gates de hardware.

## Evidencia y límites

- Qwen3.5-9B conserva el papel de referencia. Un generalista menor es un
  experimento comparativo; todavía no se ha demostrado que sustituirlo o mantener
  dos modelos residentes mejore calidad, memoria y latencia en esta PS4.
- `chat/capability_router.{c,h}` ya permite decisiones deterministas por dominio
  y flags explícitos; esto no demuestra clasificación de intención en texto libre.
  Primero medir reglas, ambigüedades, fuera de dominio y fallback. MLP requiere
  etiquetas y mejora sobre reglas en un conjunto reservado.
- BM25 es referencia de recuperación. Medir relevancia recuperada, respuesta
  final, citas, abstención y coste; añadir reranking sólo tras localizar su necesidad.
- Un LoRA de contexto puede mejorar adherencia, pero no garantiza veracidad.
  Probar evidencia correcta, ausente, insuficiente, contradictoria e instrucciones
  ajenas incrustadas en documentos; permisos siempre deterministas.
- STT requiere evaluación propia de transcripción, ruido y acentos, además de
  memoria/latencia. No confundir su gate con el de un clasificador o reranker.
- Las ocho preguntas de desarrollo usadas para depurar MTP no constituyen
  un conjunto reservado ni una medida poblacional de exactitud de RAG.

## Siguiente ajuste útil

Después del gate MTP, congelar un conjunto reservado por tarea antes de optimizar
router, recuperación o adaptadores. Comparar base, base+BM25 y base+herramientas
con las mismas preguntas y separar errores de recuperación, contexto y generación.
No ampliar corpus para ocultar fallos de implementación.

Se actualiza conocimiento existente y tooling de evaluación; no se crea una skill
adicional ni automatización programada: el flujo actual cubre estas decisiones.
