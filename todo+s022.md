# todo+s022.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s021. Privado.
## C. Completado
Usuario autorizó explícitamente sonda con cambios de kernel, Garlic cerrado,
FTP/BinLoader activos y recuperación física disponible.
Host: Garlic 13/13 PASS; remote-update PASS; loader helper selftest PASS.
Ejecutado una sola vez: ps_service_loader.py probe --execute --accept-loader-kernel-changes.
Medido: envío RAW9090 y primer ELF9021 completaron sin excepción de socket;
no llegó recibo fresco en20s. El helper abortó antes de segunda sonda y servicio.
Consulta FTP posterior: challenge presente16B, receipt ausente, running ausente.
FTP sigue respondiendo. Esto no demuestra menús sanos ni proceso ejecutado.
Loader_Logs.txt recuperado contiene solo verificaciones RSA, sin diagnóstico elfldr.
## D. Decisiones/límites
No reenvío automático, no servicio, no AppMgr, no instalación ni Windows.
Ejecución del bootstrap/patches y proceso hijo sin confirmar: envío TCP no los prueba.
Estado físico de menús pendiente de respuesta del propietario.
## E. Artefactos
usb-kbm-ps4/build/loader/probe-hardware-20261121.log (timeout/traceback).
usb-kbm-ps4/build/loader/Loader_Logs-hardware-20261121.txt.
## G. Siguiente
Confirmar respuesta física de menús y avisos. Obtener klog/proceso del cargador
sin reinyectar payloads; diagnosticar ausencia de recibo antes de nuevo ensayo.
No asumir loader vivo ni usar --loader-running sin evidencia adicional.
## H. Reanudar
Siguiente s023. Solo un intento real, detenido al fallar primera sonda.
USB D: no montado; no sincronizado.
