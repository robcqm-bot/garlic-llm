# todo+s024.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s023. Privado.
## C. Completado
Autorizado análisis CRT/ELF frente a volcado, sin payloads. FTP descargó5 archivos
coredump a usb-kbm-ps4/build/loader/crash-20261121. No decodificado SORBISDMP.
Correlación exacta BrF0x20000411c/call offset0x11c -> __rtld_init0x4380,
BrT/RIP0x200008380: base inferida0x200004000. Falla al entrar en rtld, antes de main.
Causa raíz fuertemente respaldada offline: LOAD RWX y RW comparten página16KiB;
segundo mprotect quita X de página de __rtld_init. .eh_frame_hdr ausente hace que
alineación dentro de esa sección no alinee .got, primer contenido del LOAD RW.
Variante local con alineación explícita produce LOAD0/0x8000/0x10000, sin páginas
mixtas X/datos (assert PASS). Original ELF/hash/plan y scripts no cambiados.
## D. Límites
No ensayo hardware de corrección. Volcado preservado, no memoria extraída.
Malloc34GB en PID71 sigue anomalía separada no resuelta; no validar loader global.
No reenviados cargador/sonda, no servicio/AppMgr/Windows.
## E. Artefactos
usb-kbm-ps4/docs/LOADER-PROBE-CRASH-20261121.md detalla evidencia y límites.
usb-kbm-ps4/build/loader/crash-20261121/ contiene dump y variante offline.
## G. Siguiente
Implementar linker propio con límites16KiB y gate de páginas X/datos compartidas,
validar host y revisar. Solo después ensayo hardware explícitamente acordado.
## H. Reanudar
Siguiente s025. Sigue un único intento hardware previo; esta sesión solo FTP read
más análisis/link local. Sin sync USB (D no montado previamente).
