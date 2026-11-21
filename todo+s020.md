# todo+s020.md — continuidad autoritativa

2026-11-20. Sucede s019. Privado.

## C. Completado

Servicio PS independiente en usb-kbm-ps4 commit25af6f4. ELF221152 B,
SHA2565b06777fce3d70ddbc012046de814ee1b0efa19fb1339d6323c8d7b2b1c11a13.
109 tests691checks PASS, helper y política CRT PASS. No USB/AppMgr.
Marker listo exclusivo, UDP loopback17893 GPS1, lease300ms y parada explícita.
Fallo de descubrimiento después de Add conserva marcador de posible huérfano.

Garlic1.34 cliente compilado. Comparte init de red con API, requiere ready=1,
envía heartbeat100ms y estado Windows. Detecta pausas >=300ms y exige soltar
antes de rearmar. Revisión independiente detectó ese riesgo de doble pulsación
y se corrigió. 13/13 suites host PASS. Comportamiento físico pendiente.

Chat compartido revisado parcialmente: propuestas pegadas visibles, respuestas
del asistente y archivos adjuntos vacíos en vista accesible. Reconciliación
contra DOCX31IDs y fuentes primarias en
docs/design/2026-11-20-backlog-addendum.md. Corrige grabación Blu-ray integrada,
presupuestos y promesas sin evidencia. No se sobrescribió el DOCX original.

## D. Límites

Cargador ELF independiente compatible sigue pendiente. No ejecutar por9090.
Servicio no desplegado. Por tanto no declarar Windows funcionando ni libre
de freeze. El PKG1.34 sólo actúa si aparece marker listo del servicio.
Sin ejecución de navegación ni cambios de privilegios en Garlic.

## E. Artefactos

build/releases/Garlic-LLM-1.34-ps-service-client.pkg.
Servicio y protocolo en usb-kbm-ps4/docs/GARLIC-PS-SERVICE.md.
Build y suites en build/build-1.34.log, tests-s020-after.log.

## G. Siguiente

Completar ruta de cargador independiente con evidencia de proceso separado.
Después, prueba escalonada del servicio neutral, PS corto, expiración y parada,
con recuperación disponible. Luego integración con Garlic y teclado mexicano.
Revisar addendum antes de modificar backlog DOCX.

## H. Reanudar

Siguiente s021. Sin despliegue ni conexión PS4 en esta sesión. USB comprobar.
