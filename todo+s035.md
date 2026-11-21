# todo+s035.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s034. Privado.
## C. Completado
PR06 siguiente pendiente local:pc/sampling_protocol.py crea plan estadístico y
analiza conteos agregados con hash de plan,escenarios/modos/categorías exactos.
5escenarios,12categorías,2comparaciones:120celdas. Margen0.05,alpha0.05,
potencia conjunta>=80% bajo diferencias0 y supuestosIID conjuntos.
n12430porbrazo/escenario,total186450peticiones. NO campaña ejecutada/autorizada.
Hoeffding+unión:radio sqrt(log(2M/alpha)/n);requiere independencia entre brazos.
Revisión independiente detectó contrato incompleto y bench seed1;corregidos:
semillasuniformesuint32 independientes con reemplazo,no pareo,conservar colisiones.
Colección/manifiesto procedencia aún pendientes. Evaluador siempre marca
provenance_verified=false y gpu_gate_closed=false. No prueba distribucióncompleta.
15/15testsPASS:13C+2helpersPython integrados en runner. Remote-updatebaselinePASS
con mocks. Selftestprotocolo,py_compile y CLIcuentasSINTÉTICAS PASS.
Build9BELF/oelf/eboot/PKG1.34PASS,41156608B,
SHA25692e86d1d99d2c98f53c50cd065802295614458fc8841c4ba6e663fd33c03e605.
## D. Límites
Sin contacto consola,payloads,deployni publicación. Sin cambios sampler/app.
Plan es pantalla de categorías gruesas,no GateGPU. Costealto documentado antes
que invertir en muestreo. No bajar muestra/cambiar categorías después de datos.
Revisión local independiente no sustituye auditoría contractual externa.
## E. Artefactos
pc/sampling_protocol.py,docs/bench/sampling-protocol.md,tests/run.py,
docs/bench/sampling-oracle.md. build/tests-s035.log,build/build-s035-local.log,
build/sampling-plan-s035.json,build/sampling-synthetic-*-s035.json.
PlanSHA2569a54b9bee9f8f9bb43a51d429f8345396d7c117b76e3f53d063fd1dca4f2a95e.
## G. Siguiente
Implementar manifiesto de campaña y agregadorOFFLINE que valide procedencia,
semillas/requestIDs,escenario/modoconfirmado,errores y condiciones antes de contar.
No recolectar hardware todavía. Evaluar presupuesto de186450peticiones y
alternativas preregistradas antes de autorizar campaña. GatesPR06 siguen abiertos.
## H. Reanudar
Siguiente s036. USB Dausente,sin sync. Cierre reflexivo:conocimiento incorporado
sobre independencia/seed1 y coste muestral;helpers integrados para no omitir tests.
No nueva skill necesaria;estrategia:planificar potencia/coste antes de medir.
