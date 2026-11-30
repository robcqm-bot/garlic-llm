# Lecciones aprendidas — GarlicLLM

Un anti-patrón por entrada: qué pasó, por qué, y la regla concreta que lo previene. Revisar al
empezar cada sesión (regla del proyecto, CLAUDE.md §3). Evitar duplicados; si una lección deja
de aplicar (herramienta reemplazada, proceso cambiado), borrarla en vez de acumularla.

## 2026-11-30 (s121) — Dato personal de dispositivo subido a un remoto público

**Qué pasó**: al documentar la instalación de garlic-chat en el teléfono del propietario,
escribí su IP LAN + puerto efímero de depuración inalámbrica (par IP:puerto completo, no solo
la IP) y el codename interno del modelo en `todo+s120.md` y `docs/design/plan-s121-salud.md`, y
los comiteé y pusheé a un fork público antes de que el propietario preguntara "¿no subió nada
personal?". (El valor real no se repite aquí a propósito — ver el commit reescrito `bf2f2dd`
si hace falta el detalle exacto de qué se corrigió.)

**Por qué**: documenté el comando que usé (incluye el host:puerto) tal cual, sin distinguir
"IP de diseño que sí debe quedar documentada" (la PS4, el PC) de "identificador de un
dispositivo personal de alguien" (teléfono del propietario). Las primeras llevan sesión tras
sesión en el repo a propósito; las segundas no aportan nada a la continuidad del proyecto.

**Regla concreta**: antes de `git push` de cualquier `todo+sNNN.md` / `docs/design/*` /
`docs/sesiones/*` a un remoto, correr `python pc/scrub_check.py` (hecho en esta sesión,
ver [[scrub-check-tool]]) contra los archivos tocados. Si marca algo, generalizar el texto
(quitar IP:puerto y codename; "Pixel" o "el teléfono del propietario" basta) antes de
commitear. La IP de la PS4/PC sola (sin puerto pegado) nunca es el problema — son las de un
dispositivo personal, y sobre todo IP+puerto o IP+codename juntos.

## 2026-11-30 (s120/s121) — Mensajes de commit multilínea en PowerShell

**Qué pasó**: `git commit -m @'...'@` (here-string de PowerShell) con el texto de un commit
largo falló con `Remove-Item on system path '/' is blocked` — un error que no tiene relación
obvia con el comando pedido.

**Por qué**: no se diagnosticó la causa exacta (probablemente algo en el pipeline de
sanitización del shell interpretando mal una ruta dentro del here-string), pero el patrón es
reproducible: here-strings largos con `git commit -m` en este entorno fallan de forma rara.

**Regla concreta**: escribir el mensaje de commit a un archivo en el scratchpad de la sesión
con `Write`, y usar `git commit -F <archivo>`. Nunca más `-m` con here-string multilínea en
PowerShell para mensajes largos.

## 2026-11-30 (s121) — Git Bash (MSYS) rompe rutas Unix absolutas pasadas a herramientas externas

**Qué pasó**: `adb shell screencap -p /sdcard/foo.png` y `adb pull /sdcard/foo.png ...` fallaron
porque Git Bash tradujo `/sdcard/foo.png` a una ruta de Windows (`C:/Program Files/Git/sdcard/foo.png`).

**Regla concreta**: anteponer `MSYS_NO_PATHCONV=1` a cualquier comando de `adb` (u otra
herramienta no-Windows) que reciba una ruta Unix absoluta como argumento, en esta shell.

## 2026-11-29/30 (s120) — Verificar el proceso que sostiene el lock, no asumir "ambiental"

**Qué pasó**: `api_run_test.c` venía fallando con "Permission denied" al enlazar desde s060,
documentado como "fallo ambiental de Windows". La causa real: procesos zombis de sesiones
anteriores (`api_run_test`, `lora_test_w15*`, `run_test_snap` de 2026-11-21/24) seguían vivos
y sostenían el `.exe` bloqueado.

**Regla concreta**: antes de aceptar un fallo de build como "ambiental"/conocido, correr
`Get-Process | Where-Object ProcessName -like "<nombre_del_exe>*"` y matar lo que siga vivo de
sesiones previas. Un "fallo conocido" que persiste sesión tras sesión amerita revisar si la
causa real nunca se cerró.

## 2026-11-30 (s121) — Al editar texto casi-idéntico en dos archivos, grep antes de asumir cuál

**Qué pasó**: dos `Edit` seguidos fallaron con "String to replace not found" porque el texto
("**Aceptación**: commit en `main`...") vivía en `docs/design/plan-s121-salud.md`, no en
`todo+s120.md` como asumí por el contexto reciente.

**Regla concreta**: cuando el texto a editar es genérico o podría repetirse entre documentos
hermanos (plan + continuidad), `grep -n` el string exacto primero y confirmar el archivo antes
de llamar `Edit`.
