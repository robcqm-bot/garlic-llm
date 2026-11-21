# todo+s021.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s020. Privado.
## C. Completado
Preparado cargador oficial elfldr v0.7 (tagb3ee49746cb9f3464e8dc75ec6387e8408558b8a).
RAW SHA2569525dc95393ab943758db69a1f49fea6e82f36f2821bf5f41bc00bfc4d6f75df.
Sonda corta compilada Garlic-Loader-Probe.elf163888B, hashbca4ac1a514f48a087d7141774ee14131974723a3bca2b41f6b18af3f073b989.
Helper ps_service_loader.py prepare/probe/launch/status/stop y selftest.
Dos sondas nonce fresco, PIDs distintos/mismo padre, servicio PID diferente.
Valida bytes capturados contra hashes antes de conectar. Sin reintentos tras envío.
Parada espera desaparición de marker con timeout. 109tests691checks PASS.
Revisión independiente corrigió evidencia PID insuficiente y TOCTOU de hashes.
## D. Gate real
No ejecutado en consola. Bootstrap modifica qaflags y parche ptrace por patrón,
más credenciales temporales. Runtime stock no reconstruido por completo,
distinto de CRT revisado. Hash oficial acredita bytes, no ausencia de otros efectos.
Fuente contempla familia1350, hardware observado13508001 no valida patrón.
Se requiere aceptación explícita de estos cambios y recuperación disponible
antes de ejecutar. No presentar funcionamiento Windows libre de freeze.
## E. Artefactos
usb-kbm-ps4/build/loader/elfldr-v0.7.bin y plan.json.
usb-kbm-ps4/docs/GARLIC-PS-LOADER.md con comandos y efectos.
Servicio ELF y PKG1.34 de s020 preservados.
## G. Siguiente
Con Garlic cerrado y BinLoader9090/FTP2121 activos, ejecutar sólo probe
tras autorización de cambios de kernel. Confirmar dos PIDs, menús y proceso.
Después servicio neutral/parada y finalmente Windows en1.34.
Sin close/install/launch AppMgr remoto.
## H. Reanudar
Siguiente s022. Nada enviado a consola en esta sesión.
