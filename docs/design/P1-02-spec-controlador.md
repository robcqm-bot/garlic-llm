# PR-06 — P1-02 parte 2: controlador adaptativo de K

Estado: **aprobado por el propietario · 2026-11-17; implementación en validación**.
Base: backlog v1.0 §4.1–4.4, `todo+s005.md`, implementación de PR-05.
Este documento no declara rendimiento ni corrección GPU verificados.

## 1. Alcance y contratos

Añadir un controlador portable, sin dependencias nuevas, que elija el límite del
próximo draft. El modo fijo actual conserva su configuración y sigue siendo el
predeterminado hasta calibrar y validar el modo adaptativo en consola.
No cambiar sampler, theta, aceptación/rechazo, semillas ni kernels de sampling.
Cambiar K puede cambiar la secuencia de una semilla: no se exige identidad textual,
sí la equivalencia distribucional exigida por el algoritmo.

`SPEC_KMAX` vale 3: no ampliar buffers ni este máximo en PR-06. Configurar
`1 <= k_min <= k_start <= k_max <= SPEC_KMAX`. K=0 representa fallback, fuera
del intervalo adaptativo; nunca se pasa como un draft normal al controlador.

## 2. Observaciones y atribución de costes

PR-05 ofrece fotos acumuladas por request y anillos de j y duración, pero no K
ni costes por bloque: son insuficientes para comparar candidatos. Conservar
`SpecFigures` como contrato de observabilidad y ampliarlo sin eliminar campos.
El motor entregará al controlador una observación directa por bloque completado:
K solicitado, K efectivamente propuesto/verificado, j aceptado, tokens j+1,
tiempo de verificación y coste del draft que produjo ESAS propuestas.

El draft se prepara al final del ciclo anterior. Guardar su duración y K junto
con el draft pendiente; no atribuir al K verificado el coste del próximo draft.
Contabilizar también el draft inicial, staging y copias correspondientes. La
latencia de pared de PR-05 sigue significando duración de llamada; no renombrarla
como latencia entre tokens ni como coste causal de un K.

Para decidir, usar ventanas homogéneas por K de Σcoste/Σtokens, no medias de
ratios. Mantener Σj/ΣK efectivo como aceptación. Conservar muestras en orden.
Bloques recortados por fin de contexto o presupuesto de tokens contribuyen a
telemetría, pero no a decisiones; no penalizar un límite por un truncamiento.
Una parada temprana por theta sí es una observación real del rendimiento.

## 3. Política inicial y calibración

`chat/spec_control.h/.c`: configuración, estado acotado, observación y decisión
puras, testeables en host; sin reloj ni llamadas Orbis. Ventanas separadas por K,
sin asignación dinámica. Parámetros explícitos: tamaño de ventana, mínimo de
muestras, aceptación baja/alta, margen relativo de mejora, margen de deterioro,
máximo draft/verify y permanencia mínima en bloques. Validación estricta de
rangos, finitud, residuos y relaciones entre umbrales.

Los valores numéricos se calibran mediante benchmark. El modo adaptativo requiere
configuración completa; no interpretar valores experimentales como universales.
Ausencia o invalidez de esa configuración mantiene el modo fijo y registra el
motivo. Preservar `/data/garlic_spec.txt` (`kmax theta`); usar un archivo separado
`/data/garlic_spec_adaptive.txt` de claves conocidas `nombre=valor`. Rechazar
duplicados, desconocidos, NUL, exceso de tamaño y valores parciales; aceptar LF,
CRLF y ausencia de newline final. Sin endpoints nuevos.

Tras llenar una ventana y cumplir permanencia:

- Aceptación baja o coste por token deteriorado respecto a la referencia estable
  del K vigente: reducir una unidad, hasta k_min.
- Aceptación alta y razón draft/verify dentro del límite configurado: probar
  K+1 durante una ventana, con referencia previa congelada.
- Conservar el candidato sólo si mejora el coste por token al menos el margen
  configurado; en otro caso volver y aplicar permanencia antes de otra prueba.
- Si el coste observado supera el decode normal de referencia por el
  margen configurado durante una ventana completa: reducir K, y en k_min hacer fallback hasta el fin del
  request. Esta condición tiene prioridad sobre explorar o aceptar un candidato. Sin referencia normal comparable, no afirmar que spec pierde frente
  a decode; conservar k_min y registrar falta de referencia.

