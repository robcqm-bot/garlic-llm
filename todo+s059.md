# todo+s059.md — continuidad autoritativa (1.49 hardware; generacion real PASS; revision Codex completada)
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
  Receipt host docs/validation/lora-production-1.49-host.json PRESERVADO como snapshot
  historico pre-instalacion (staging FTP con lectura completa SHA/size iguales,
  manualpending superado por el resultado hardware).
- Instalacion manual realizada: 1.49 instalada con hash exacto306fd694... verificado por
  el driver ANTES de mutar (app.pkg leido por FTP + OpenAPI servida1.49; 1.48 rechazado
  explicito por bug de vidaGPU). CLOSE/INSTALL/LAUNCH/CLEAN remotos siguen en cuarentena;
  NO9090/ELF/payload; no inducir fallosGPU.
- Hardware REAL s059 PASS: pc/validate_lora_generation.py exit0 complete=true cycles=2
  restoration=verified cleanup_pending=[]. Reserva produccion16MiB confirmada
  (policy_budget==budget); par chart-qa-real (13107360B, reserva13107456) activado,
  generado y retirado; base restaurada choices+usage identicos (2prompts/6respuestas,
  T0seed17, stopnatural); negativa especulativa 503 lora_spec_unvalidated antes de
  generar, registro intacto; registro y archivos de arranque restaurados (postflight
  readonly). Receipt: docs/validation/lora-production-1.49-hardware.json; informe raw
  build/hardware-s059/generation-real-149.json (SHA118b08c3...). Counters=dispatches
  planeados, NO prueba directaGPU; wall_seconds NO benchmark; LoRAxMTP sigue NO validado.
- Gates cerrados s059: reserva real produccion1.49, base->adaptador->base completo,
  negativa especulativa observada en hardware. Gates pendientes: calidadheldout,
  100ciclosPS4, LoRAxMTP, UI/voz y performance; perfil4B 64MiB sin medir.
  Probe1.47 NO cierra estos Gates.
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

Aprendizaje s059 hardware: limpieza con propiedad probada (intento de escritura
registrado antes del rename; borrado solo tras byte-compare+readback; chequeo final del
registro) cerro el ciclo sin pendientes en produccion1.49; patron reutilizable para
futuros fixtures de consola, sin skill nueva. arena_high_water retiene13107456 tras
retirar el par (semantica de marca, no reserva residual: used vuelve a0). Siguiente paso
acotado: extender el MISMO driver opt-in con bateria heldout o modo100ciclos en una
corrida exclusiva posterior; revision Codex completada: seis fases cotejadas, hashes verificados, dos campos cero restituidos y26checks independientes PASS.

## Sprint siguiente activo: reutilizacion100ciclos (host primero)
GLM Starter perfil garlic-reuse100-host, exec49117, log build/hardware-s060/zcode-reuse.log. Despacho vivo al iniciar; no reiniciar por timeout de observacion. Posee SOLO driver Python, test correspondiente y docs/LORA-REUSE-DRIVER.md. Entregable: --cycles1..100 con default2, 100total/300respuestas, invariantes arena/refs/base y fallo temprano+cleanup. Codex revisa+testhost antes de consola. Criterio memoria limitado a arena expuesta; no fingir memoria global del proceso. NO jobs adicionales ni cambio deplan por silencio.

Despacho paralelo disjunto de plan calidad: GLM Starter perfil garlic-quality-gate-plan exec86398, unico entregable build/hardware-s060/QUALITY-GATE-PLAN.md (ignorado), SOLOlectura y sinred. Derivar datos/criterioheldout y compatibilidad tarea chartQA vs rutaTexto, sin equiparar preguntas juguete con utilidad. Handles49117 y86398 confirmados vivos por write_stdin en esta continuacion; no reiniciar. Ledger s060 guarda ambos.

Actualizacion s060: exec49117 TERMINALexit1, entrega vacia clasificada INCOMPLETO por launcher; eventos propios finishReason=length/rawFinishReason=max_tokens. Sin cambios de implementacion, sin1005 ni cuota agotada. NO reintentar la misma tarea grande: dividida. Nueva etapa1exec29085/profilegarlic-cycles-stage1 posee SOLO driver/test: contador1..100/progreso/default2; invariantesarena en etapa2posterior. Plan calidadexec86398 siguevivo al ultimo poll. Evidencia/estado en ledger s060; no ejecutarPS4 hasta completarambas etapas y revision. Aprendizaje: max_tokens vacio es entrega incompleta, no cuota ni prueba de trabajo; acotar entrega antes de reintentar en el mismo plan.

Revision s060: etapa1exec29085 TERMINALexit0 con driver/testmodificados; Codex ejecuto55testsPASS8.916s, log codex-stage1-tests.log. Correccion de conteo reporte GLM: baseline49+6nuevos=55 (NO50+5). Etapa2exec50291/profilegarlic-cycles-stage2 VIVA posee driver/test y docs/LORA-REUSE-DRIVER.md: invariantesarena/refs/registro, argumentosgigantes y100activaciones/retiradas; aun NOconsola. Plancalidadexec86398 TERMINALexit0 pero NOaprobado: cota estadistica indebidamente transportada entre experimentos, presupuesto2vs3fases, seed/restauracionincoherente. Correccion exec1617/profilegarlic-quality-plan-correct VIVA posee SOLOmemoignorado. No contar no-regresiontexto comocalidadchartQA ni ampliarproyectoavision parapaliarfixtureinadecuado.

Etapa2exec50291 TERMINALexit0; Codex60testsPASS9.199s, pero reviewNOaprobada: primeraMarca>=baseline, resumenestabletrassalirporcrecimiento, finalcleanup sin invariantescompletas, entradaactivaforma/refsincompletos. FixGLMexec81197/profilegarlic-cycles-reviewfix VIVO aldespachar, mismoownershipdriver/test/doc. NOconsola hasta revision. Correccioncalidadexec1617 TERMINALexit0 y memo revisado; docs/validation/lora-quality-feasibility-s060.json preserva resultado/limites/calculos. Calidad abierta: fixturechartQA imagentexto no acreditautilidadtexto; no exigirvision pararesolverfixture. Cota pareada correcta dependeXi[-1,1], no copiarbrazosindependientes; coste3fases. Sin nuevaskill: conocimientoenreceipt y workflowexistente.

Fixexec81197 TERMINALexit1: launcherINCOMPLETE emptyoutput, fuente mantienehallazgos; diagnostics saneados en s060. Sin cuota1005 observada. Reducido a fixAexec4140/profilegarlic-cycles-fix-a (driver/test/resumenignorado): igualdadbaseline+checkpointfinal+estadofallohonesto; formaactiveentries despues. NO reiniciarhandleterminal ni afirmarcorreccion. Sigue pendiente validacion100PS4.

Sucedido por todo+s060.md (2026-11-22; Wave 1 cerrada, Wave 2 en curso).
