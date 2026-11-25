# Piloto común para GLM, Fable, Astra y Sol

Objetivo: mejorar un Qwen3.5-9B que ya funciona en PS4, sin aumentar sus pesos.
LoRAs y persistencia KV avanzada están pausados. Este paquete puede entregarse
manualmente o utilizarse desde CLI/API cuando se confirme el acceso disponible.
No se ha llamado a ningún modelo externo ni solicitado credenciales.

La distribución de papeles es provisional: GLM curación, Fable enseñanza, Astra
experimentos/revisión y Sol herramientas. Los cuatro reciben primero el mismo
piloto; los resultados y el coste real determinarán la asignación posterior.

## Instrucción para cada modelo

Lee pilot-v1.json. Responde a sus cuatro tareas con tu alias exacto y el contrato
JSON indicado. Si no puedes consultar una fuente, declara esa limitación. No
inventes URL, licencia, fecha ni resultado de una prueba. Tu respuesta es una
propuesta que será verificada; una explicación convincente no equivale a evidencia.
No entrenes modelos ni propongas reanudar LoRAs en este piloto.

Cura material actual y material histórico por separado. Conserva autor, editor,
edición, idioma, licencia y alcance. Britannica1911 y Catholic Encyclopedia son
fuentes históricas. Las recomendaciones médicas o de conservación de alimentos
requieren fuentes pertinentes y versiones identificables. La salida de un modelo
no sustituye al documento original.

## Comprobación posterior

1. Comprobar enlaces y metadatos contra el editor o institución original.
2. Revisar cada procedimiento con otra instancia/modelo y pruebas independientes.
3. Separar candidatos sintéticos, procedimientos aceptados y pruebas reservadas.
4. Comparar en el mismo 9B las cuatro condiciones del protocolo. Mantener preguntas,
   parámetros y criterios estables; registrar también latencia y contexto utilizado.
5. Guardar las salidas originales, correcciones, rechazos y motivo de aceptación.

Las salidas docentes no entran automáticamente en el índice. Los benchmarks
reservados y sus soluciones permanecen fuera del corpus de recuperación. Un juez
ciego ayuda a detectar problemas; la verdad factual procede de fuentes y tests.

Los modos web/app usarán lotes de archivos. CLI/API podrán usar el mismo contrato,
con límites de llamadas/coste antes de ejecutar. No se presuponen IDs de API,
credenciales, compatibilidad de proveedores ni rendimiento relativo de los modelos.
