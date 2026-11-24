# todo+s063.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s062. Avance autónomo autorizado hasta agotar tokens.

## PR-46: estimación index-aware y evidencia 1.53 default
- Hallazgo reproducido: assets_9b/model.idx contiene 32 wgu fmt8/q3s y 32 wdown fmt6/q4s. El planificador anterior sobreestimaba ahorro adicional 18 MiB/capa al contar otra vez wgu.
- compute_matrix schema2 deriva geometría/formatos/bytes del índice, rechaza tamaños, rangos solapados y formatos incompatibles, ajusta peso base si cambia el tamaño GPU. Ahorro adicional real wdown 6 MiB/capa: 4 capas=24 MiB, 8=48 MiB. Para arena64 con reserva2 calculada hacen falta8, no4. Selección first-N, no sensibilidad medida.
- 4B ahorro calculado8.4375 MiB/capa, sin afirmar ejecución. Todos los escenarios se etiquetan Calculado. Documento docs/QUANT-INDEX-GEOMETRY.md y tres recibos index-aware/local-samples conservan hashes y límites. Recibo sintético anterior histórico; su resumen VRAM queda supersedido.
- pc/quant_weight_samples.py lee tiles locales sin red ni escribir pesos; 15 muestras wdown en0/12/30 + controles full3/31,3tiles/capa. Medido_Host incremental contra q4s, no BF16. SNR mediana por capa15.008–15.508dB, cosine mínimo0.974527; calidad y velocidad GCN de conversión adicional pendientes.
- PS4 física1.53 default, sin bench override: math-terse1/6->4/6,45.414tok/s; ChainCheck11/12 paridad,17.964tok/s; ChartQA7/10 paridad,17.999tok/s. Base exacta restaurada6/6,12/12,10/10. Baterías pequeñas, no extrapolar mejora general.
- 12/12 saltos directos default,0defrag,overflow409fail-closed,3/3base restaurada; terse47.393–47.790tok/s. Recibos docs/validation/*default-153.json; resumen local build/hardware-s062/default-153-summary.json.
- Postflight1.53 idle,used0,active null,FTP LoRA[],bench-mode ausente,flex30,408,704B. PRIVACY_HITS=0.
- Regresión70/70, outputs build/host-s062-quant-final; planner/sampler/evaluator2tests cada uno PASS tras último endurecimiento. No C runtime nuevo respecto a PR-45; builds locales1.54/4B1.19 y hashes de s062 siguen vigentes, no subidos.

## Pendientes / siguiente sprint
- Higiene de staging en herramientas hardware: reproducir fallo entre subida del bin y del manifiesto; evitar dejar pares parciales y sobrescribir fixtures preexistentes. Fallos de rollback deben quedar explícitos.
- FS syscall probe físico pendiente de candidato1.54; atomicidad/durabilidad§5.6 siguen pendientes y no se habilita KV persistente. Resto de gates s060 sin medición no se promociona.
- Sin push; docs/audit-2026-11-21/ intacta. CLOSE/INSTALL/LAUNCH/CLEAN/9090 en cuarentena.

## Cierre / aprendizaje
Consolidado: el nombre del modelo no prueba formato de tensores; usar índice y hashes, separar ahorro ya aplicado del adicional y error incremental de BF16/calidad. Herramienta de muestreo verificada con oráculo escalar independiente; no hace falta skill nueva. Próximo ajuste útil: staging transaccional y rechazo de destinos preexistentes en herramientas hardware antes de más campañas.
