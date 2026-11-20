# todo+s014.md — continuidad autoritativa

2026-11-20 (America/Hermosillo). Sucede a s013. Nota privada.

## C. Completado

- PR06 admite un brazo local `adaptive_untraced` para alternar la misma
  política adaptativa con y sin registro de la traza en un solo arranque.
  El cliente `bench_modes.py --trace-ab` alterna ambos órdenes y verifica
  el contador de modo aplicado antes de aceptar cada muestra.
- Revisión independiente confirmó el reset del modo e identificó la
  lectura prematura de stats en el cliente con workers concurrentes.
  El benchmark mide hasta [DONE], espera el cierre antes de leer stats y
  registra `post_done_seconds`. El stub publica contadores después de
  [DONE] para cubrir el caso.
- Medido en host: 13/13 suites y 1100 comprobaciones. Selftests de bench,
  bench_modes, policy_trace y actualizador remoto PASS.

## D. Decisiones y límites

- El brazo sin traza omite las escrituras al anillo y la emisión JSON.
  Mantiene las estructuras, los cálculos, la configuración y el sampler.
  Las diferencias de tiempo quedan por medir en PS4. K2 fijo sigue vigente.
- El P1 de ShellUI y el comportamiento HTTP en hardware siguen abiertos.
  No hubo instalación ni contacto con la consola. Sigue la cuarentena.

## E. Artefactos

- `build/releases/Garlic-LLM-1.30-trace-ab.pkg`, 41156608 bytes.
  SHA256 c707b2fd9a33bd75c66e82067afa6c5b0271fdbefb0e2726a56f194035d5a143.
- `docs/bench/policy-trace.md` describe la prueba. USB canónico desmontado.

## G. Siguiente

1. Ejecutar manualmente las comprobaciones 1.28 y 1.29 de s013.
2. Tras confirmar estabilidad, instalar 1.30 manualmente. Hacer primero
   una ronda repetitiva con `--trace-ab`. Comparar ambos brazos por
   texto, fin y tokens. Confirmar presencia/ausencia de JSON en Klog por
   request_id y luego pasar a la matriz documentada con 30 pares por carga.
3. Dejar la promoción adaptativa pendiente de los Gates de PR06 y el P1
   pendiente de su propio protocolo en s013.

## H. Reanudar

Leer s013 para la validación manual y s011 para guardas y recuperación.
La siguiente nota será s015. Sin push a GitHub desde main local.
