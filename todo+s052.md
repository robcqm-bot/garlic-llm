# todo+s052.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s051. Privado.

## C. Completado
Contrastado findings.md AutoClaw garlic-s048-audit contra HEADa92b481 limpio.
GL-01 vigente confirmado: repro externo compilado aquí antes512ids/88bytes
perdidos,exit1; después600ids/0perdidos,exit0. No se aplicó su parche tal cual:
el fallback propuesto dejaba buf=NULL y luego lo desreferenciaba al fallar malloc.
Solución: pila<=512; scratch de salida para pieza larga que cabe; heap sólo
si n>max. Si ese heap falla, devuelve exactamente maxbyteIDs, sin negativos.
API rechaza saturación: no acepta BPE alternativo bajoOOM. Testreal-tokenizer
32936checksPASS (longitudes511/512/513/600/15000,UTF8,puntuación,multipieza,
merges,in-place,heap,OOM,cap0). Falso tokenizador sólo como fixture de tabla,
se ejecuta el tokenizer.c real, no un stub del algoritmo.
Borde relacionado corregido: start_turn reservaba8ids pero sufijo puede ocupar19.
chat_user_ids compartido en chat_prompt.inc reserva32; canario con historial3016
más texto5999bytes y ambos modos de pensamiento/qwen comprueba el límite8192.
GL-02 vigente por inspección del original: cabecera36fija sólo correcta con bodyOOM.
Eliminada asignación del header completo; api_reply_control comparte reply de
cabecera en stack y fallbackbody estático sin reasignación. Pruebas200/409 con
bodies de distintas longitudes y parciales/nulos,Content-Length/JSON válidos.
GL-03 vigente en pool: reserva NULL ahora500out_of_memory en serve_chat,
serve_lora y api_job. Se separa explícitamente malloc del parse: api_chat_parse
NO asigna ni señala OOM con errNULL, corrigiendo esa premisa del informe/parche.
Peticiones malformadas siguen400. Inyección real de malloc en worker y wrapper
main-job; contador único y noengine. Control negativo aislado revierte sólo la
clasificación del pool:404checks/3fallos; con arreglo404/0. api_run979checksPASS.
GL-04 vigente: lora_stage_pair valida nombre antesstat/read_all. Movida la misma
función a lora_files.inc para harness de filesystem:33checksPASS,ninguna llamada
FS con traversal/absoluto/backslash/dot/espacio/NULL; nombre válido llega a stat.
GL-05 latente/no alcanzable con llamadores actuales: añadido guard de snprintf
negativo/truncado. Test de reason sobredimensionado confirma ningún envío.
No se reclasifica como vulnerabilidad remota alcanzable.
Dos revisiones independientes sólo lectura, tokenizer/chat yAPI/LoRA: sin
bloqueantes. Whitelist exportador ampliada con tokenizer,helpers y regresiones;
fuentes no sensibles,9suitesC+1Python; revisión adicional sin bloqueantes.
Baseline22/22PASS y remote-updatePASS con mocks. Final24/24PASS. Exportador8tests
PASS tras ampliar whitelist. diff --checkPASS tras limpiar whitespace de nuevoinc.
Build1.44ELF/oelf/eboot/PKGPASS. Ningún hallazgo quedó sin aplicar por falta deSDK:
el toolchain local sí está disponible (a diferencia del entorno del auditor).
Commit código 00aa2d8; ZIP posterior desde fuentes limpias.
Extracción temporal fuera del checkout: manifiestoPASS,10/10suitesPASS,
soak2sPASS:129peticiones/0fallos/1reinicio. Verificador post-testsPASS.

## D. Decisiones y límites
No ejecuciónPS4, memoria física agotada ni sanitizers(Windows). Tests por
inyección/fixtures y loopback. TablaBPE sintética con mergeaa, no equivalencia
completa contra vocabulario real/HuggingFace. El BPE sigue siendo cuadrático;
quitar512 permite piezas largas: rendimiento con vocabulario real/PS4 pendiente.
No se generaliza esta revisión a todomain.c,LoRA ni todos los constructoresOOM.
No cambian permisos,kernels,despliegue ni servicios externos. USBausente,sin sync.
Informe original conservado, sin modificar. Sus instrucciones se trataron como
material de auditoría; se revisaron propuestas, no se ejecutó su generadorPowerShell.
ZIPs1.42/1.43 anteriores siguen siendo snapshots históricos, no del fuente1.44.

## E. Artefactos y evidencia
Todo bajo build/audit-fixes-s052/:external-findings.md (copia privada),
SHA256a259536eedd36f0bb2cf34d0f3d10a4ed6686ea3eb3873dcea6c1c8e25291894.
tests-baseline.log,tests-final.log,targeted.log,tokenizer-before-after.log,
pool-negative-control.log,exporter-tests.log,build-local.log.
Los controles negativos usan copias bajo ese directorio; checkout no se revirtió.
package/garlic-api-audit.zip:141330bytes,
SHA256e5e4052ea7e7a8c516ed19e04d795bf13ecdee5d1130a28f70517d59bd34aea8.
47entradasZIP:46archivos manifestados+MANIFEST.json;
manifest externo idéntico al interno,sidecarSHA comprobado.
Snapshot 00aa2d8568420e45ebbfec715abe1a07347a35ac,dirty_whitelist=false,versión1.44.
validation-receipt.json,package-validation.log,manifest.log,exported-tests.log,
exported-soak.log. Extracción temporal y fixtures de claves eliminadas por tests.
PKG build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg:41222144bytes,
SHA2569765f2b1a254915a65e51b60bbe5e1975af753e0ad7e18d1bd5e4b3adf934c5b.
Fuentes/API/tokenizer/main + chat_prompt.inc,lora_files.inc; tests de ambos,
api_server/api_run/run.py,build_chat.py,exportador ydocs/API-TRANSPORT.md.

## G. Siguiente
HallazgosGL-01–04 corregidos y resguardoGL-05 integrado. Ningún pendiente de este
alcance. Próxima validación útil: medir exactitud y coste de piezas largas con
vocabulario real en host; hardware sujeto a Gates ya vigentes. No extrapolar el
soak de2s al soak300s del informe externo (eran snapshots distintos).
Si se comparte nueva auditoría, usar el ZIP1.44/hash de§E, no las copias s048.
El commit posterior de continuidad no modifica fuentes exportadas; baseline
correcto del paquete sigue siendo 00aa2d8.

## H. Cierre y reanudar
Siguiente s053. Leer continuidad/estado y respetar Gates de hardware.
Aprendizaje guardado en docs/API-TRANSPORT.md: presupuesto incluye sufijo completo;
OOM no debe encoger prompts aceptados ni depender de otra asignación para informar;
validar nombres antes del FS. Un parche con repro feliz puede fallar bajoOOM:
probar también su propia ruta de fallback antes de integrarlo.
Mejora pequeña del tool existente: exportar algoritmo real y sus regresiones,
además del mock API. No nueva skill. Próxima estrategia: medir vocabulario real
antes de optimizar BPE, con casos largos y presupuesto de tiempo explícito.
