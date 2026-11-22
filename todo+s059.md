# todo+s059.md — continuidad autoritativa (1.49 host; paquete/hardware pendientes)
2026-11-22 America/Hermosillo. Sucede s058. Privado. **EN CURSO**.
Objetivo completo intacto: proyecto/backlog y Gates, o agotamiento real de cuota ZCode.
GLM-5.3-Flash Starter implementa; Codex instruye/verifica/integra. Cuota desconocida;
ningun error1005 observado. No fallback silencioso ni objetivo completado.

## C. Verificado en host
- Contratos1.49: version9B1.49, 4B1.17 intacta, driver exige1.49 exacta+hash instalado;
  rechaza1.48 antes de mutaciones. 49tests independientes PASS (fbdbcf5).
- Perfil LoRA:9B16MiB; 4B64MiB NO medido; policy_budget vs presupuesto efectivo;
  invalido/noreserva deshabilitaLoRA sin impedirbase; activo fuerzaNORMALK0.
  Specfixed/adaptive conLoRA503 antes de tocar conversacion. Counters son dispatches
  planeados, no prueba de GPU completada. Evidencia historica1.48 en s058.
- Vida GPU: flag pendiente armado antes del submit real, solo fence observado limpia;
  errores ambiguos retienenplan/refs/buffers y llaman ruta fatal antes de cleanup.
  Corregidos API, arranque/tuning, vozASR/T3/S3G, Pythonborrow, spec_step y spec_load/lend.
  Fallos seguros pre-armado conservan fallback. Sin retry/recuperacion automatica.
- Codex ejecuto: API1030checks; testigo APIstream/spec1055 (incluye anteriores: NOsumar);
  init44extractos; spec_step17extractos; engine.c REAL+Orbis simulado30;
  voz97 (include real+fragmentos main); spec_load/lend56extractos. Todos0failed.
  Ambito CPU/orchestration, NO kernels/PS4. Los logs viven en build/hardware-s058/.
- Crosscompile PS4 real de engine.c/main.c perfil9B+GARLIC_SPEC exit0, fuentes estables
  antes/despues: cross-runtime-149/receipt.json y compile.log. No es PKG enlazado final.
- Revision independiente gpu-final-static/REVIEW.md: sin hallazgos nuevos excepto
  spec_load/lend entonces en curso; Codex verifico despues ese delta y56checks.
  Otros7hashes revisados coinciden; los2cambiados fueron main.c/engine_spec.inc.
- Sampling offline39332ba:47tests PASS69.485s, datasets186450 completos, informeatomico,
  aliases protegidos y argumentos vacios rechazados. Receipt tracking en
  docs/validation/sampling-campaign-2026-11-22-host.json. Sin recolector/campaña real.
- Censo PEFT406e06e:10configs pinneadas/hash/estimaciones verificados; ninguna elegible
  as-is en muestra acotada. Sin nuevos pesos ni recomendacion de utilidad.

## D. Estado actual verificado y Gates
- GLM Starter final package worker38224 TERMINALexit0. CodecKV e integracion engine
  terminados y revisados, commit fuente c085e592b0c5b1c667be452197e7668ea8c4ba33.
- Suite general32/33PASS; unico fallo ambiental al sobrescribir api_run_test.exe.
  Misma fuente en ejecutable nuevo:1030checks0failed. No afirmar general33/33medido.
- Paquete final1.49:41222144bytes, SHA256
  306fd69451baafa2f885b36edd8cfd806f1f991816a883801b310619db812e20.
  88inputs congelados verificados; SDKvalidate/extract todos exit0; SFO/OpenAPI1.49,
  policy_budget y eboot con guardMTP final comprobados independientemente.
  Receipt: docs/validation/lora-production-1.49-host.json.
- FTP/API disponibles2026-11-22T20:15:14Z. API autenticada1.47 idle, registro vacio,
  budget16MiB, sin policy_budget. Cinco marcadores/config de arranque ausentes.
- Stage FTP completo2026-11-22T20:23:53Z, lectura completa con SHA/size iguales:
  /data/pkg/Garlic-1.49-306fd69451ba-29015989.pkg.
  NO instalado remotamente. Pregunta al propietario: instalar viaGoldHEN/abrir/API L3.
- CLOSE/INSTALL/LAUNCH/CLEAN remotos en cuarentena; NO9090/ELF/payload.
  No inducir fallosGPU. Tras instalacion manual verificar hash instalado y version,
  ejecutar pc/validate_lora_generation.py con receipt real s056 y hash final.
- Gates pendientes: reserva real produccion1.49, base->adaptador->base completo
  (2prompts/6respuestas,T0seed17,stopnatural,restauracion), calidadheldout,100ciclosPS4,
  LoRAxMTP,UI/voz y performance. Probe1.47 NO cierra estos Gates.
- Paquetes anteriores1.48fe5f y1.49f09e/fb31 obsoletos; nunca instalados.
- KVcodec solo framing/identidad; P1-03 sigue pendiente. No iniciar campaña186450requests.
- docs/audit-2026-11-21/ del propietario preservar/excluir. USB ausente, no recrear.
- No jobs GLM vivos conocidos, no cuota1005 observada; no cambiar a Individual/Codex
  para implementacion. Continuar GLM Starter tras handoff conforme objetivo autorizado.

## H. Aprendizaje/estrategia
Flag GPU es contrato de todo callgraph, no enforcement universal. Cambiar retorno del
callee obliga probar la rama de fallo del caller (s3g_load -1+pending antes de kv_return).
Geometria kv_hi se verifica en fuente: spare/uppercontext, no pesosLM por suposicion.
Preservar test realengine+SDK simulado como regresion reutilizable; sin nueva skill.
ContratoKV rev3 liga tokens/posiciones+modelo/config/adaptador, registro fiable y lease;
checksums autoafirmados no prueban compatibilidad/autorizacion. Journal tiene commitpoint
preciso: swap publicado sinCOMMIT no se reetiqueta incompleto. Etapas pequeñas, sin
reducir criterios finales. Coste campaña: techo22672320tokens salida/186450requests,
no volumen/duracion medidos; presupuestar antes de recoger. Skills de despacho ya
mejoradas (perfiles aislados, clasificacion); no duplicarlas ni crear automatizaciones.

Actualizacion suite estable: general32/33PASS (codex-general-final.log); unico fallo
PermissionDenied al escribir build/api_run_test.exe. MISMAfuente compilada a salida nueva
por Codex:1030checks0failed (build/hardware-s059/api-run-final-review.log). Esto cubre
33suites entre invocaciones; NO es general33/33medido. KVcodec reparado686checks0failed
independiente y runnerPASS; engine test30checks0failed y runnerPASS. Fixtures/vectorSHA
verificados por Pythonindependiente, sin cambiar vectores. Codecsolo framing/identidad
con vistasNOaprobadas para runtime, aun NO cache/P1-03completo. Registro y fixtureabsoluto
engine integrados; SDKmocks solo paraese target. Sin permisos/procesos alterados.
