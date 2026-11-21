# todo+s027.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s026. Privado.
## C. Completado
Contraste offline SHA256 del RAW exacto y ELF servidor interno offset0x189b0.
Seis retornos del backtrace casan con base0x200004000: uri_decode,
uri_get_filename,on_connection,serve_elfldr,main,_start.
Solicitud34GB localizada en malloc(len+1) del decodificador: URI vacía con
beginNULL produce end-begin igual a dirección de pila0x7eeffa860.
RAW carece de guarda strlen==0 que sí contiene fuente local HEADa481740.
Fallo de malloc retornaNULL y caller usa payload.elf. No memoria34GB asignada.
Garlic13/13 PASS; remote-update PASS (mocks locales, sin red real).
## D. Límites
Sin payloads ni conexiones a consola. Sin modificación de código/RAW/servicio.
ShellUI PID42 cae en SwapBuffers; malloc pertenece a PID71. Causalidad no
confirmada; mismo malloc tuvo observación previa con menús sanos en s023.
## E. Artefactos
usb-kbm-ps4/docs/loader-34gb-analysis-20261121.md con direcciones y límites.
## G. Siguiente
Resolver RIP0x81beb284c y BrF0x81bed3b3b con mapa/coredump y binarios exactos
de ShellUI; no ensayos ni payloads autorizados. No confundir fuente con release.
## H. Reanudar
Siguiente s028. Mantener cuarentena. Sin publicación ni syncUSB en esta sesión.
