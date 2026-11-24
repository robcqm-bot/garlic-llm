# todo+s064.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s063. Avance autónomo hasta agotar tokens vigente.

## PR-47 — staging de fixtures y limpieza verificable
- Reproducido en mocks: fallo al subir manifiesto dejaba binario parcial; staging previo al try dejaba pares anteriores; algunas rutas borraban un par no adquirido al fallar el uploader.
- pc/ftp_fixtures.py valida nombre nativo63bytes, ambos archivos regulares y límites64MiB/64KiB antes de mutar. Rechaza destino preexistente; upload+size+readback SHA256 completo; tracks antes de STOR y rollback solo de intentados. StagingError conserva intentados y errores de rollback. Sin suponer STOR exclusivo frente a otro operador.
- Contexto conexión cierra también fallo de login; QUIT fallido tras readback no borra ownership de una subida completada.
- Calidad/swap stagean dentro de try, solo limpian pares adquiridos y exigen idle/registryvacío. Error secundario de cleanup conserva causa primaria. complete=false/exit1 si termina sucio o cleanup falla; no confundir puntuación de calidad con éxito operacional.
- Validators1.51/1.53/GPU04 solo borran tras uploader exitoso. Validador1.53 prueba colisión aparecida tras preflight preservando fixture ajeno.
- 13tests nuevos PASS (incl. prefijo parcial, misma longitud/hash distinto, colisión, rollback incompleto, doblefallo y desconexión). Calidad2tests, validator1532,1511,1501,GPU043 y auditorpaquete8 PASS. Regresión71/71; últimos2controles de conexión y helper actualizado13/13 aislados después del monolítico11tests.
- Medido en PS4 1.53: stage+readback bin163916B/json729B y cleanup limpio sin activar adaptador; docs/validation/ftp-fixture-readback-153.json. APIidle,used0,active null,FTP LoRA[]. Interrupciones deliberadas solo mock, no consola.
- Solo Python/docs/tests modificados: builds1.54/4B1.19 de s062 no cambian. PS4 sigue1.53; FSprobe físico§5.6 pendiente. Sin push; cuarentena remota intacta; audit2026-11-21 intacto.

## Siguiente pendiente
- Separar layouts SWAR q3s/q4s del convertidor que carga metadatos ausentes al importar; probarlos offline con oráculo independiente y validar bytes sin descargas. El baseline ya usa q3s en wgu; una regresión de packing debe detectarse en host.
- Mantener pendiente medición nativa FS1.54,4B,USB/PS,sensores y gates físicos restantes. No inventar resultados ni sortear instalación en cuarentena.

## Cierre / mejora
Consolidado en docs/FTP-FIXTURE-STAGING.md el alcance de ownership, límites FTP y rollback. Tool compartida sustituye duplicación en campañas; no hace falta skill nueva. Próximo ajuste útil: aislar códecs de pesos de la orquestación de conversión/red para pruebas offline reproducibles.
