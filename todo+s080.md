# todo+s080.md — continuidad autoritativa
2026-11-25 America/Hermosillo. Sucede s079. Objetivo autónomo activo.

## Dirección vigente
Continuar el backlog. Otro modelo investiga LoRAs; no ampliar aquí búsquedas,
prompts ni backend visual. Los gates de runtime4B1.19 y FS concurrente4B1.20
ya están cerrados. El propietario instaló4B1.21 y confirmó después el cierre y
reapertura manual solicitados. No volver a pedir esas acciones para este ensayo.

## PR-63: registros entre arranques
Nuevo núcleo C99 chat/kv_fs_recovery.{c,h}, con FS inyectable y adaptador nativo.
Cuatro fronteras seleccionables: escritura de next, fsync de next, rename sin
fsync final de directorio, y fsync final de directorio. Cada preparación crea
un directorio exclusivo privado, sincroniza el padre y establece primero una
baseline old sincronizada (archivo y directorio). No adopta directorios existentes.

Registros4096B: KVRP, esquema, frontera, epoch, runID16B, SHA256 y patrón exacto.
El verificador solo lee, comprueba EOF y compara todos los bytes regenerados.
Current ausente/corrupto nunca pasa. No hay reparación, fallback, GC ni limpieza
nativa; incluso una preparación fallida conserva su experimento para diagnóstico.

Flag /data/garlic_kv_recovery.txt de exactamente35B:
P/V +32hex minúsculas +frontera1..4 +byte de esquema1. Una frontera por arranque,
antes de GPU. El flag serial/concurrente es independiente y está ausente.
Versiones9B1.56 y4B1.21. No se habilita KV ni se promueven KvFsCaps.

## Herramienta y pruebas
pc/kv_fs_recovery_campaign.py crea un plan offline nuevo, codifica registros y
SHA de forma independiente, genera flags y recoge evidencia acotada. Valida
esquema, tipos, máscara, frontera, backend POSIX e identidad. Comparar exige
acciones prepare/verify distintas ligadas al mismo plan. Nunca sobrescribe
salidas; reinicio declarado por operador se distingue de prueba independiente.
Durabilidad/caps siempre false; gate PENDING_HARDWARE.

-694 comprobaciones C: fallos de cada operación, corrupción/truncado/oversize,
 IDs, lectura real host, colisión de propiedad y ENOSYS Windows al fsync padre.
-5 casos Python: matriz de estados con oráculo independiente, datos forjados,
 duplicados, mezcla de planes y rechazo de overwrite por CLI.
-Suite84/84 y API independiente1047/0. Tras fortalecer el oráculo, targetPy5PASS.
-StrictC99 host/OpenOrbis y ambos paquetes compilan. Sin dependencia nueva.

## Medido en PS4: frontera4, app relaunch
RunID:40a20544c4b0c24784459a7edeaefe00.
Directorio:/data/garlic-kv-recovery-40a20544c4b0c24784459a7edeaefe00-4.

Prepare: máscara4094, baseline_synced=true, current=NEW, next=MISSING, error0.
API confirmó1.21/Qwen3.5-4B/idle. Se cambió P a V solo tras comprobar los bytes
exactos del flag propio. El propietario cerró/reabrió la app y activó la API;
confirmó explícitamente esa acción. Verify: máscara0, baseline_synced=false,
current=NEW, next=MISSING, error0, observaciónPASS. Dos inferencias exactas
posteriores pasaron, finish=stop, sin U+FFFD, API idle y sin LoRA activo.

Comparación inicial con evento unspecified conservada. La nueva
compared-operator-confirmed.json declara app_relaunch. No se midió reboot ni
power loss. Receipt público:docs/validation/native-fs-recovery-4b-121.json.

## Privacidad y archivos conservados
FTP LIST/data muestra el directorio0700, pero CWD/NLST y SIZE de current fueron
rechazados501/550. Permisos es una explicación plausible, no una causa confirmada
por errno. NO existe lectura SHA por FTP del registro; sí comparación nativa
completa. Esto es distinto de la lectura SHA completa del paquete, que pasó.
No se cambiaron permisos ni se usó CLEAN remoto.

El experimento privado y su current conocido de4KiB quedan intencionalmente
retenidos. No declarar limpieza completa ni borrar sin lectura y propiedad
verificables. El flag propio originalmente ausente se retiró tras guardV exacto;
la ausencia quedó verificada. Ownership:build/hardware-s080/recovery-ownership.json,
restored=true y experiment_retained=true.

Un relanzamiento conserva la caché del OS. Logs y arranque también escriben/
sincronizan, pudiendo vaciar datos sucios. La frontera señala la última mutación,
no una ventana de crash garantizada. Solo frontera4 está medida en consola;
variantes con cierre limpio no sustituyen un ensayo de pérdida de energía.

## Paquetes congelados
4B1.21:41,156,608B, SHA
97cd40d198fcd57a48b6c53c2f7b48ea4805fe85f101b9ef97352ba9ec674f88.
/data/pkg/Garlic-LLM-4B-1.21.pkg, lectura SHA completaPASS, instalado.
9B1.56:41,353,216B, SHA
e64eb34b53ad220b013e1699867241c3a202072753d8cad5aea072775d1d6319.
Solo build/hardware-s080/Garlic-LLM-1.56.pkg; no instalado/medido. build/chat ahora9B.
Manifest de fuentes y paquetes en build/hardware-s080; conservar congelados previos.
CLOSE/INSTALL/LAUNCH/CLEAN y9090 siguen en cuarentena. No --upload ni push.
No tocar docs/audit-2026-11-21/ ni imprimir claves. DOCX congelado intacto.

## Cierre y próximo ajuste
Aprendizaje: rechazo de acceso FTP no equivale a archivo ausente. Los registros
privados se verifican desde la app sin debilitar permisos. Se separaron relaunch,
reboot y pérdida de energía, además de caché OS y persistencia de almacenamiento.
El tool determinista evita mezclar IDs/etapas; un mismo paquete admite P/V y las
cuatro fronteras. No hace falta otra skill ni dependencia.

Próximo: backend POSIX acotado para el journal y publicación/recuperación en un
namespace desechable, con caps de producción bloqueadas. El protocolo de crash/
power necesitará correlación externa y acciones físicas del operador. No simular
un corte cerrando FTP. q3/sensores/USBKBM y demás DOCX conservan sus gates previos.
