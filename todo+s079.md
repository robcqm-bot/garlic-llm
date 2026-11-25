# todo+s079.md — continuidad autoritativa
2026-11-25 America/Hermosillo. Sucede s078. Objetivo autónomo activo.

## Dirección vigente
Continuar backlog; otro modelo busca LoRAs. Gate runtime4B1.19 ya cerrado en
s078: no volver a pedirlo ni repetir 100ciclos sin motivo. No ampliar búsqueda,
prompts ni backend visual. No push ni cambios al DOCX congelado.

## PR-62 — observador FS concurrente opt-in
Núcleo C99 nuevo chat/kv_fs_observer.{c,h}: registros64KiB con epoch, tamaño,
SHA256 y patrón; lector real concurrente,128reemplazos y handshake por publicación.
Cuenta faltantes, inválidos, retrocesos y actividad durante fase escritora.
Control negativo2reemplazos elimina current y exige que lector detecte hueco.
Solo control completo/limpio permite la observación128. Directorios exclusivos
privados /data/garlic-kv-fs-observer-control y /data/garlic-kv-fs-observer.
No toca namespaceKV ni habilita persistencia/caps. Cleanup solo tras join;
joinfallido retiene contexto/directorio por posible lector vivo. Máximo4096reads,
5000pausas solicitadas1ms por wait; I/O y join sin timeout duro: no prometer5s.

Flagexacto /data/garlic_kv_fs_probe.txt: byte1=serial previo, byte2=serial+control+
observador; ausente/malformado=sinprobes. Se ejecuta antes GPUinit. Serial requiere
fsyncdir aceptado; aceptaciónsyscall no prueba durabilidad. JSON completo conservado
por logger dinámico. Herramienta pc/collect_kv_fs_observer.py requiere una línea de
cada clase, esquema/tipos/counters/backendPOSIX estrictos, recalcula verdicts y
rechaza duplicados/hostWindows. durability_verified/capabilities_promoted false,
gate PENDING_HARDWARE siempre. Protocolo/limitaciones en docs/KV-FS-PREFLIGHT.md.

## Hallazgos y validación host
MoveFileEx con share-delete falló realmente error5 en replace110/read325 sin
faltantes/invalid/retrocesos. Recibo observer-reproduce-0.log conservado; sustituido
por APIWindows documentada FileRenameInfoEx+POSIX semantics. No reintentar operación
ni unlinkfallback. MinGW oculta nombreenum por comparación _WIN32_WINNT maldimensionada;
clase22 documentada, sin falsear versiónOS. POSIXnativo mantiene rename existente;
pthread_create/join enlazan exports SDKlibkernel existentes; sin dependencias nuevas.
32checks host: hashesindependientes, corr/trunc/oversize/future/patrónmalicioso,
propiedad exclusiva, control negativo y observación real.10repeticionesPASS.
Suite inicial81/82 por ese reemplazo. Segundo intento81/82 por colisión introducida
al lanzar suite y repeticiones con mismo scratchfijo: EEXISTstep1,0lecturas. No es
fallo de visibilidad. Tests ahora usanPID;2procesos concurrentes32/32PASS cadauno.
4testscollectorPASS, rechaza ambos backendsWindows. APIStandalone1047/0.
StrictC99 host yOpenOrbisPASS; paquetes completos9B1.55/4B1.20compilan.
Regresión final82/82PASS en build/host-s079-isolated-final.log; sin fallos restantes.

## Artefactos y gate físico nuevo
4B1.20:41,156,608B SHA e2650c8cfd907c980dfca7e37f693b9e064d0ca4d4de96388fa7bffd1c453550.
En /data/pkg/Garlic-LLM-4B-1.20.pkg con SHA de lectura completa verificado.
9B1.55:41,353,216B SHA 0f041ee8890c257014ed895129659b16f4d3f236df42af2404effbd8cd8baa3d.
Solo local build/hardware-s079/Garlic-LLM-1.55.pkg. Ambos congelados en esa carpeta;
build/chat es salida compartida y ahora9B. Manifest tiene hashesfuente exactos.
No confundir con paquete4B1.19físicamentevalidado ni reemplazar congeladoss066.
Flag antes ausente, scratch3directorios ausentes; creado byte2 y verificado tras
staging4B. Ownership en build/hardware-s079/probe-flag-ownership.json. Tras medir,
restaurar ausencia SOLOsi sigue byte2; si cambió no sobrescribir. No borrar scratch
ajeno ni restos sin investigar ownership. Propietario confirmó instalación1.20; API verificó1.20/Qwen3.5-4B/idle.
No volver a pedir1.20: gate concurrente ya ejecutado y cerrado abajo.
CLOSE/INSTALL/LAUNCH/CLEAN y9090 en cuarentena por skill, sin --upload.
MedidoPS4: serial9pasosPASS/cleanup0; control2replaces,8reads,7durantewriter,
2transiciones,1missing deliberado,0otrosfallos. Positivo128replaces,341reads,
340durantewriter,128transiciones,last_epoch128,0missing/invalid/backwards/errores.
Cleanup0. Ningún resultado finito equivale a prueba universal de atomicidad ni
supervivencia a pérdidaenergía: durability_verified/caps_promoted siguenfalse.
Restaurada ausencia de flag SOLOtras confirmar byte2 propio;3scratchausentes.
Dos inferencias postprobe echo/arithmetic exactasPASS,stop,0U+FFFD,APIidle,sinLoRA.
Receipt público docs/validation/native-fs-concurrent-4b-120.json, rawsanitized en
build/hardware-s079/kv-fs-native4b-120.json. Logboot completo no publicado.

## Cierre y siguiente ajuste
Consolidado APIWindows correcta, exclusión que evita borrar ajeno y separación de
backendshost/nativo. Toolcollector determinista ahorra inspección manual, fixturesPID
evitan colisión entreejecutores. No nueva skill ni dependencia. 128replaces ya observadosPS4PASS. Siguiente: protocolo físico separado de recuperación/pérdidaenergía
antes de conectar persistenciaKV. q3/sensores/USBKBM conservan gatesprevios.
No tocar docs/audit-2026-11-21/ ni imprimir claves. DOCX SHA sin cambios.
