# todo+s057.md — continuidad autoritativa (checkpoint hardware)
2026-11-21 America/Hermosillo. Sucede s056. Privado. Sprint en curso.

Estado actual: usuario instaló/abrió1.46. Identidad verificada porSFO ySHA del
app.pkg instalado; API200. Log fresco confirma faltaarena64MiB. Build1.47 de
validación16MiB+pruebaGPU preparada y subida verificada, pendiente segundo arranque
manual. Ver docs/PS4-LORA-VALIDATION.md y receipt actualizado; las secciones de
preflight inicial siguientes conservan la cronología anterior a la instalación.

## C. Completado
Propietario indica PS4 conectada y pide seguir. FTP real responde; capturas
acotadas de logs/recibo sin BinLoader. HTTP8080 health/openapi rechaza conexión.
SFO de appmeta identifica Garlic instalado1.33; app.pkg41156608bytes. No inferir
que el log recuperado sea un arranque nuevo ni que la app esté ejecutándose.
PKG1.46 local se contrastó con receipt s056 y se subió porFTP a nombre único:
/data/pkg/Garlic-1.46-47efd233-6896f2b6.pkg. Readback completo41222144bytes y
SHA25647efd2334ddf8c65691ab01b7fc50a27d2831772310e59e1c063a3f30218ef53.
Preparado, NO instalado. Cinco modelos /data presentes con tamaños locales;
no se volvieron a hashear los modelos remotos. ClaveAPI ausente: creada aleatoria,
readback verificado, secreto solo build/hardware-s057/api-key.txt ignorado yPS4.
No imprimir ni commitear esa clave.

## D. Estado y límites
Pendiente acción física: usuario instala ese PKG desde GoldHEN, abre Garlic y
habilitaAPI L3. Pregunta async enviada. CLOSE/INSTALL/LAUNCH/CLEAN remotos siguen
en cuarentena por deadlocksShellCore/Syscore; no fueron usados ni se contactó9090.
El log histórico contiene GPUselftest básico y perfil9B+voz; no verifica kernel
LoRA ni arena bajo1.46. Necesitamos arranque fresco/identidad antes de esa prueba.
Hostbaseline26/27PASS por lockcanónico api_run; recompilado a salida hardware-s057:
987checks/0fallos. remote-update tests PASS con mocks. No cambios de producción.

## E. Evidencia
docs/validation/ps4-preflight-s057.json: receipt sanitizado, sin credencial.
build/hardware-s057/: preflight/report.json y logsraw, http-preflight.json,
installed-identity.json (primer intento sin SFO), installed-param.sfo,
manual-update-preparation.json (SFO1.33 y paquete verificado), data-prerequisites.json,
api-prerequisite.json y api-key.txt (secreto, no subir). Todos ignorados.

## G. Continuar al responder el propietario
Prioridad actual: instalar manualmente únicamente
/data/pkg/Garlic-1.47-720b3f3c-6b1855ea.pkg y abrir Garlic. Marcador byte1 ypairreal
ya subidos/verificados; propietarios s057 en validation-1.47-preparation.json.
Pregunta async de instalación1.47 enviada. Verificar logGPU yapp.pkghash; no volver
a pedir1.46. Después capturarresultado yretirar marcador/pair propios comprobando
hashes; APIkey/modelos no tocar. No hay LoRAGPUPASS aún. ProbeCPUhost13checks/0,
runner27/28 porlockapi_run, build1.47ELF/PKGPASS. Review independiente corrigió
orden de declaraciones y prohibió reciclado de memoria tras submit ambiguo.
Todos los fallos de validación paran en show_error CPU antesAPI; éxito desactiva.

Secuencia inicial ya ejecutada para1.46 (conservar como referencia):
1. Verificar SFO1.46 y paquete exacto/freshlog; consultar health, openapi ystats
con clave de archivo, sin mostrarla. HTTP200 no demuestra menús sanos.
2. Leer log fresco y /v1/lora. budget64MiB es política, no prueba de arena asignada;
la preparación real del adaptador puede probar reserva. No activar LoRA antes de
tener clara la capacidad y alcance del ensayo. Pair host s056 conserva hashes.
3. La build1.46 no incluye un harness que compare buffers lora_mv/lora_mvr con
referencia. Su selftestGPU existente solo prueba add/cache: no cerrar GateLoRA
por ese PASS ni por una respuesta de chat. Preparar ensayo específico si hace falta.
4. No reinstalar/cerrar/lanzar con helper ni usar snapshots anteriores. Si el
usuario pide instrucciones, indicar selección del PKG específico, no instalar
todos los paquetes de /data/pkg.

## H. Reanudar
Este checkpoint no declara cerrado el sprint ni superado ningún GateGPU/arena.
Continuar s057 tras instalación manual. Aprendizaje ya existente aplicado:
identificar binario antes de extrapolar resultados, separar evidencia histórica
de estado actual y completar preparación concreta antes del paso físico.
