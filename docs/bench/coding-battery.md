# Batería de coding v1: validación del evaluador con API simulada

Cuatro tareas portables reproducen fallos pertinentes al proyecto:

| Tarea | Contrato | Comprobaciones independientes destacadas |
|---|---|---|
|uint / Python|entero ASCII estricto y límite|signos, espacios, dígitos Unicode, cero y frontera uint32|
|config / Python|key=value con comentarios y LF/CRLF|duplicados incluso con espacios, valor con =, clave vacía|
|frames / Python|líneas bytes partidas entre chunks|CRLF partido, CR interior, bytes no UTF8, resto incompleto|
|sat_add / C99|suma uint32 saturada|overflow, UINT32_MAX y fronteras sin wraparound|

## Ejecutar solo la simulación

```text
python pc/coding_battery.py --selftest
python pc/coding_battery.py --simulate --out build/coding-battery-NEW
```

El directorio de salida debe ser nuevo. El comando no admite endpoint remoto.
Usa HTTP loopback, patch_worker, repositorios desechables y Zig local para C.
Solo ejecuta patches cuyo hash coincide con la fixture revisada exacta; no es un
ejecutor genérico de código de modelos. La salida no se integra en la aplicación.
Los fallos de pruebas de las implementaciones defectuosas son resultados previstos.
Un fallo del propio evaluador deja complete=false y error en report.json.

Las instrucciones y presupuestos del worker son iguales en ambos perfiles por
tarea y se alterna su orden. No se envían soluciones de referencia ni fuentes de
las pruebas independientes. Los hashes del catálogo, fixtures y pruebas fijan
la versión. El selftest comprueba también los prompts realmente registrados.
Cada caso conserva patch, request/response, aprobación, recibo y logs de tests.
Las duraciones miden infraestructura/compilación simulada, no velocidad de Qwen.

## Resultado programado que el evaluador debe detectar

| Perfil ficticio | Tests propuestos aprobados | Tests independientes aprobados |
|---|---|---|
|mock_baseline|4/4|1/4|
|mock_lora_candidate|4/4|3/4|

Los perfiles son respuestas programadas, no Qwen3.5 ni un adaptador real.
El primero incorpora errores de uint, framing y saturación; el segundo conserva
un error de duplicados de configuración. Así la batería detecta tanto mejoras
como regresiones, aunque ambos perfiles aprueben todos sus ejemplos públicos.
No interpretar la tabla como una mejora medida de LoRA ni calcular significancia
de esas cuatro fixtures seleccionadas. real_model_evaluated y
real_adapter_compatibility_verified permanecen false.

## Independencia y límites

Las pruebas retenidas se escribieron aparte de la propuesta simulada y no van en
el prompt. No son un secreto inaccesible al proceso: están en el checkout y en
disco durante la evaluación. Un worker real con acceso a archivos podría leerlas;
la fase actual solo ejecuta código de fixtures ya auditado. No habilitar ejecución
arbitraria cambiando el mock por una respuesta real. Conservar la revisión humana/
del orquestador y usar un aislamiento de ejecución adecuado antes de esa fase.

El evaluador rechaza Python optimizado y lanza los intérpretes de pruebas con -E:
PYTHONOPTIMIZE no puede desactivar silenciosamente los assert retenidos. Hay
regresión explícita para python -O. Esa condición se audita junto con comandos,
hashes y resultados; un exit0 sin pruebas activas no es evidencia suficiente.

## Antes de comparar base y LoRA reales

1. Confirmar base exacto Qwen/Qwen3.5-9B, hashes de pesos/config/tokenizer y
   configuración de cuantización. Registrar identidad efectiva del servidor.
2. Verificar el candidato con el importador de Garlic: fingerprint, módulos,
   rank fusionado, formato y presupuesto. No basta con un campo declarado en JSON.
   La arena LoRA de64MiB debe estar realmente disponible y el Gate GPU sigue abierto.
3. Congelar tareas retenidas ajenas a entrenamiento y controles independientes.
   No entrenar con estas fixtures y después reportarlas como evaluación retenida.
4. Igualar prompt, contexto, permisos, harness, tokens, número de intentos y modo
   de razonamiento. Registrar éxito por tarea, regresiones, errores, coste total,
   memoria y tiempo de auditoría. Declarar qué tareas resuelven ambos candidatos
   antes de resumir turnos/tokens solo en esa intersección.
5. Mantener los Gates de consola y autorización de red separados de la validación
   offline. No se ha descargado, entrenado ni seleccionado un LoRA en este sprint.

## Aprendizaje del sprint

Los ejemplos propuestos por el implementador pueden aprobar código incorrecto:
controles independientes y mutantes conocidos prueban que el evaluador detecta
errores. La configuración del intérprete también forma parte de la evidencia.
La batería queda integrada en tests/run.py; no hace falta otra skill. El siguiente
avance útil es ampliar tareas retenidas y fijar elegibilidad de candidatos reales,
sin convertir puntuaciones simuladas en una decisión de modelo.
