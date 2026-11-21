# todo+s025.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s024. Privado.
## C. Completado
Autorizada corrección linker y gate, compilar/validar PC sin enviar payloads.
usb-kbm-ps4/ps4/payload.ld copia licenciada SDK con alineación explícita de
contador16KiB antes de rodata/data, fuera de secciones opcionales vacías.
build_payload.sh usa script propio y check_elf_pages.py obligatorio tras link.
Gate comprueba ELF64/x86-64, bounds LOAD, límites16KiB y páginas compartidas
con permisos distintos, BSS incluido, mediante intervalos (sin expandir páginas).
6 tests regresión/parser/intervalos PASS, integrados en build.sh test.
109 tests C/691checks PASS; helpers, marcador y3 tests CRT PASS.
Garlic13/13 PASS; remote-update PASS. Revisión independiente read-only sin hallazgos.
7 variantes completas PASS con gate: loader-probe,ps-service,hello,dump,kbm,
kbm-probe y default. No cambios al código de app Garlic ni PKG.
prepare local refrescó plan.json, sin red/consola (RAW existente hash verificado).
## D. Límites
No enviados payloads ni contacto con consola en esta sesión. Corrección validada
solo en PC; no resolver por inferencia anomalía malloc34GB del loader PID71.
No AppMgr/servicio/Windows. No modificar SDK externo; linker propio conserva GPL.
## E. Artefactos
Probe196256B SHA256368ceb4ee3823cc661c42b00bf0895aca8d446ef845130c306e31fe3c6c6d769.
Servicio237536B SHA2562a3078fbf4853496bce42aaed372d3b9ee4cc31380639a95d2d8864b06decf9f.
usb-kbm-ps4/build/loader/plan.json hashes actualizados; builds demás variantes
registrados en build/loader/build-aligned-*.log. Artefactos binarios ignorados.
## G. Siguiente
Ensayo hardware separado solo tras autorización; comprobar estado actual loader
antes de decidir reutilizarlo o reiniciar. Dos sondas PID/PPID y klog alrededor
del ensayo, validar menús. No servicio hasta superar sonda. Malloc34GB pendiente.
## H. Reanudar
Siguiente s026. Gate antiguo s021 no autoriza automáticamente nuevos envíos.
USB D no montado, sin sync; commits locales, sin publicación.
