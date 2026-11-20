# todo+s011.md — continuidad autoritativa

Cierre 2026-11-19 → 2026-11-20 (America/Hermosillo). Sucede s010.
Ignorar CONTINUA_AQUI.md. Workspace G:\Dev\Projects\GarlicLLM.
Esta nota y su historial son privados: nunca incluirlos en una contribución.

## C. Completado

- Garlic: commit9bac6cf. Teclado/mouse nativos funcionan en1.27 instalada,
  confirmados por el propietario. APIs, handles, versión HTTP y SHA256 comprobados.
  Resolución por exports de módulos cargados evita rutas /system fuera del sandbox.
- 1.28 compilada, NO instalada: F1/Cross, F2/Square mantenido, F3/Triangle,
  F4/OPTIONS, F5/L1, F6/R1, F7/L2, F8/R2, F9/L3, F10/R3, F11/ayuda,
  F12/Circle. Enter envía dentro del editor. Ayuda contextual en cuatro idiomas;
  ocho renders con el código UI real, revisión visual español/ruso.
- Suite Garlic11/11,980checks; bench/policy_trace selftests PASS. Captura de
  teclado usa estados mantenidos, no sólo eventos; tests de propiedad USB,
  EACCES/EIO, reapertura y lookup de módulos. Bootstrap sale si no hay usuario válido.
- Modelos: cinco originales preservados localmente y en /data. El helper había
  creado0600root; se corrigieron0644 por FTP y la app volvió a cargar. Futuras
  copias/existentes verificados fuerzan0644. Commit del modelo usa link+unlink
  excluyente, con tests de carrera y fallo de limpieza; hardlinkPS4 aún no probado.
- Helper remoto: instalación1.25/1.26 completó y se verificó hash del app.pkg real.
  Rutas BGFT canónicas /user/data/pkg, contentID/header, AppExists y progreso de
  almacenamiento. Limpieza histórica sólo de tarea350 propia, fallida y cero bytes.
- Las mutaciones del helper están ahora en CUARENTENA; ver §D. Tests403checksC,
  22vectoreswire,10casosreceipt,4comandosCLI rechazados antes de red, polling parcial
  y rechazo ELF PASS. Proyecto hermano sinGit; snapshots de fuentes en build/.
- USB-KBM: commit87b15c7. Marker unificado /data/usb_kbm.running, legible0644.
  Garlic comprueba aun con handles abiertos, los cierra y libera eventos. El marker
  NO es handshake: no activar puente simultáneo con entrada nativa.
- CRT: generador revisado elimina parches automáticos y cambios implícitos de jail;
  exige pinSDK573b4a0... y árbol limpio. No modifica el SDK descargado. Conserva
  __kernel_init y elevaciones VDA explícitas: no equivale a «sin escrituras kernel».
  Tests de pin bajo python-O PASS; buildersRAW rechazan optimización para conservar
  invariantes. ELF rechazado por ambos sendersRAW, incluso renombrado.bin.
- KBM108tests676checks + helper/contrato +3tests de policy PASS. ELF de servicio
  247256B y probeELF183888B compilados; NUNCA ejecutados. Loader independiente pendiente.
- InventarioRAW5185B sí ejecutado, sin open/claim/detach: teclado04b3:3025,
  HIDboot1; mouseLenovo17ef:6019,HIDboot2. Ambos endpoint0x81,interrupt,maxpacket8.
- PR06: seis requests1.27 sin errores, fixtures originales restaurados/verificados.
  Dos trazas unidas por ID exacto y reconstruidas. Repetitivo conservaK2; en el
  impredecible fallback47.652ms/token frente a umbral43.246ms. Una muestra/celda y
  textos estocásticos distintos NO son A/B; no promover perfil. Nota en docs/bench/.
- GitHub: cuenta robcqm-bot autenticada; no fork, push ni PR. Los nuevos commits
  usan su noreply público. Se corrigió sólo nuestro último commit que heredaba
  identidad del autor original. Futuras contribuciones partirán de upstream limpio.

## D. P1 abierto y decisiones

