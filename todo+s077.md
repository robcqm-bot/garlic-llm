# todo+s077.md — continuidad autoritativa
2026-11-25 America/Hermosillo. Sucede s076. Objetivo autónomo activo.

## Dirección del propietario (última instrucción)
Conviene volver al backlog y no prolongar la búsqueda/experimentación de LoRAs.
No se ejecutó la intervención de prompting propuesta: el propietario la rechazó.
Guardar candidatos para retomar después; preferencia por modelos/expertos menos
restrictivos, sin confundir uncensored/abliterated con neutralidad o exactitud.
No ampliar ahora el estudio visual ni crear más infraestructura de evaluación.

## PR-60 — resultados físicos, dependencia4B cerrada y probe visual aislado
- PS4 volvió a estar disponible: API1.54, Qwen3.5-9B, idle, sin LoRA activo.
- Batería real de programación:1/3. SQL60casosPASS. C rechazado en compilación por
  overflow de constante; acumulador también carece de guardia previa. LRU falla
  como módulo por import omitido. Wording class-only ambiguo: diagnóstico separado
  suministrando SOLO OrderedDict reproduce KeyError con capacidad0 y expulsión
  incorrecta al actualizar clave existente. No se reparó el modelo silenciosamente.
  SHA de todos los fuentes revisados antes de ejecutar; C no se ejecutó al fallar
  compilación. Receipt docs/validation/focused-experts-base-154-hard-coding.json.
- Conocimiento:228/228requests,163correctas(71.49%),0formato/U+FFFD/truncación.
  Son114preguntas en2órdenes, no228preguntas independientes.70correctas en ambos;
  28cambian respuesta semántica al rotar opciones. Modelo base, no LoRA nuevo.
  Receipt docs/validation/knowledge-base9b-154-pilot.json. Control completo, no experto.
- GGML fork real leejet/ggml eeda9ec48fc84a3df0bb9dcc19ae9053075a2539,129archivos
  verificados(~6MB), MIT preservada. Build estático CPU OpenOrbis y host completado.
  Solo parche: no incluir pthread_np.h ausente bajo __ORBIS__, sin stubs matemáticos.
  pc/probes/ggml_visual_probe.c C11(upstreamheaders), estrictoWall/Wextra/Werror.
  Host2048checksPASS conv2D+GroupNorm(1/2hilos); negativo650fallos esperados.
  ELF nativo enlazado, NO ejecutado. AppC99/paquetes sin cambios. Ver GGML-ORBIS-PROBE.md.

## 4B listo en consola para gate manual
- Fuente completa9,319,828,096B con SHA de ambos shards. Dos EOF prematuros
  ModelScope terminaron realmente procesos; se conservaron logs/estado, nunca se
  reinició por perder observación. HFmirrorpinned con rangos32MiB completó el resto.
- Conversión REAL:306tensores,2,369,046,528B SHA
  cbcc50caae9af1ac02cc6f4b3fbd797b8e08f0ae6407a3ba7bb16ab70cbd41a8.
  Verificados961,536valoresF32 exactos y1,576bloquesQ4; decoder/rounding separados,
  mapa compartido conconvertidor. Negativo nibble en memoria detectado, archivo intacto.
- FTP sin reemplazar ajenos, parcial->lecturaSHAcompleta->rename. Completos:
  /data/qwen3.5-4b-q4i.bin (SHA anterior)
  /data/pkg/Garlic-LLM-4B-1.19.pkg SHA470418afb7eeff9c11d144502e180664e58478c797982c0acdd04524761f6c2b
  /data/ruvllm-coding-4b.lora.bin SHA280a5bd528a3645c193db1c60479ba9fc2ab18451d5577275d1839518001ce30
  descriptorJSON SHA461577f7bf7654f5ef0501d10696b0decdb7c45a300365a637e374e880e2ae97.
- Nada instalado/arrancado. CLOSE/INSTALL/LAUNCH/CLEAN y9090 siguen en cuarentena.
  Ya no hay descarga ni conversión vivas: status s073 complete; todos esos jobs
  terminaron. Handles históricos HF7296/cola76853 ya no son esperas activas.
- Próximo gate del BACKLOG: instalar manualmente paquete4B1.19 y abrir con API
  (L3); verificar identidad4B, carga/inferencia/arena64MiB y estabilidad antes de
  evaluar LoRA. No confundir ficheros listos con hardware gate superado.

## Búsqueda acotada guardada, no continuar ahora
build/hardware-s078 contiene consultas HF9B(464),alias9B(131),4B(823), no censos
exhaustivos ni tantos expertos.12config/cards nuevos, lineage ktwu01 SWE/term/sci y
Deanos versiones con evaluaciones por inspeccionar. GitHubSearchAPI devolvió403quota;
no eludir límites. Un candidato uncensoring nynxz rank4 ~14MB merece preflight
posterior; no pesos bajados ni compatibilidad/calidad avaladas. No llamar mejores
por nombre. No descartar un candidato fuerte SOLO por arenaactual sin presupuesto,
pero no asumir que cabe:9Bdirect4510/4512MiB según evidencia histórica.

## Retomar backlog y cierre
Con control9B y assets4B listos, priorizar gate4B y pendientes originales (FS
atomicidad/durabilidad y persistencia nativa aún no probadas; q3s/sensores/USBKBM
siguen según gates). No activar persistencia por haber aceptado syscalls en1.54.
Fullcore79/79 yAPI1047/0 previos de core inalterado, separados del nuevo probe.
Watcher10/10unchanged sprint. DOCXcongelado SHA99210b2c...ae58 intacto. No push.
No tocar docs/audit-2026-11-21/ ni imprimir/commitear claves.
Conservados resultados negativos, hashes y receta de recuperación por rangos.
Probe reutilizable añadido; ninguna skill/dependencia añadida al runtime. Próximo
ajuste útil: cerrar gates físicos del backlog antes de otra ronda exploratoria.
