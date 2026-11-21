# PR-06: oráculo offline de sampling

El siguiente pendiente local tras s019 era preparar la comprobación distribucional.
`pc/spec_sampling_oracle.py` enumera con fracciones exactas un modelo Markov de
tres tokens y secuencias de hasta cuatro tokens. La referencia independiente es
el producto autoregresivo de las probabilidades del target, sin código de bloques.

```text
python pc/spec_sampling_oracle.py --selftest --out build/sampling-oracle.json
```

Compara decode normal, K fijo 1/2/3 y una política K=0..3 que depende solo del
historial confirmado, con y sin EOS. Son diez comparaciones exactas: 24 resultados
de probabilidad positiva sin EOS y 15 con EOS. Hay soporte exclusivo del target,
filas iguales y soportes disjuntos. Un control negativo que acepta el draft sin
corrección debe diferir. Se rechazan probabilidades negativas y filas no normalizadas.

La identidad usada es q(d) min(1,p(d)/q(d)) = min(p(d),q(d)); el rechazo agregado
aporta max(p-q,0). Se evitan divisiones por q=0. Cambiar K en una frontera, usando
solo el historial confirmado, conserva esta identidad en el modelo ideal.

## Límites y próximo Gate

El oráculo no ejecuta `shaders/spec.h`, no prueba el RNG, las aproximaciones FP32,
la sincronización ni las cachés GPU. La política de ejemplo no es el controlador
de producción. No demuestra equivalencia ni mejora de rendimiento en PS4.

El [plan categórico offline](sampling-protocol.md) fija categorías, tolerancia,
tamaño, potencia y corrección por comparaciones para una pantalla limitada.
La colección y el Gate completo de consola siguen pendientes. Comparar únicamente
respuestas de la misma semilla o no detectar
diferencias no prueba equivalencia. K fijo sigue siendo el predeterminado.

## Aprendizaje del sprint

Un baseline que comparte el mismo enumerador que el algoritmo puede compartir
su error. La revisión independiente pidió una referencia autoregresiva separada;
se incorporó y volvió a ejecutar. Mantener este principio en futuros oráculos.
Para trabajo bloqueado por hardware, escoger un entregable local y una condición
de parada explícita, conservando los Gates pendientes sin desplazar el backlog.
