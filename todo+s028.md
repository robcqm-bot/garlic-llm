# todo+s028.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s027. Privado.
## C. Completado
Mapa encontrado en klog completo:220 módulos. Corrige omisión de s027.
FTP solo lectura: descargados libkernel_sys,Mono,PSM; sus fingerprints20B
coinciden exactamente con mapa del crash. SHA256 y desensamblado preservados.
RIP+0x284c es retorno syscall mdbg_service; BrF+0x23b3b es call desde
sceKernelDebugRaiseExceptionWithContext. Mono import/PLT/GOT confirma llamada.
Tres retornosPSM también casan. Proxied exception: no usar RIP como fallo original.
Búsqueda local solo encuentra dump PayloadPID72. Directorio dumps por FTP
actual vacío; carpeta ShellUI concreta550. No recuperado dump ShellUI.
## D. Límites
Sin payloads, debugger, escritura consola, AppMgr ni nuevos dumps.
No cambios funcionales. Relación causal loader/ShellUI sigue sin confirmar.
Identidad archivo comprobada por fingerprint; memoria residente no inspeccionada.
## E. Artefactos
usb-kbm-ps4/docs/shellui-rip-analysis-20261121.md.
build/loader/shellui-rip-20261121/: retrieval.json,module-map.json,SPRX,
analyze.py,disassembly.txt (privados ignorados). Script PASS.
## G. Siguiente
Recuperar coredump ShellUINPXS20001_1795245512 si existe otra copia; extraer
ucontext original de señal antes de atribuir operación nativa/causalidad.
No autoriza payloads ni nueva ejecución. Evitar repetir RIP proxy como causa.
## H. Reanudar
Siguiente s029. Sin publicación. USB ausente en comprobación previa.
