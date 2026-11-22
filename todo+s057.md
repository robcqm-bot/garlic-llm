# todo+s057.md — continuidad autoritativa (cierre hardware)
Preparado 2026-11-21; cerrado 2026-11-22 America/Hermosillo. Sucede s056. Privado.

## C. Completado
Preflight: metadata instalada1.33, FTP responde y API cerrada. PKG1.46 preparado
porFTP con readbackhash; usuario instala/abre manualmente. SFO y hashcompleto del
app.pkg identifican1.46. API200; logfresco confirma que no cabe arena64MiB en9B+voz.
OpenAPI anunciaba1.34 porassetobsoleto, no identidad real de paquete.

Implementada1.47: marcador exactobyte1 selecciona arena16MiB y prueba opt-in del
par fijo chart-qa-real; el default64MiB se conserva. Producción lora_mv/lora_mvr
contra lora_delta_ref, decode1/prefill3, inputsdistintos/salidainicial/guards.
Falloambiguosubmit conserva scratch/factores y detiene arranqueCPU sin más compute;
resto de fallos también detienen antesAPI. PASS desactiva/libera factores.
OpenAPI recibe versión del build automáticamente. Review independiente corrigió
lifetime tras timeout y orden de declaraciones; ruta final sin bloqueantes.

Usuario instaló/abrió1.47 manualmente. SFO/OpenAPI1.47 y app.pkg SHA256
720b3f3cae730fae39b2b2fe37c2945634f80889ab4f767b7ec9c742fb4d364c coinciden.
Medido: arena16MiB reservada, stagingreal; GPU PASS32casos/458752valores,
max_abs0 contraCPU, gpu_ms58.504350 acumulados. API highwater13107456bytes,
used0/activenull/entriesvacías: reserva y reclamación reales. Healthidle.
Review de evidencia independiente concuerda con log/manifest/API/hashes.
Cleanup: marcador y parroot propios hash-checked retirados, ausencia confirmada.
Key/modelos intactos; APIpostcleanup idle/sinLoRA. Paquetes instaladores conservados.

## D. Límites y estado actual
Gates acotados de kernels y arena16MiB de validación superados en esta consola.
No afirmar HFforward/calidad/fullchat/100ciclos/concurrencia/vozactiva/ABtérmico.
TiempoGPU no es walltime ni overheadinferencia; max_abs0 solo para estos casos.
El proceso actual mantiene arena16MiB hasta salir. Sinmarcador, siguiente arranque
manual vuelve al default64MiB que no cabía en perfil9B+voz; no se cambió producción.
Host1.47:27/28PASS porlockexeapi_run; alternativo987/0. Probe13checks/0 ybuild
ELF/oelf/eboot/PKGPASS. Warning signed/unsigned preexistente lora.c:82.
Sin CLOSE/INSTALL/LAUNCH/CLEAN remotos ni BinLoader; cuarentena siguevigente.
Tamaños de5modelos remotos comprobados; no rehashremoto de modelos en este sprint.
ClaveAPI antesausente generada/verificada, solo enPS4 ybuild/hardware-s057/api-key.txt.
No imprimir/commitear. USB D:/GarlicLLM/garlic-llm ausente; sin sync/publicación.

## E. Artefactos
Detalle docs/PS4-LORA-VALIDATION.md; receipt docs/validation/ps4-preflight-s057.json.
Raw en build/hardware-s057/: after-1.47/data_ps4ai_log.txt, observed-1.47.json,
cleanup-1.47.json, after-cleanup.json, validation-1.47-preparation.json,
tests-1.47.log y build-1.47-final.log. Receipt conserva hashes; raw/key ignorados.
Pair real conserva hashes s056. PKG1.47 instalado41222144bytes/hash§C.
PKG previo43708819 quedó supersedido, no instalarlo. Histórico1.46/1.33 enreceipt.

## G. Siguiente
Valoración de rumbo conservada por petición de commit del propietario en
docs/design/2026-11-22-rumbo-lora.md: memoria operativa, generación completa,
candidato útil, hot-swap repetido y después catálogo; sin cambiar IDs del backlog.
Siguiente sprint: perfil de memoria de producción controlado y evaluaciónretenida
si se solicita. No inferir mejora coding de este chartQA ni activar/desplegar por
el PASS del probe. Mantener Gates de estabilidad/rendimiento/calidad separados.
No repetir ensayo/restart solo para acumular PASS; no quedan temporales propios
pendientes de cleanup. CuarentenaAppMgr/BGFT no levantada por esta medición.

## H. Cierre y reanudar
Sucedido por s058 (2026-11-22): host 1.48 listo, hardware pendiente; continuidad en todo+s058.md.
Aprendizaje reconciliado en nota de validación: budget no prueba
reserva, preferir hashdeartefacto frente a metadata obsoleta y no reciclar buffers
tras GPUtimeoutambiguo. Se conserva harness reutilizable y versiónOpenAPI inyectada
porbuild; no nueva skill. Estrategia siguiente: medir perfiloperativo y calidad por
separado del kernelprobe. Sin automatizaciones de cierre.
