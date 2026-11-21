# todo+s023.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s022. Privado.
## C. Completado
Propietario confirmó menús responden sin aviso/error. Autorizó revisar klog y
procesos sin reenviar cargador. No se envió ningún payload en esta revisión.
Capturado GoldHEN klog TCP3232,24953B, conexión cerrada al terminar.
Medido en klog: bootstrap elfldr, EXEC PID71, servidor9021 activo.
Después: libc PID0x47 solicita0x7eeffa861 bytes (34074503265), no asignables.
EXEC PID72; Payload PID72 SIGSEGV11 por ejecución sin permiso en0x200008380,
BrF0x20000411c. Syscore crea coredump y mata PID72.
Listado FMEM posterior de ShellCore incluye elfldr.elf (4.3/11.3MiB).
Consulta read-only ps4debug744 rechazada al conectar: no servidor disponible,
no lista actual directa ni inspección de memoria. No se instaló debugger.
## D. Conclusiones/límites
Causa inmediata de ausencia del recibo: caída del proceso Payload durante carga/
inicialización. Arranque del cargador y creación del hijo ahora medidos.
No demostrada causa raíz del salto ni causalidad de malloc gigante con crash.
No atribuir fallo a main ni a kernel_get_vmem_protection por dirección aislada:
base/relocación de imagen efectiva pendiente de reconstruir.
ELF local inspeccionado: entry0, LOAD RWX vaddr0/filesz0x6d50,
LOAD RW vaddr0x6d50, BSS RW vaddr0x8190. Sin ejecución nueva.
Kernel writes aceptados siguen sin validación individual; UI sana según usuario.
## E. Artefactos
usb-kbm-ps4/build/loader/klog-review-20261121.log (privado, log completo).
Coredump en consola: /user/data/sce_coredumps/NPXS20998_1795244783/NPXS20998_1795244783.sorbisdmp.
## G. Siguiente
Diagnóstico offline del ABI/CRT/linker frente a elfldr v0.7 y del coredump si es
necesario; correlacionar imagen real antes de señalar función o corregir.
No reinyectar loader ni sonda sin siguiente ensayo acordado. No servicio,
AppMgr ni Windows hasta resolver sonda.
## H. Reanudar
Siguiente s024. Solo primer intento de s022; esta sesión fue lectura únicamente.
USB D: no montado en comprobación previa; sin sync.
