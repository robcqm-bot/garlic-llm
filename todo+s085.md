# s085 — diagnóstico del 4/8 con corpus congelado

Fecha local:26 de noviembre de2026. Predecesor:s084/272c902. PR-67 local.
Informe: docs/knowledge/RAG-DIAGNOSIS-s085.md.
Evidencia: docs/validation/native9b-diagnosis-s085.json.

## Completado
-76solicitudes GPU PS4/API1.54/9B, sin LoRA ni inferencia alojada.
-32respuestas con mensajes exactos previos y modos normal/MTP alternados:
  normal4/8base y7/8RAG; MTP3/8base+1porverificar y4/8RAG+2porverificar.
  Revisión manual no ciega, ocho preguntas de desarrollo. Contextos guardados,
  no nueva ejecución integral de recuperación/auditoría ni exactitud poblacional.
-Música/finanzas tres repeticiones por modo: identidad exacta dentro del modo,
  diferencias entre modos. Incluye12solicitudes adicionales con controles de primer
  token. Origen concreto de la divergencia todavía abierto, no culpar a theta.
-28ablaciones:24prompt/ficha y4copias4/4. Música falla incluso con ficha correcta;
  prompt mínimo recupera cálculo financiero/transporte vegetal, no todos los fallos.
-Tokenización8/8prompts y3/4estrés. Gap Unicode combinante ausente del benchmark;
  sondeos intermedios CRLF/prefijo inválidos excluidos. Comparador preserva bytes.
-Referencia CPU Transformers5.17 por bloques, pesos cuantizados existentes:
  primer argmax57/Z coincide en un prompt22tokens; no paridad completa ni BF16.
-Modelbin SHA3c06c19a93a00648c8032fa751324d6964ca84e4a19e08dcc62895391fef4bed;
  snapshot sigue79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087.
-Asistente guarda textos candidatos acotados. Sin cambiar política de selección.
-Suite92/92; focos finales diagnóstico6PASS/asistente8PASS. Sin cambio C.
-Cuatro recolectores restauraron selector ausente. Postflight idle,9B,LoRA=None.

## Siguiente gate, antes de nuevos corpus
1. Instrumentar primer token/estado divergente normal versus MTP y comparar capas.
2. Usar GPU normal como referencia diagnóstica. No se cambió el modo global.
3. Validar referencia independiente amplia; separar Q4/Q8/TurboQuant de bugs.
4. Después: cobertura de ejemplos musicales, bibliografía regional, framing de
   documentos ausentes y verificación semántica independiente.
5. Evaluar preguntas nuevas reservadas, sin indexar soluciones de desarrollo.

## Restricciones y cierre
LoRAs, persistencia avanzada y multimodelos siguen pausados. Sin dependencias
nuevas: CPU usa paquetes presentes; solo metadatos/tokenizador oficiales fijados
a revisión, no pesos originales ni corpus nuevo. Sin despliegue/push/9090.
No tocar docs/audit-2026-11-21/ ni claves; backlogDOCX congelado.
Aprendizaje guardado con límites: comprobar el motor antes de culpar al conocimiento;
copia/primer token/auditor no prueban corrección semántica ni paridad completa.
Mejora pequeña aplicada: registro de candidatos con prueba. No merece nueva skill.
