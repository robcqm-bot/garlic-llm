# todo+s058.md — continuidad autoritativa (1.48 retenido; sucesor 1.49 en preparacion)
Preparado 2026-11-22 America/Hermosillo. Sucede s057. Privado. **EN CURSO**.
Objetivo global intacto: GLM Starter implementa / Codex verifica; cuota restante desconocida; sin fallback silencioso; no marcar el objetivo completo ni hardware validado.

## C. Completado (host)
Perfil de producción 1.48: `LORA_DEFAULT_MIB` 16 MiB en 9B y 64 MiB en 4B (4B sin medir); override
`/data/garlic_lora_arena_mib.txt` acepta 0/16/32/64 e inválido deshabilita LoRA; `policy_budget` (solicitado)
vs `budget` (efectivo, 0 si la reserva falla) con `used` y `arena_high_water` en GET /v1/lora; el marcador
byte '1' sigue siendo el probe opt-in de 16 MiB. Con LoRA activo se fuerza NORMAL K0; fixed/adaptive se
rechazan con 503 `lora_spec_unvalidated`. Contadores `api_lora_decode_dispatches`/`prefill_dispatches`
cuentan llamadas planificadas, no GPU completada.
Suite general antes de registrar el driver: 28/29 PASS; único fallo compile de `api_run_test.exe` por
permiso de escritura del output (entorno, no código); el mismo source compilado como
`api_run_codex_review.exe` dio 1002 checks, 0 failed. `lora_test.c` 155 checks en el log general; parser
de perfil 22 checks. Driver opt-in registrado 1 vez; `tests/validate_lora_generation_test.py --selftest`
47/47 PASS ejecutado por separado por Codex (incluye procedencia antes de complete, atomic save, cleanup y
owner-files). 30 suites lógicas cubiertas entre invocaciones separadas; NO afirmar runner 30/30 medido.
Clasificación de tools del launcher: 20 tests + E2E CLI start/GLM-5.3-Flash verificados en perfil
garlic-real-e2e (exit 0, config global y entorno padre intactos; `launcher-real-e2e.json`). Pruebas-guarda
del perfil: 55 checks reales (perfil simulado) verificados por Codex (`codex-review-profile-tests.log`);
ya no están en revisión. PKG 1.48 final fe5f construido y hash comprobado
localmente: 41222144 bytes `fe5f226c…7f772c6`; supersedes el build host 8db (nunca instalado).

## D. Límites y estado actual
Intento FTP del build 8db falló con conexión rechazada ANTES de cualquier transferencia; fe5f NO copiado
ni instalado; API 8080 también rechazada; consulta al propietario FTP/API pendiente. Cuarentena
CLOSE/INSTALL/LAUNCH/CLEAN y 9090 intacta; sin BinLoader. Driver de 2 prompts/sixgen previsto, NO
ejecutado en PS4. Los 32 casos GPU (458752 valores, max_abs 0) son evidencia previa 1.47 referenciada,
no corrida 1.48. Contadores planeados vs GPU; 4B sin medir. Pruebas-guarda del perfil: 55 checks reales
verificados por Codex; ya no en revisión. P1-02 SPEC-GATE-MAP es borrador de plan, no medición. Gates pendientes: arena de
producción 1.48, generación en hardware (parada natural, estado y counters previstos; los counters siguen
siendo llamadas planificadas y no prueban solos GPU completada), estado instalado (SFO/OpenAPI 1.48),
calidad held-out, 100 ciclos
PS4, LoRA×MTP, UI y voz activa.

## E. Artefactos
Receipt `docs/validation/lora-production-1.48-host.json` (outcome host_ready_hardware_pending; hashes del
paquete, de fuente pública relevante y de evidencias; límites explícitos). Evidencia autorizada en
`build/hardware-s058/`: BUILD-HANDOFF.json, host-review-final.log, api-run-review.log,
codex-final-validator.log, tests-validator-selftest.log, package-staging.json, current-health.json,
codex-review-profile-tests.log, launcher-real-e2e.json. Diseño `docs/design/P1-01-lora-activacion.md`
§8 reconciliado con historia intacta.

## G. Siguiente (reanudar)
Gate previo de promocion CONFIRMADO por revision independiente y reproducer host (14/14):
no instalar ni promover fe5f. La ruta API libera la referencia tras fallo ambiguo del motor
y permite reutilizar memoria al desactivar. Trigger GPU real NO medido. Corregir y revisar
antes de generar un paquete sucesor; no inducir fallos en PS4. Evidencia:
build/hardware-s058/gpu-lifetime-review/REVIEW.md y repro-run.log.
Tras corregir el Gate GPU y revisar un paquete sucesor: recuperar FTP/API tras consulta
al propietario; stage del paquete sucesor verificado por FTP con readback hash;
instalación y apertura MANUAL del propietario; verificar app.pkg instalado (hash, SFO y OpenAPI 1.49 del sucesor);
ejecutar el driver opt-in solo con API idle y exclusiva; documentar Gates y cleanup verificado.
Ajuste P1-02: protocolo/campaña sin duplicar host cycles (100+50 ya existen en `lora_test.c`).

