# todo+s019.md — continuidad autoritativa

2026-11-20 (America/Hermosillo). Sucede a s018. Privado.

## C. Completado

- 1.33: 30 pares PR06 long_context, 60 peticiones, todos exitosos y
  equivalentes por texto, tokens y motivo de fin. Unión por IDs validada.
  Archivos originales restaurados y health 200 al final.
- Con/sin traza: medianas wall 16.620/16.613 s, p95 16.635/16.643 s.
  Diferencia mediana pareada 4.5 ms (0.027086%).
  Medianas post-DONE 0.1608595/0.127259 s, diferencia pareada 38.107 ms.
- Desarrollo: policy_trace.py admite --trace-ab-summary. Rechaza pares
  incompletos, errores, tokens inexactos, IDs repetidos y trabajo distinto.
  Exporta medianas, p95, diferencias pareadas y hash del reporte.
  Selftest y 13/13 suites host PASS.

## D. Límites y Windows

El long_context produjo respuestas cortas sin decisiones adaptativas.
La comparación repetitiva anterior tiene 30 pares y mayor traza. Estas
mediciones caracterizan perturbación en dos cargas, sin cerrar los Gates
de rendimiento adaptativo, distribución o térmica.

Investigación independiente identificó evidencia PS4 específica:
Control4Free include/c4f_sce.h y src/vda.c en
https://github.com/MoHadiShibli/Control4Free . Bit PS 0x10000 documentado
como probado en FW10.01. El proyecto reporta otros firmwares, incluido13.52.
La ABI principal coincide con nuestro puente. Código GPL3 consultado como
evidencia, sin copiar implementación.

El puente local ya mapea F12 a PS, pero no GUI izquierdo/derecho. Añadir
GUI al puente sólo serviría en su modo controlador: native_text cierra la
fuente de teclado. Para Garlic hace falta servicio independiente y canal
de eventos, con liberación ante timeout/desconexión y propietario exclusivo
de USB. Fuera de Garlic requeriría fuente de entrada propia del servicio.
No reactivar NavigateToGoHome: congeló la consola. ShellUI URI de inicio
encontrado en PS5 carece de prueba equivalente PS4.

## E. Artefactos

build/trace-ab-1.33-long-context-30.json y sufijos -console.log,
-joined.json, -summary.json. Reporte SHA256:
8d47770b8e726a56414ea91ab4c17746ba9721820406dacb59c3668e8025d0ff.
También se resumió build/trace-ab-1.31-repetitive.json.
Sin nuevo PKG. USB canónico desmontado, sin sync.

## G. Siguiente

1. Revisar cierre de perturbación según matriz del backlog, preparar
   protocolo de equivalencia distribucional antes de nuevas muestras.
2. Loader independiente y validación VDA del puente antes del canal
   Windows. No introducir cambios de privilegios en Garlic.
3. Mantener K2 fijo y cuarentena AppMgr. Layout MX validado por usuario.

## H. Reanudar

Siguiente nota s020. La consola quedó con API encendida, fixtures restaurados.
