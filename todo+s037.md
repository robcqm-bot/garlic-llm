# todo+s037.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s036. Privado.
## C. Completado
Bateríacoding v1:4tareas (uintASCII,configduplicados,framingbytes,C99sat_add).
8patches de2perfiles simulados víaHTTP127.0.0.1,workeraislado,hashfixture exacto
previamente revisado antes deaplicar/ejecutar. Casos ylogs quedan persistidos.
Ambosperfilespublic4/4;retenidosmockbaseline1/4 ymockloracandidate3/4 por
mutantes programados,no por modelos. Campo real_model_evaluated=false y
real_adapter_compatibility_verified=false. Prompt no incluyesolución/heldout.
Revisor independiente detectóP2PYTHONOPTIMIZE desactivandoassert:corregido
con guardiasys.flags.optimize,-E en intérpretes y regresión-O;finalsinbloqueantes.
17/17suitesPASS incluyendo nueva batería;py_compilePASS;remoteupdatebaseline
PASS(mocks). Build9B1.34ELF/oelf/eboot/PKGPASS41156608B,
SHA256b28d75c9d799015815fd4ba3e69b54d3609b1ec1be0906368940542f4676c7ae.
Contrastado anuncioharness-hubOpenCode:adapterconfigbaseQwen3.8-27B/r32/alpha64;
baseincompatible con9B. Fuentesprimarias y límites registrados en selecciónmodelo.
No pesos descargados/importados. Conservar receta de adaptaciónalharness,no
trasladar métricas a nuestro modelo/cuantización/hardware.
## D. Límites
Sin contactoPS4/payloads. Solo loopback. No calidadreal/modelo/LoRA verificados.
Fixturesrevisadas solamente;no ejecutor genérico ni sandbox decódigoreal.
Pruebas retenidas estánfuera delprompt,pero visibles en disco alproceso.
GatesPR06/LoRAarenaGPU y manifiestocoleccións035siguenpendientes.
No entrenamiento ni muestras dePS4. Revisiónlocal,noauditoríacontractualexterna.
## E. Artefactos
pc/coding_battery.py,tests/coding_battery_fixtures.py,tests/run.py,
docs/bench/coding-battery.md,coding-model-selection.md.
build/coding-battery-s037-final/report.json ysubcarpetasporcasoperfil con
request/response/patch/recibo/tests. tests-s037-final.log,build-s037-local.log.
## G. Siguiente
Manifesto y gateOFFLINE de elegibilidaddeLoRAreal (baseexacta,fingerprint,rank
fusionado,targets,hashes,presupuesto) reutilizandoimport_lora;noinstalarcandidatos.
Ampliar tareasretenidas si hacefalta antes de evaluarAPIreal autorizada.
No usarestas fixtures comotrain y luego comoevalretenida.
## H. Reanudar
Siguiente s038. USB Dausente,sin sync/publicación. Cierre:conocimiento sobre
harnesses,pruebasindependientesyoptimización incorporado;toolreutilizable yCI;
no nueva skill. Estrategia:medirregresiones y coste deauditoría,mismo contrato.
