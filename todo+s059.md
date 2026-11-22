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

## D. Gates y limites
PS4 ultima instalada VERIFICADA:1.47, no reread actual. Probe1.47:16MiB,32casos,
458752valores,max_abs0. NO prueba de generacion completa1.49 ni perfilproduccion.
FTP2121/API8080 ultimo TCP2026-11-22T14:35:47Z: timeoutambos; pregunta al propietario
pendiente. No inferir disponibilidad ni repetir pregunta sin necesidad concreta.
CLOSE/INSTALL/LAUNCH/CLEAN remotos en cuarentena; NO9090/ELF/payload/sondeo BinLoader.
Instalacion/apertura manual. No inducir fallos GPU en consola.
Gates pendientes: paquete1.49 enlazado final revisado, reserva real produccion,
base->adaptador->base completo (2prompts/6respuestas, T0seed17, stopnatural, restauracion),
calidad held-out,100ciclosPS4, LoRAxMTP, UI/voz activa y performance. No cerrarlos por host.
engine_flex_test no tiene callers de produccion: hallazgo informativo si se revive.

## E. Artefactos y propiedad activa
- build/chat/IV0000-PSAI00001_00-PS4LOCALAICHAT01.pkg contiene1.49fb31a53c...e547f5,
  compilada ANTES del ultimo fixMTP: OBSOLETA/NO PROMOVER. Receipt
  BUILD149-INTEGRATED-PRE-MTP.json. f09e1.49 yfe5f1.48 tambien obsoletos; nunca instalados.
- Cross-runtime-149 captura hashes crudosWindows seleccionados; receipts historicos no
  se refrescan para fingir que describen fuentes nuevas. Sin secretos en receipts.
- GLM codecKV inicial86514 TERMINAL44(timeout1800s, NOcuota): dejo codigo parcial.
  Codex compilo: vectores/roundtrip fallan, parse rechaza y test dereferencia vista fallida
  (AccessViolation). Reparacion exec68912/profilegarlic-kv-codec-fix VIVA; posee codec
  h/c/test/apendice, NO runner. Sin integracionGPU. No aceptar ni empaquetar aun.
- Promocion testengine: exec67673/profilegarlic-engine-test-promotion TERMINALexit0;
  nuevos tests/engine_gpu_pending_test.c + tests/mock_engine_orbis/. Revisar y ejecutar;
  Codex nuevo target30checksPASS. Integracion exec2851/profilegarlic-engine-test-integration
  VIVA posee testengine+tests/run.py: registro e includes aislados y fixtureabsoluto.
- Documento GPU24998 y correccion21801 TERMINALESexit0. docs/GPU-LIFETIME-1.49-HOST.md
  y docs/validation/gpu-lifetime-1.49-host.json revisados:9fuentes y18evidencias SHA
  verificadas por Codex. Corregidos relato ASR y compilabilidadhost; paquete/hardwarepending.
- MTPexec80892 y finalstatic27826 TERMINALESexit0. No reiniciar por log silencioso.
  Ledger build/hardware-s058/dispatch-ledger.json con perfiles, handles y resultados.
- docs/audit-2026-11-21/ es material NOtrackeado del propietario: preservar/excluir.
- USB D:/GarlicLLM/garlic-llm ausente (ultimo Test-PathFalse). No recrear/sync/push.

## G. Siguiente
1. Esperar/pollear handles vivos; no reiniciar por timeout de observacion. Distinguir
   cuota1005, bloqueo3012 e incompleto49; no cambiarplan sin autorizacion.
2. Verificar codecKV a1.1 (framing/identidad; descriptoresopacos NO pruebanlayoutGPU),
   testengine promovido y docs/receipt GPU. Registrar testengine al liberarse runner.
   P1-03 todos criterios5.6 PENDING; luego a1.2cabecera, a2registro/refs, a3journal,
   integracionruntime/Gates. No presentar codec como cache completa.
3. Ejecutar targets nuevos y checks apropiados; generalrunner al estabilizar registro.
   Hay fallo ambiental previo al sobrescribir api_run_test.exe: NO matar procesos ni
   forzarACL. Fuente equivalente API dio1030 mediante salidaalternativa propia.
4. Build final con fuentes congeladas y hashes ANTES/DESPUES. build_chat.py compila
   TODOS chat/*.c: esperar codecestable, no compilar archivo a medio escribir.
   ValidarSHA256/SFO/OpenAPI1.49 y emitir receipt final separado de snapshots viejos.
5. Solo tras review, si FTP/API vuelve: stage con hash readback; instalacion/apertura
   MANUAL; verificar paquete instalado+version; driver exclusivo/APIidle y cleanup.
   No usar paquete obsoleto por coincidirversion. No ejecutar campaña estadistica.
6. Continuar backloghost autorizado mientras hardware no disponible, conservar objetivo.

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
