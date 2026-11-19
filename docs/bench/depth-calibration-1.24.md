# Calibración por profundidad: protocolo previo a la medición

Objetivo: separar el coste del warmup y la profundidad del coste de cambiar K.
No seleccionar un perfil de producción a partir de una búsqueda sin controles.

Tres configuraciones diagnósticas, derivadas de v1 cambiando sólo k_min,
k_start y k_max a1,2 o3 respectivamente. Resto idéntico: ventana4, dwell8,
warmup2 y márgenes originales. El fallback económico sigue habilitado:
estos perfiles no garantizan mantener K si la referencia lo considera más caro.
El perfil holdK2 frente al fijo K2 permite observar el coste del warmup y del
controlador aun sin cambios de profundidad. No lo identifica causalmente por sí solo.

Por perfil: tres rondas intercaladas fixed/adaptive/normal, en corto,
repetitivo, impredecible y código;36 peticiones,108 en total. Semilla1,
prompts y temperaturas originales. Orden rotatorio de modos por ronda,
perfiles secuenciales K1,K2,K3, con controles normal/fijo contemporáneos.
Sin reiniciar Garlic1.24. Sin medición térmica: no interpretar diferencias
entre bloques de perfiles como efecto aislado de K.

Comparar medianas cliente contra el fijo del mismo bloque, intervalos SSE,
decisiones/fallback, textos greedy repetitivos y contadores que confirman modo.
Si una profundidad no mejora en esta exploración, no ampliar muestras sólo
para buscar un resultado favorable. Una candidata requeriría después un
protocolo independiente con al menos30 muestras por carga y todos los Gates.
No promover ninguna de estas tres configuraciones como política adaptativa:
son diagnósticos de capacidad y de costes, no adaptación útil ya validada.

No cambiar el sampler ni el binario; el runner debe restaurar ambas fixtures.
API productiva fija K2/theta0.5 al terminar. Cualquier interrupción o recuperación
del servidor se registra; no mezclar peticiones fallidas con resultados completos.

## Seguimiento registrado antes de medir

Las108 peticiones terminaron; ninguna profundidad mejora>=5% en dos cargas.
No ampliar búsqueda de profundidad. K2 con controlador activó fallback3/3 en
impredecible y perdió16.4% frente al fijo. El comportamiento requiere aislamiento.

Prueba mecanística adicional, sólo impredecible,3 rondas por condición con
controles fijo/normal contemporáneos (18 peticiones): partir de holdK2 y cambiar
una sola clave por condición. Una usa warmup8 en vez de2; otra margen worsen0.99
en vez de0.05. El segundo umbral es un instrumento para atenuar fallback, NO un
valor propuesto de producción. Comparar número de fallback y rendimiento.
Si desaparece fallback y se recupera velocidad, la inferencia queda limitada:
compatible con pérdida por fallback y/o variación de textos/rutas, no identifica
por sí sola la causa de la referencia. Semilla fija no iguala textos T1.3.
No proclamar Gate ni seleccionar perfil adaptativo por estas pruebas pequeñas.
