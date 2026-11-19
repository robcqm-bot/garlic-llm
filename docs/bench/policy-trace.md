# Traza acotada de decisiones de la política

La calibración 1.24 no identifica los costes que activan fallback. Esta
instrumentación conserva las fórmulas, decisiones y RNG existentes: fotografía
los datos que ya usa el controlador, sin medir nuevos relojes dentro de él.

El controlador guarda los tiempos válidos de calentamiento (hasta 128) y las
últimas 128 decisiones elegibles. No registra cada token ni observaciones
ignoradas por truncamiento/validación o por ventana/dwell aún incompletos.
Cada decisión conserva K anterior/posterior, candidato, muestras/edad,
tokens/propuestos/aceptados de la ventana, suma draft/verify, coste por token,
referencia normal y coste anterior. El motivo distingue bajada económica,
fallback económico, prueba de subida, aceptación/reversión de prueba,
bajada por aceptación/coste, piso y permanencia.

Al terminar una petición API adaptativa, tras enviar la respuesta y antes del
reset de la conversación, se copia la traza cronológicamente y se emite una
línea JSON `type=spec_policy`, schema_version=1, con request_id de chatcmpl.
Incluye configuración efectiva completa, tiempos individuales de warmup,
referencia normal final, K final y total/decisiones descartadas por límite.
Los doubles usan 17 dígitos significativos para reconstruir comparaciones.
Valores no finitos defensivos se emiten null. No se emite por una aplicación
de modo rechazada ni por una petición fija/normal. Un fallo GPU puede dejar
traza parcial de una petición adaptativa; el resultado HTTP determina éxito.

El núcleo sólo escribe memoria preasignada; JSON/asignación/log ocurren una
vez al final. El formato de ocupación máxima se prueba por debajo de 60 KiB,
con margen para el límite de 64 KiB del logger. El ID interno ocupa como máximo
31 bytes. El formateador público valida longitudes del snapshot; no es endpoint.
Se debe medir perturbación en hardware antes de comparar con datos 1.24.

No añade campos HTTP ni métricas acumuladas que mezclen la referencia de
peticiones distintas. El log permite unir la decisión con su petición y
reconstruir los umbrales de su configuración. No demuestra causa de una
regresión por sí solo; tampoco cierra Gate de rendimiento o distribución.
