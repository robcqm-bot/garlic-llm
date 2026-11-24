# todo+s066.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s065. Objetivo autónomo vigente hasta agotar cuota disponible.

## PR-49 — 1.54 física y registro de payloads reales
- DOCX congelado leído para requisitos completos; SHA256 intacto99210b2cf82b6cd5c88c9f8a366fc65a1f511fea72e65a6ccb9b1a880bdeae58. No se redefine §5.6 como pruebas host.
- 1.54 subido por FTP a /data/pkg/Garlic-LLM-1.54.pkg con hash a6a216d552a364e13b4ded8dd607781d02bae458e9e5c9415291c0a22084f548 exacto. Propietario instaló; OpenAPI1.54+15rutas e idle confirmados. Firmware13.508.001, flagsPro/Neo0; no se identifica chassis Base/Slim solo por flags. Bootdirect4608MiB es total, no presupuestoefectivo4512 del motor.
- Probe nativo write/fsync2archivos/rename/fsyncdir/readback/ausencia/cleanup: io_passed=true. Atomicity_verified y durability_verified=false. Flag diagnóstico original ausente respaldado y restaurado; scratchgarlic-kv-fs-probe ausente. Recibo docs/validation/kv-fs-preflight-ps4-154.json.
- Validación funcional1.54 con harness153 --expected-version1.54: LoRA/MTPdefault,kill/recovery,Sidecarreload/200,CPUduranteGPU y negativasPASS. Frío ok=false por rampaflex(tail2MiB), conservado; calienteok=true,5/5flex30,408,704B,0deriva,postflightidle/used0/FTPclean/configsrestaurados.
- Barrera real detectada: KvReg inline4KiB vs cuerpoTQ8,650,912B; journalcap64KiB,manifiesto32refs,TimeTravel8refs. Las pruebas host pequeñas no demostraban escalabilidad ni continuidad.
- KvRegStorageOps +kv_reg_set_storage: allocatoropt-in soloenregistrovacío, maxpayload y presupuestoL1 separados de costo lógico. Copia propia, peakold+new, erroresasignaciónantesdeevicción, freesdiferidos y zeroingantesderelease. Defaultinlinepreservado; allocatornohabilitadoennativo.
- COWlinealreal soportado; COWparcialopaco(bpp0) ahora rechazado para no fingir truncamiento válidoTQ/recurrente. Reconstrucciónespecíficapendiente.
- Teststorage239checks/0failed (cuerpoTQreal,aislamiento,pins/refs,pressure,allocatorfailure,peak,COW,shrink,slotsfull,metadatosTT). Registryexistente0fails; TT57/0; full73/73 (storage222checks enmonolítico antesdeañadirlapruebaTT), varianteintegrada239/0aislada posterior; APIstandalone1047/0.
- OpenOrbisregistryC99Wall/Wextra/Werror y link/package9B+4BPASS. Copias link-check en build/hardware-s066; originalesrelease1.54/4B1.19 preservados en release-candidates y restaurados en build/chat con hash exacto. Ninguna librería nueva desplegada: consola1.54 corresponde al candidatoFS dePR45.
- PRIVACY_HITS=0; DOCX intacto; sinpush ni cambioscuarentena; audit2026-11-21sin tocar.

## Próximo trabajo que acerca al snapshot completo
1. Journal streaming de bloques reales: evitar aumentar scratch64KiB a8MiB o asumir FSdurable por syscallaccepted. Leer/verificar por chunks con caps explícitas; probar corrupción/crash/errores de lectura y no fallback silencioso.
2. Ampliar refs de manifiesto/TT para16cuerposatención+24recurrentes+carry+sampler en16K; no afirmar snapshotcompleto con8refs.
3. Puente de captura typed/TQ/Vint8/denso/recurrente+carry, padding/tail0 para privacidad, leasecompleto y GPUcoherence medida. Sampler/identidad/posiciónincluidosantesdecontinuación.
4. Atomicidad concurrente y durabilidadrealPS4siguenpendientes; sinKvFsCapsaprobado no activar persistencia.4B,USB/PS,sensores y demásgates físicos s060 siguenpendientes.

## Cierre / aprendizaje / tools
Consolidado en docs/KV-REAL-PAYLOAD-STORAGE.md el límite de fixtures vs tamaños reales, propiedad y budgets; en guía FS el resultado nativo limitado. NuevaAPI de almacenamiento reutiliza garantíasdelease/referencias sin depsni mallocglobal. No hace falta skill nueva. Estrategia siguiente: eliminar límites de escala antes de conectar runtime y medir continuación; no sustituir el objetivo completo por tests de una capa.