La referencia normal se mide al inicio de cada generación adaptativa mediante
un número configurado de pasos normales, después del prefill, alimentando el
head como hace el camino existente. Separar esta fase de las ventanas spec;
incluir su coste en el benchmark completo. No reutilizar referencias entre
prompts, adaptadores, modos o sesiones. Es una estimación local, no garantía
de mejora: el criterio de rendimiento sólo lo cierra el benchmark de hardware.

## 4. Frontera de integración y fallback

En `engine_spec_step`, tras verificar/confirmar el bloque y antes de preparar
el siguiente draft, observar el bloque y elegir el K siguiente. Nunca mutar el
draft pendiente que se está verificando. Medir aparte la preparación siguiente.
La política no lee métricas acumuladas bajo locks del servidor.

Resetear ventanas, candidato y referencia al comenzar una generación, al cambiar
LoRA, reiniciar conversación o volver de voz. Separar ese reset de
`spec_stats_reset`: publicar métricas al cierre no debe cambiar decisiones.
Cambios manuales de K desactivan adaptación hasta la siguiente generación y
no invalidan un draft en vuelo; aplicar sólo en la frontera documentada.

Fallback económico: después del commit válido, no preparar otro draft y usar
decode normal para el resto del request. El siguiente request reinicializa el
head por el camino de reset/prefill existente. Head ausente usa decode normal.
Un fallo GPU tras mutar caches NO permite repetir el bloque a ciegas: propagar
el error y abortar la generación; sólo recuperar si se demuestra rollback.

## 5. Observabilidad y verificación

Extender las figuras con distribución de K solicitado y efectivo, decisiones
up/down/revert, fallback y muestras por bloque necesarias para diagnosticar
costes. Publicar mediante el push existente al cierre, bajo `tel_lock`; ningún
hilo HTTP consulta el controlador. Actualizar OpenAPI junto con lo emitido.

Añadir suite portable para límites, histéresis, prueba/reversión, recuperación
tras baja aceptación, ponderación por tokens, tiempos inválidos/cero, ausencia
de referencia y parser. Fixtures deterministas con resultados esperados;
integración mock para resets, fronteras y publicación sin duplicaciones.
Verificar explícitamente que cada draft conserva K y coste de su productor.

Ampliar `pc/bench.py` con registros temporales SSE para latencia inter-token
observada por el cliente, separada de bloques GPU. Un chunk puede traer varios
tokens: no inventar tiempos individuales; declarar granularidad y conteo del
tokenizador empleado, y reportar latencia entre eventos cuando no haya tiempos
por token. La medición inter-token exacta requiere timestamps de emisión por
token en el motor; añadirlos al registro de benchmark sin presentarlos como
tiempo de llegada del cliente. Acotar memoria y contabilizar perturbación.

Gate hardware: fijo, adaptativo y decode normal; mismos prompts y parámetros,
al menos 30 ejecuciones por escenario, orden intercalado y condiciones térmicas
registradas. Incluir prompts cortos, código, baja aceptación y contextos largos.
Objetivo del backlog: mejora mediana >=5% en dos cargas, sin regresión >5% en
p95; demostrar además el criterio frente al fijo en la matriz completa.
Registrar distribución de K, aceptación, costes, tok/s y latencias sin mezclar
ventanas de condiciones diferentes. No declarar el Gate aprobado por tests host.

Equivalencia: oráculo de sampling con probabilidades conocidas y múltiples
semillas, más comparación en consola entre normal/fijo/adaptativo. Fijar tamaño
muestral, tolerancia y corrección por comparaciones antes de ejecutar; informar
potencia y límites. Un test estadístico sin diferencias detectadas no prueba
equivalencia por sí solo; revisar también la invariancia de aceptación y RNG.

## 6. Secuencia y estado

1. Aprobar este diseño.
2. Controlador/parser y pruebas host; integrar fronteras y atribución de costes.
3. Observabilidad y benchmark; suite completa y build ELF/PKG si disponible.
4. Auditoría cruzada conforme al acuerdo vigente; confirmar cada hallazgo.
5. Gates de consola y calibración; mantenerlos pendientes sin hardware.

Verificado al preparar el diseño: suite actual 5/5, 450 checks; selftests de
bench e importador LoRA PASS (sesión actual). No se modificó código ejecutable.
