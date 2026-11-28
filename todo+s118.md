# Continuidad s118 — Salida a Home verificada (teclado), diagnóstico de regresión del mouse y 1.75 con observabilidad de entrada; diseño + esqueleto garlic-chat (Android)

Fecha: 2026-11-28
Commit base: `b5c24d4` (`main`), commits s118: `1666208` (garlic-llm) y `1e589b0` (garlic-chat, repo nuevo)

## Estado de arranque (Medido)

- PS4 en línea con **`1.74` ya instalado y corriendo** (el endpoint `/` reporta `version: 1.74`; uptime ~52 min con pools frescos; `/health` idle). La instalación pendiente de s117 quedó hecha por el usuario.
- Worker nocturno **pausado con checkpoint**: `412/604` tareas (`pid 5788` muerto; `status.json` congelado a las 11:41 local; bloques H `44/183` y J `0/53` pendientes).
- Suite host: `105/105 tests passed` (`build/hardware-s118/host-suite`).

## Salida limpia a Home: verificación por teclado (`Medido` por reporte del usuario)

- El usuario confirmó que mantener `0.6 s` `Win`/`Pause` **sale limpiamente al Home sin pantalla azul** (la ruta `sceSystemServiceLoadExec("exit", NULL)` de `1.74` funciona).
- La línea `ps_button: clean exit...` no aparece en `/data/ps4ai_log.txt` ni `_prev.txt`: el log rota en cada arranque (`ps4ai_log_prev.txt` retiene solo la sesión anterior) y la sesión del exit fue rotada por los relanzamientos posteriores. Evidencia = reporte directo del usuario (`1.74` funcionó).

## Diagnóstico de la regresión del mouse (`Medido`/`Hipótesis`)

Síntoma del usuario: el exit por **clic central del mouse** dejó de funcionar tras el freeze/pantalla azul de `1.73` (con `1.72` funcionaba bien).

- **Causa estructural 1 (`Medido`, diff `44b8999..b5c24d4`)**: `1.72` disparaba por **flanco ascendente instantáneo**; `1.74` exige **hold continuo de 0.6 s**. Un mouse que emite pulsos cortos (o el usuario clicando en vez de sosteniendo) nunca acumula la ventana.
- **Causa estructural 2 (`Hipótesis`, no confirmada en consola)**: tras el incidente de freeze, `sceMouseOpen` tuvo éxito (`native mouse: opened 460032` en t=48.1 de la sesión actual, una sola línea → sin fallos de lectura logueados porque eran **silenciosos**) pero el servicio del sistema puede haber quedado gris: lecturas sin muestras (`n=0`) o fallos de read/open silenciosos dejan el mouse muerto sin rastro en el log. Un **reinicio completo de la consola** es el primer remedio.
- La app no consumía `middle_pressed` en la UI (sin interferencias), y `/data/usb_kbm.running` + `/data/garlic_ps.running` están ausentes (entrada nativa activa, ruta LoadExec correcta) — descartadas por FTP.

## Cambios en `1.75` (commits `1666208`)

- [chat/ps_client.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/ps_client.c):
  - Ventana de gracia de **0.15 s** en el hold (los mouses que sueltan el bit por un frame mantienen la medición; un clic accidental aislado sigue sin disparar).
  - Diagnósticos: `ps_button: hold in progress 0.3s`, `hold aborted after N ms` (≥0.3 s), y `LoadExec refused, exit re-armed` si la llamada falla (antes el latch `exit_sent` era irrecuperable).
- [chat/input_usb.c](file:///G:/Dev/Projects/GarlicLLM/garlic-llm/chat/input_usb.c): logging acotado (cada 10 s por episodio) de fallos de open/read de teclado y mouse (antes silenciosos) + beacon `opened but no live samples for 15s` (delata el device muerto bajo handle, caso freeze).
- Versión `1.75` en `build_chat.py` y `openapi.json`. Suite host `105/105`. PKG `41,746,432` bytes, sha256 `3f904e7131d8812bdc0813f47ce7c6ff82bb34f1ed04449cb6bf2447eebee24f`, en `/data/pkg/Garlic-LLM-1.75.pkg` (`remote_bytes` verificado).

## garlic-chat — diseño + esqueleto Android (commit `1e589b0`, repo nuevo `GarlicLLM/garlic-chat`)

- Decisiones (elegidas por omisión de respuesta; el usuario pidió "muy segura" y "chatear directamente"): **perfil LAN directo endurecido** (sin dependencia del PC) con proxy TLS en el PC diseñado para v2; alcance v1 = chat + historial.
- Implementado: Compose/Material 3 + MVVM, OkHttp+`okhttp-sse` (streaming), Room+SQLCipher (historial cifrado), `SecretStore` AndroidKeyStore AES-256-GCM (API key + passphrase), bloqueo `BiometricPrompt`, `FLAG_SECURE`, `allowBackup=false` + reglas de extracción, `network_security_config` que prohíbe cleartext salvo `192.168.137.2`, dependencias solo reputable (Square/Google/Zetetic), cero analítica, permiso único `INTERNET`.
- **Esta máquina no tiene SDK/Gradle/Java**: fuentes completas sin compilar; el primer build valida en Android Studio (documentado en [README.md](file:///G:/Dev/Projects/GarlicLLM/garlic-chat/README.md)).

## Pendiente (en orden)

1. **Usuario**: reinicio completo de la consola (no solo relanzar la app) → instalar `/data/pkg/Garlic-LLM-1.75.pkg` → probar exit con mouse (hold `0.6 s` clic central) y revisar `ps4ai_log.txt` para las líneas nuevas (`hold in progress` / `no live samples` / `open failed`).
2. Según el log: si `no live samples`/`open failed` persiste tras reinicio → problema de servicio del sistema/USB (probar otro puerto/cable); si `hold aborted after ~30-50 ms` con pulsos → la gracia de 0.15 s ya lo compensa; si nada se loguea al mantener → el bit `mouse_buttons & 4` no llega (inspección de `input_map_mouse`).
3. Reanudar `run_overnight.py` (192 tareas restantes, `~1.9 h`) cuando `1.75` esté instalado y estable.
4. Compilar `garlic-chat` en Android Studio cuando el usuario disponga; reportar errores de primer build si los hay.
