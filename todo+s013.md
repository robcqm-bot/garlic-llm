# todo+s013.md — continuidad autoritativa

2026-11-20 (America/Hermosillo). Sucede a s012. Nota privada.

## C. Completado

Se correlacionaron los recibos históricos del actualizador y ambos Klog en
el directorio de trabajo. Se repitieron las suites host de Garlic (13/13,
1090 comprobaciones) y del actualizador (PASS, incluida la cuarentena CLI).

| Evidencia guardada | Observación | Alcance |
| --- | --- | --- |
| `update-1.26-audit-hardware.log` | El primer PROBE expiró a los 60 s sin recibo fresco. | Ejecución del payload indeterminada. |
| `probe-after-reboot.log` | PROBE completado después del reinicio. | El helper respondía en ese momento. |
| `update-1.26-no-launch-hardware.log` | CLOSE reportó `closed` para el AppID `0x60000d0c`. INSTALL completó con verificación del hash del paquete instalado. | En la fuente de CLOSE, la condición de éxito es el cambio de aplicación en foreground. |
| `entry-probe-after-install-1.26.log` | Recibo fresco en fase `returning`. | El código de entrada alcanzó la escritura del recibo. |
| `launch-1.26-isolated.log` | LAUNCH reportó `launch_submitted` para el AppID `0x60000f0c`. | El mismo AppID y título aparecen juntos en diez volcados del Klog del incidente. |
| `entry-probe-after-launch-1.26.log` y `entry-probe-delayed-after-1.26.log` | La sonda inmediata produjo recibo fresco. La posterior expiró. | El segundo resultado sólo acredita ausencia de recibo fresco dentro del plazo. |
| `klog-ui-lockup-1.26.log` | 12 avisos de KeepAlive congelado y 9 esperas de AppStateLock. El primer volcado posterior a la espera muestra ShellUI `crsh=1` y el AppID lanzado en foreground. Garlic llegó a anunciar la API en la misma captura. | El contador inicial de 31 s describe tiempo de bloqueo ya transcurrido. La captura comienza con un volcado parcial y no identifica el inicio del bloqueo. |
| `klog-manual-1.27-stable.log` | 0 avisos de ambas clases en la captura del arranque manual. | Referencia para un arranque observado. Cambiaron la versión y el método de arranque. |

Las primeras y últimas marcas de tiempo de los archivos sirven para ordenar
los artefactos host. El reloj relativo de Garlic y los contadores del kernel
carecen de un marcador común con CLOSE/INSTALL/LAUNCH para fijar el instante
del bloqueo. El LAUNCH separado se ejecutó después de CLOSE e INSTALL en
la misma sesión de consola. La correlación por AppID identifica el arranque
observado, con causa de la incidencia todavía indeterminada.

## D. Decisiones y límites

- Sigue vigente la cuarentena de CLOSE/INSTALL/LAUNCH/CLEAN. El trabajo
  de esta sesión fue local, sin conexiones a PS4 ni cambios de código.
- Quedan sin verificar en PS4 las versiones 1.28 y 1.29. El fallo de
  interacción con los menús y el incidente HTTP conservan sus gates.
- Los logs y esta correlación quedan en el historial local privado.

## E. Artefactos

Los paquetes y hashes de s012 siguen siendo las referencias. Los logs
`update-1.26-*.log` y `klog-*.log` están en `garlic-llm/build`. Los recibos
de lanzamiento y las sondas están en `ps4-remote-update/build`.
El USB canónico no estaba montado.

## G. Siguiente

1. Con recuperación física disponible, instalar 1.28 manualmente y
   comprobar F2 mantenido, F11 al mantener la tecla, Escape y escritura
   sin eventos residuales. Registrar versión y comprobar que los menús
   siguen respondiendo antes y después del arranque. Conservar el rollback.
2. Repetir el arranque manual con 1.29. Verificar el estado inicial apagado
   con la configuración de prueba, activar la API, consultar /health
   durante una generación y comprobar el cierre y reapertura desde la UI.
   Medir los plazos y el comportamiento con recepción incompleta según
   s012. Registrar Klog y la respuesta de los menús durante la observación.
3. Para investigar P1, empezar por capturar una referencia manual con
   versión fija y Klog continuo. Usar marcas del mismo reloj host para
   el inicio y fin de cada observación. Si posteriormente se autoriza un
   ensayo aislado, exigir un estado inicial conocido y un observable por
   transición: para cerrar, salida del proceso y salud de menús; para
   instalar, hash y salud de menús; para lanzar, AppID y salud de menús.
   Detener la secuencia ante congelamiento, fallo de ShellUI o recibo
   ausente. Conservar los registros antes de recuperar físicamente.
4. Las tareas del loader y PR06 conservan sus dependencias de s011.

## H. Reanudar

Leer s012 para el gate HTTP y s011 para guardas, puertos y contribución.
El siguiente documento será s014. Sin push a GitHub desde main local.
