# todo+s026.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s025. Privado.
## C. Completado
Usuario autorizó sonda corregida con Garlic cerrado, FTP/BinLoader y presencia
física; exige comprobar loader/capturar klog y NO servicio.
Preflight: marcadores running/stop ausentes, receipt ausente;9021 acepta conexión
sin bytes. No contacto9090 ni bootstrap reenviado. Gate ELF16KiB PASS.
Captura3232 abierta antes de helper, finalizada4s después;53511B sin error.
Ejecutado probe --loader-running --execute --accept-loader-kernel-changes.
Medido: dos nonces frescos válidos PID74/PPID71 y PID75/PPID71; exit0.
Klog correlaciona EXEC74 y75. Fallo anterior de entrada CRT superado en ambos.
PERO: durante prueba klog registra SIGSEGV SceShellUIMain PID42/SceShellUI,
RIP0x81beb284c, heartbeat perdido1014/2026/4053ms. No declarar prueba global sana.
Reaparece solicitud0x7eeffa861(34074503265B) del loaderPID71 antes de cada EXEC.
FTP posterior responde: recibo24B PID75/71 persistente, running ausente.
Directorio crash ShellUI NPXS20001_1795245512 solo report.log al consultar.
## D. Límites/decisión
Detenidos envíos. Servicio NO iniciado. Sin AppMgr, instalación, cierre ni Windows.
Caída UI temporalmente asociada; causalidad exacta sin aislar. PIDs/recibos prueban
sonda pero NO estabilidad. Estado físico solicitado al usuario, pendiente.
## E. Artefactos
usb-kbm-ps4/build/loader/preflight-corrected-20261121.log.
corrected-hardware-probe-20261121.log y corrected-hardware-klog-20261121.log.
build/loader/shellui-corrected-20261121/ conserva último receipt y report.log.
## G. Siguiente
Recibir estado físico del usuario. No servicio ni nuevos payloads. Analizar
malloc gigante y crash ShellUI; preservar diagnóstico adicional solo lectura.
## H. Reanudar
Siguiente s027. Loader71 reutilizado, solo dos ELF de sonda corregida enviados.
No bootstrap nuevo. USB no montado previamente; sin sync ni publicación.
