# todo+s068.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s067. Objetivo autónomo vigente.

## PR-51 — logs largos con límites explícitos
- PS4 sigue1.54; no nuevos despliegues ni flags/configs nativos cambiados. Caps
  atomicidad/durabilidad no demostrados. Cuarentena CLOSE/INSTALL/LAUNCH/CLEAN y9090.
- KvFsOps nuevos max_journal_bytes/max_journal_records, par opt-in con read_range,
  cap de registros<=65,536; ambos0 conserva loglegacy64KiB. Cap independiente del
  bloque. Ventana16KiB conserva registros parciales, short reads y probe EOF exacto.
- Publisher escanea log antes de BEGIN, rechaza cola inválida y presupuesta2records
  completos antes de mutar. Recovery presupuesta COMMIT reparador. Límites/error
  lectura/disappearance/outcount inválido no disparan escrituras de reparación.
- Bug reproducido: COMMIT después de cola inválida no era visible al decoder y se
  repetía cada recovery. Ahora cola inválida+COMMIT faltante se repara con prefijo
  completo+COMMIT en temp, fsync, SHA/longitud readback, rename y fsyncdir. Matriz
  de fallos en cada mutación, source read error y corrupción de temp: retry una
  sola reparación visible, prefijo completo conservado. Cola con COMMIT ya visible
  permite recuperar pero bloquea publicar. Compactación de historia válida pendiente.
- Prueba108,100B/2,002records, short reads1/14/15/47/997/16384, presupuesto,healthy
  append y negativas. PR50 sobre batería nueva falla37controles; final173,701/0.
  Journal327/0 y APIstandalone1,047/0; suite completa enledger (batería ampliada
  final incluye reparación atómica). O2 conserva tiempos sin reducir tamaños/fronteras.
- OpenOrbis estricto y paquetes9B/4B PASS. Constante nominal MAX_RECORDS sustituye
  literal del mismo valor; estricta recompilación final. Originales release s066
  restaurados con hash exacto. Linkchecks en build/hardware-s068; no desplegados.
- docs/KV-JOURNAL-STREAMING.md actualizado; no deps, push ni datos privados.

## Siguiente trabajo útil
1. Priorizar captura/restore typed completa de atención+recurrente+carry+sampler,
   identidad, posición y padding/tail sin fuga, lease completo/GpuPending.
   engine_state_copy solo recurrente/carry no equivale a snapshot completo. Los
   límites ampliados ya permiten avanzar a integración, no acumular solo pruebas
   de infraestructura.
2. Continuación y coherencia GPU, atomicidad concurrente y durabilidad power-loss
   físicas; KvFsCaps no habilitar por syscall preflight. 4B/USB/PS/sensores también
   siguen pendientes. Fuente congelada DOCX intacta.
3. Compactación de historia válida y repair de colas cuando COMMIT ya visible:
   definir retención explícita. No borrar registros completos sin política; el
   repair automático nuevo solo retira sufijo inválido al reparar COMMIT faltante.
   Cap agotado y otras colas dañadas siguen bloqueando publisher.

## Cierre / aprendizaje / herramientas
Conservado fallo reproducido de COMMIT invisible y patrón de presupuesto completo
antes de BEGIN. Un lector único se comparte entre publicación y recovery; repair
atómico probado host conserva prefijo íntegro. No se necesita skill nueva.
Próximo ajuste: integración de estado completo y continuación medida; distinguir
lectura a escala de garantías físicas. Retención acotada queda como mantenimiento.
