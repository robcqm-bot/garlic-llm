# todo+s012.md — continuidad autoritativa

2026-11-20 (America/Hermosillo). Sucede a s011. Nota privada.

## C. Completado

- Se retomó el cambio local pendiente del servidor HTTP y se empaquetó como
  Garlic LLM 9B 1.29, con la misma versión en APP_VER y OpenAPI.
- Medido en host: 13/13 suites, 1090 comprobaciones. El servidor de prueba
  usa TCP en loopback y una fachada Orbis. El actualizador remoto pasó su
  suite host, incluida la guarda de las cuatro operaciones en cuarentena.
- La revisión independiente estática detectó I/O de log bajo api_mu.
  Se movió fuera del mutex y se bajó el sondeo de hilos inactivos a 100 ms
  con la API apagada. Se volvieron a ejecutar las pruebas y el build completo.
- Medido en logs existentes: se confirmó la secuencia ShellCore KeepAlive
  congelado y espera de AppStateLock de ProcessExit, retenido por KillApp.
  El rastreo conservado no permite atribuir el inicio a una llamada concreta.

## D. Decisiones y límites

- Tres workers persistentes con recepción de hasta 20 s desde accept y
  envío de hasta 20 s por llamada. Un único trabajo de modelo/LoRA.
  Salud puede usar un worker disponible. La saturación de los tres workers
  admite cola del kernel, con recuperación tras liberar capacidad.
- Al apagar la API se cierra el listener y se cancelan recepciones en curso.
  Las solicitudes admitidas al enrutador pueden terminar. El FD de un
  trabajo de modelo se conserva hasta api_done.
- Gate de hardware pendiente. OpenOrbis compiló y enlazó, pero la semántica
  real de SO_NBIO, los errores sceNet y la salud concurrente siguen por medir.
  Ningún despliegue ni cambio de estado en PS4 en esta sesión.
- El incidente de HTTP durante inactividad y el P1 de ShellUI siguen abiertos.
  Persiste la cuarentena CLOSE/INSTALL/LAUNCH/CLEAN. La auditoría contractual
  externa de s011 sigue pendiente. El Modelfile adjunto quedó fuera del cambio.

## E. Artefactos

- build/releases/Garlic-LLM-1.29-bounded-http.pkg, 41156608 bytes.
  SHA256 b85300a31d3a2c170fbc357104401d979586fdd326698cce65ce60e58883b4e6.
- build/build-1.29.log y docs/API-TRANSPORT.md.
- Se conservó el PKG original 1.28 con atajos. El USB canónico no estaba
  montado. Sin sincronización ni publicación.

## G. Siguiente

1. Con recuperación física disponible, validar por instalación manual la
   1.28 según s011, luego probar 1.29. En 1.29 comprobar API por defecto
   apagada, activación, health durante un trabajo y una recepción incompleta,
   expiración, reapertura y continuidad de menús. Capturar Klog antes,
   durante y después. Mantener a mano los paquetes de rollback.
2. Para el P1, correlacionar las transiciones del helper con Klog y los
   recibos guardados. Preparar una sola transición por ensayo, con captura
   previa y posterior y condición de parada ante el primer síntoma.
   Cualquier ensayo con operaciones en cuarentena requiere revisión y
   autorización explícita con recuperación disponible.
3. Retomar loader independiente y PR06 de acuerdo con los gates de s011.

## H. Reanudar

Leer esta nota y s011 para puertos, guardas y política de contribución.
El siguiente documento será s013. Sin push a GitHub desde main local.