El usuario confirmó bloqueo de menús tras secuencias de actualización remota.
Klog privado build/klog-ui-lockup-1.26.log (65464B) muestra ShellCore bloqueado
31s en sceLncServiceKeepAlive y Syscore esperando AppStateLock en ProcessExit,
retenido por KillApp/tid18737; ShellUI NPXS20001 aparececrsh1. Garlic seguía
RUNNING y HTTP200. No se aisló cuál llamada de close/prepare/BGFT/launch lo inicia.

CLOSE/INSTALL/LAUNCH/CLEAN están deshabilitados tanto en CLI como dispatch nativo.
No usar binarios viejos para saltar la guarda. La antigua comprobación de close
sólo acreditaba cambio de foreground, no terminación de proceso/locks. Tampoco
HTTP200 ni entry-probe inmediatamente después prueban salud posterior de ShellUI.

El propietario reinició, instaló1.27 manualmente y confirmó teclado/mouse; luego
se retiró y autorizó continuar. Sin preguntas pendientes. No hacer ensayos que
necesiten su recuperación física. Captura posterior de arranque manual:65691B,
sin mensajes AppStateLock/KeepAlive frozen en ese buffer; HTTP200/OpenAPI1.27.
Es observación de esa corrida, NO resolución del P1. No repetir mutaciones.

Firmware observado0x13508001 elige nominalmente tablaSDK0x13500000; eso no valida
los offsets por sí solo. No enviar ELF a9090. Requiere loader compatible y proceso
independiente; puente residente no desplegado ni soporte systemwide confirmado.

## E. Artefactos

- build/releases/Garlic-LLM-1.27-native-usb.pkg:41156608B; instalada, SHA256
  a6c484805caf094982c6252e9558f450e96d4db1890938d3c4783c5055916670.
- build/releases/Garlic-LLM-1.28-keyboard-shortcuts.pkg:41156608B; sólo compilada,
  SHA256345ca10256b5c95c0fe564e52cac033afc6b66009af3e61cf924be732981bc84.
- build/releases/Garlic-LLM-1.26-audit.pkg preservada; SHA256
  7e90b5751885daaa2d75de68750289874f590ca8f5a60d44c864602ca5ac1619.
- Rollback1.23full y build/rollback-1.24-src conservados. Modelos en models/ con
  manifest.json/SHA256SUMS. No borrar ni volver a descargar innecesariamente.
- Capturas privadas en build/diagnostics, logs klog/update/launch/policy; helper
  exacto usado1.26 en ps4-remote-update/build/hardware-1.26. Fuentes del helper,
  aún sinGit, en build/source-snapshots con manifest de hashes.

## G. Siguiente

1. Validar1.28 en consola cuando sea posible instalación manual: F2 mantenido,
   F11 abrir/cerrar manteniendo tecla, Esc y escritura posterior sin eventos residuales.
2. Investigar P1 por lectura de logs/código; preparar experimentos aislados con
   Klog anterior/durante, sin reactivar cadena hasta revisión y recuperación segura.
3. Loader independiente para puente, cesión exclusiva, desconexión/parada y
   restauración. No autorun ni parches por offsets adivinados.
4. PR06: perturbación de traza, comparación equivalente/muestras, distribución y
   térmica. Mantener K2fijo. LoRA sigue sin arena64MiB en9B+voz.
5. Auditoría contractual externa pendiente por cuota. Revisiones suplementarias
   fueron sólo lectura; parcial independencia en input_usb original, que escribió
   ese revisor. No consumir claves externas para reintentar cuota.
6. Contribuir sólo cuando esté listo: branch desde upstream22bb871 o posterior,
   whitelist de código/tests/docs públicas, nuevos commits. Nunca main local ni
   todo+s*.md, logs, modelos, credenciales, identificadores o rutas personales.

## H. Reanudar

PS4192.168.137.2: FTP2121, API8080, BinLoader9090, Klog3232. Debug744 rechazó.
Nunca conectar/cerrar vacío9090; sólo enviar payload revisado. No reposo/reboot
por software. D: no está montado (USB estuvo enPS4); no recrear carpetaGitUSB
faltante. No push autorizado mientras no esté lista la contribución saneada.
Leer esta nota y la skill garlic-llm-sesion; siguiente documento será s012.
