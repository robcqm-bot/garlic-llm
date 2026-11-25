# todo+s078.md — continuidad autoritativa
2026-11-25 America/Hermosillo. Sucede s077. Objetivo autónomo activo.

## Dirección vigente
El propietario busca modelos/LoRAs en paralelo con otro modelo. Este agente sigue
el backlog: no más búsqueda ni experimentos de prompting ahora. Preferencia por
modelos menos restrictivos conservada; no confundir uncensored con calidad/sin sesgos.

## PR-61 — runtime4B validado físicamente
- Propietario confirmó instalación de /data/pkg/Garlic-LLM-4B-1.19.pkg y arranque
  con API. Verificado1.19/Qwen3.5-4B/64MiB/idle. Modelo fuente y transferencia
  completados en s077. No volver a pedir instalación de esta versión.
-4smokes exactosPASS: echo, aritmética, Python y México. stdoutWindows mostró
  acento mal, pero JSONguardado/codepoints exactosPASS y0U+FFFD: no es fallo delmodelo.
-100ciclos base->ruvllm-coding-4b->base,300generaciones+1referencia. APIidle por
  frontera, refs0, salida base restaurada y deltaadaptado repetible en todos.
  GPUdispatchprefill/decode positivos100/100. Reserva3,014,912B, usada0 al desactivar.
  Al inicio había entryready precargada3MB sin active; no confundir con LoRA aplicado.
  Últimos20samplesflex396,361,728B constantes, deriva0.
-Fixture sintética s078-zero-wgu64: rank64,wgu18432x2560,24capas, delta0.
  Estimación previa64,487,576B coincide conbin. ConsumidorC coníndice4B:24bloques y
 442,368valoresceroPASS. Native reserva64,487,680B y conserva salida base.
  Intentar3,014,912B adicionales falla409 por presupuesto(restan2,621,184), deja
  activo/salida intactos. Luego libera todo y permiteadaptador pequeño otra vez.
  Primer intento de harness esperaba textoallocator; el nativo dijo budget(ambos
  son rechazo correcto). Registroincompleto conservado; rerun corregidoPASS.
  Fixture remota propia retirada trasSHAcompleto y ausencia; archivosusuario intactos.
  HWM final64,487,680 persiste aunqueused0: no exigir mark3MB en un rerun de este boot.
-Receipt público docs/validation/native4b-119-runtime-validation.json, raw/artifacts
  build/hardware-s078. Esto valida runtime/memoria, NO calidad amplia de experto ni
  toda aritmética no-cero de rank64. No ejecutar ahora baterías de búsqueda.

## Regresión host y corrección pequeña
- Fullinicial78/79: PermissionErrorWinError5 al limpiar independent.exe temporal
  del selftest mock. Causa del lock exacta no confirmada; no fue fallo de inferencia.
- pc/coding_battery.py fixture_directory: reintenta SOLOcleanup del TemporaryDirectory
  que creó, hasta6intentos (1.55s), SOLOPermissionErrorWindows. No repite tests,
  no ignora fallos persistentes ni otros errores.4tests conlocks inyectadosPASS.
- Mock8patches realPASS y suite FINAL80/80, build/host-s078-final.log.
  APIstandalone1047/0 en build/hardware-s078/api-standalone.log.
  Temporal fallido propio eliminado con rutaresuelta bajoTEMP yreadonlyGit manejado;
  no borrados generales. No cambió runtimeC ni builds de paquetes.

## Próximo backlog: FS y demás gates
4B cargado y estable: gate de backbone/arena/lifecycle cerrado, no pendiente.
FSsyscallprobe4B NOcorrió en este boot(sinopt-in; sinlíneas de probe). El9B1.54
había aceptado syscalls; eso no prueba atomicidad ni durabilidad por pérdida de
energía. Próximo: observador concurrente y protocolo de recuperación/durabilidad
acotado, sin habilitar persistencia nativa ni simular power-loss con FTP.
q3s/sensores/USBKBM siguen conforme a evidencia/gates. No ampliar GGML ahora.
CLOSE/INSTALL/LAUNCH/CLEAN y9090 siguen cuarentena. No push. No tocar
 docs/audit-2026-11-21/ ni imprimir claves. DOCXcongelado intacto.

## Cierre y aprendizaje
Guardadas diferencias entre activeNone/entryready/used, y HWM vs memoria viva.
Mejorado cleanup determinista por fallo real; no nueva skill ni dependencia.
Próximo ajuste útil: medir FS de verdad con observación concurrente, manteniendo
separado lo que permite hacer fsync de lo que sobrevive a un corte de energía.
