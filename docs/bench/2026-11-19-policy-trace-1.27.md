# Diagnóstico de trazas1.27 — 2026-11-19

Medido en una misma ejecución de Garlic1.27: seis peticiones, cero errores,
fixtures originales restaurados y verificados. Dos trazas adaptativas unidas
por request_id exacto y reconstruidas por el validador, sin inconsistencias.

| Escenario | Modo | Tokens | Tokens/s (cliente) |
|---|---|---:|---:|
| repetitive | fixed | 170 | 44.01 |
| repetitive | adaptive | 170 | 45.35 |
| repetitive | normal | 170 | 24.14 |
| unpredictable | fixed | 95 | 23.4 |
| unpredictable | adaptive | 115 | 21.78 |
| unpredictable | normal | 93 | 22.32 |

Una repetición por celda no es un A/B de rendimiento. El escenario impredecible
usa temperatura1.3 y produjo textos/longitudes distintos; no comparar esos tiempos
como si fueran trabajo idéntico. El repetitivo dio1..60 igual en los tres modos.

La traza repetitiva conservó K2 en siete decisiones: ventanas de12tokens, ocho
propuestas y ocho aceptadas; coste19.29–19.63ms/token contra referencia40.30ms.

En el escenario impredecible hubo una permanencia (28.95ms/token) y luego fallback
económico. La segunda ventana tuvo cuatro tokens, cero propuestas/aceptaciones,
draft28.657ms y verify161.952ms: total190.610ms/4 =47.652ms/token. La referencia
normal de sus dos warmups fue41.187ms/token; el umbral de5% fue43.246ms/token.
La transiciónK2→K0 se explica por los valores registrados. Pagar draft sin
propuestas útiles es el coste observado; no es evidencia de un bug del umbral.

Este experimento valida la observabilidad en consola, no el Gate adaptativo.
Falta medir perturbación de instrumentación, usar muestras suficientes y
comparaciones equivalentes/distribución/térmica. Se conserva el perfil fijoK2.

Evidencia cruda privada en build/policy-trace-hardware-1.27*.json/log. No subir
los logs de consola ni identificadores a GitHub; esta nota es de trabajo local.