## H. Cierre y aprendizaje
Separar budget de policy (la reserva se prueba aparte); contadores planeados vs GPU medidos; un exit 0 de
ZCode no prueba entrega; los encargos pequeños/perfiles aislados y la review independiente encontraron
errores. Skill de despacho actualizada; clasificación de tools verificada; pruebas-guarda del perfil
verificadas (55 checks). USB `D:/GarlicLLM/garlic-llm` ausente (verificado por Codex): sin sync ni
publicación hasta que el propietario la restablezca. H de s057 actualizado solo para apuntar aquí, sin
reescribir historia.

El barrido de temporales va tras restaurar el modo: esa restauracion tambien crea temporales.
Caso de fallo cubierto en tests/validate_lora_generation_test.py (47 tests finales).

Censo PEFT acotado integrado en 406e06e: diez configs pinneadas verificadas y estimaciones
reproducidas; ninguna elegible as-is. docs/PEFT-CENSUS-2026-11-22.md y receipt asociado.
Sin pesos descargados ni nueva validacion GPU/calidad.

Seguimiento host posterior (EN CURSO): fbdbcf5 prepara contratos de version1.49; driver
rechaza1.48 antes de mutaciones, 49tests PASS independiente (codex-version149-review.log).
Correccion API GPU:1030checks PASS independiente; control negativo sin halt falla8checks.
Falta cerrar continuaciones de init/tuning y revision residual antes de compilar/promover.
Validacion de campaña offline:36tests PASS en codex-sampling-full-review.log, datasets
completos186450; caso integro con diferencia estadistica conserva complete=True y screen=False.
Flags procedencia/GPU siguenFalse; CLI/documentacion en implementacion Starter. No campaña real.

Build local 1.49 (revision pendiente): python build_chat.py exit0; PKG41222144bytes
f09e77349d4e962a82913c061c8b1b60045080681bb892f91b8e1e3bd31126dc; SFO APP_VER/OpenAPI1.49
verificados en staging local. Receipt build/hardware-s058/BUILD149-REVIEW.json con hashes
de fuente; NO promovido/transferido/instalado. El output build/chat ahora contiene este1.49,
no el historico fe5f1.48. Revalidar hashes y hallazgos residuales antes de cualquier promocion.

Init/tuning cerrado en host: guards tras mm_tune/swar_tune y antes de state_copy;
testigo de orchestration extraida regenerado/compilado/ejecutado por Codex exit0
(build/hardware-s058/gpu-init-followup/codex-witness.log). No demuestra kernels ni PS4.
Guard de entrada engine_spec_step aun pendiente; f09e sigue sin promocion y requerira
rebuild tras cambios. Revision residual independiente sigue activa. FTP/API no accesibles
en sondeo TCP2026-11-22T14:35:47Z (timeout ambos, sin comandos/inferencia/transferencia).

Revision residual independiente ENTREGADA: F1-F4 confirman por fuente swallows de fallo
ambiguo en voz/dictado/system_ahead y tuning T3/S3G. No corrupcion medida en PS4.
F09e NO promover: hace falta corregir llamadores y entradas/tuning de ASR/T3/S3G.
Reporte build/hardware-s058/gpu-residual-review/REVIEW.md. Testigo API streaming/spec
recompilado/ejecutado por Codex:1055checks0failed (codex-repro.log); prueba caller/registry,
no motor GPU ni voz. F6 flex_test sin callers se registra informativo, no gate cerrado.

Sampling offline entregado/revisado:47tests PASS independiente69.485s, sin skips;
CLI de manifiesto y validacion streaming, report unico atomico, guarda aliases y argumentos
vacios. Receipt docs/validation/sampling-campaign-2026-11-22-host.json. n12430/brazo,
186450total y plan/hash preregistrados intactos. No recolector ni campaña real; procedencia,
IID, GPU/performance/calidad NO acreditados. No hace falta nueva skill para este helper.

Guard engine_spec_step entregado y revisado: primera sentencia rechaza gpu_pending
antes de cualquier mutacion/CB/staging. Codex regenero extractos reales y compilo/ejecuto
testigo17checks0failed (gpu-spec-guard/codex-witness.log). No prueba GPU ni kernels.
Contrato P1-03 KV en preparacion documental Starter, sin modificar runtime ni cerrar criterios5.6.

Seguimiento integrado host: testigo engine.c real con Orbis simulado30checks0failed
verificado por Codex (gpu-voice-engine/codex-run/witness_run.log); callers voz97checks0failed
verificados (gpu-voice-callers/codex-f1fix.log), incluye s3g_load -1+pending antes de kv_return.
Build integrado1.49 exit0 (build149-integrated.log), receipt BUILD149-INTEGRATED-PRE-MTP.json,
NO promover: nueva ruta confirmada spec_load sigue tras tuning ambiguo y spec_lend nohalta.
Encargo dedicado activo; revision estatica final independiente activa. Todo sigue host-only.
Calculo previo campaña:186450solicitudes, techo22672320tokens salida; no es volumen observado
ni duracion medida (sampling-workload-calculation.json). Evaluar coste antes de recolectar.

Sucesor AUTORITATIVO: todo+s059.md. Continua objetivo completo, hardware y paquete final
pendientes; esta sesion conserva su historia, no declara sprint/proyecto/Gates completos.
