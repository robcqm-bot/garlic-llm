# todo+s036.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s035. Privado.
## C. Completado
Usuario autorizó worker de código/tests con API simulada;consultó modelo/LoRA/MoE.
pc/patch_worker.py implementa propose/check/apply:contexto y rutas explícitos,
patch aislado,revisiónSHA obligatoria,baselineHEAD/hashes,Gitcheck,numstat,summary,
recibo postestado. Transporte SOLOhttp127.0.0.1;sin proxies/redirecciones;
no testcommands del modelo ni ejecución automática de pruebas/commit.
12tests con servidorloopback y repos temporales PASS,incluido CLI y código/tests
aplicados y probados tras revisión fixture.16/16suites completas PASS.
Remote-updatebaselinePASS con mocks. Build9B1.34ELF/oelf/eboot/PKGPASS41156608B,
SHA256cc23b6631915c49ebba0425024efc053fdc616315b4c7a4db90f943a67acc70a.
Revisor independiente detectó2P2 reproducidos:contenidohunk confundido con
cabeceras y límitecontexto rompiendo recibo trasapply. Ambos corregidos con
regresiones;revisiónfinal sinbloqueantes.
Demopersistente build/patch-worker-demo-s036/:repo,bundle,review.json,tests.log;
respuestaFIXTURE programada,no modelo real;controles independientes signedPASS.
Selecciónmodelo documentada con fuentesprimarias:baselineQwen3.5-9B integrado;
no afirmar mejorcoding sinbenchmark. CoderNext80Btotal3Bactivo no es modelo3B
residente;LoRAcoding requierebaseexacto,targets/rank,arena y calidad validados.
## D. Límites
Sin contactoPS4/payloads. Solo mockloopback. No cambió sampler/app/modelos.
Helper no sandbox;orquestador debe revisar tests antes deejecutarlos;escritor
único en check/apply. Fallo después deapply requiere inspección,noreintento ciego.
No adaptador seleccionado/descargado/entrenado. MemoriaLoRA libre no demostrada.
Revisiónlocal no sustituye auditoría contractualexterna. GatesPR06 siguen abiertos.
## E. Artefactos
pc/patch_worker.py,tests/patch_worker_test.py,tests/run.py,
docs/bench/patch-worker.md,docs/bench/coding-model-selection.md.
build/patch-worker-tests-s036.log,tests-s036-final.log,build-s036-local.log,
patch-worker-demo-s036/ (privados ignorados).
## G. Siguiente
Preparar batería retenida coding y pruebasindependientes para comparar modelos
antes decambiar base/entrenarLoRA. Conexiónreal continúa prohibida hastaorden.
ProtocoloPR06manifiesto/agregadoroffline des035 sigue pendiente, no se descarta.
## H. Reanudar
Siguiente s037. Sin publicación/syncUSB. Cierre:lecciones parserhunks y postapply
integradas en docs;worker reutilizable con tests;no nueva skill necesaria.
Estrategia:medir patchesválidos,testsocultos y tiempoauditoría,no solo tokens/s.
