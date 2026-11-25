# todo+s073.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s072. Objetivo autónomo activo.

## Prioridad y estado
Expertos de programación, imagen/vídeo y cultura general, con fuentes amplias y
seguimiento de autores. PS4 sigue 1.54/9B; no runtime ni paquete desplegado aquí.
No push, no pagos, CLOSE/INSTALL/LAUNCH/CLEAN y 9090 siguen en cuarentena.
No tocar docs/audit-2026-11-21/ ni imprimir claves. DOCX congelado SHA intacto.

## PR-56 — conversión local y seguimiento ModelScope
- Conversor NumPy local pc/convert_qwen35_local.py, sin Modal/rentals/deps nuevas.
  Validación completa de SHA/tamaños fuente, headers/rangos/formas; config contra
  índice4B. Tiles64filas y mmap; normas/gates/DeltaNet igual ruta original.
  No-clobber y fsync/hash/rename. 6 tests, referencia independiente byte a byte.
- Plan real: 306 records, salida 2,369,046,528 B. Esto es cálculo, NO modelo creado.
- Fuente oficial ModelScope Qwen3.5-4B coincide en hashes con HF revisión
  851bf6e806efd8d0a36b00ddf55e13ccb7b8cd0a del adaptador GitHub. 9,319,828,096 B
  fuente. Detalle hashes, presupuesto y comando en docs/QWEN35-LOCAL-CONVERSION.md.
- Downloader PID15744/session59932 observado vivo; cola PID1572 también viva,
  toolhandle de cola perdido. No reiniciar por timeout/observación perdida.
  Cola espera source complete + liveness real + hashes código antes de convertir.
  Status/logs en build/hardware-s073; revalidar proceso y progreso al retomar.
  No editar convert_qwen35_local/q4/import_lora/lora_census_scanner sin tratar cola.
  Descargar LICENSE/README y preservar evidencia antes de distribución/uso final.
- Watcher soporta ModelScope con SHA y revisión por archivo, scope explícito y
  rechazo metadata incompleta. Live6/6unchanged,7tests. Kaggle discovery-only.
- Full77/77, API standalone1047/0. Comentario build de api_run_test actualizado
  con fuentes reales tras detectar línea antigua incompleta. No cambio runtime.

## Próximo trabajo
No declarar modelo listo por plan/tests. Esperar payload completo + hashes y
recibo conversión completo; inspeccionar salida y preparar FTP con SHA readback.
Instalación/arranque manual cuando dependencias concretas estén listas.
Mientras descarga: harness real coding más duro C/SQL/debugging, activo9B como
control; pc/coding_battery.py sigue mock-only. Comparar mismos casos 4B base,
4B+LoRA y9B; no basta ganar frente a base menor. Calidad/PS4 del LoRA sigue pendiente.
Visual: cero artefactos renderizados; backend aún pendiente de arquitectura.
Cultura general: 6MCQ básicas no equivalen a experto; ampliar fuentes y evaluación.

## Cierre y aprendizaje
Conservar procedencia multiproveedor y equivalencia byte a byte por tiles evita
costos/dependencias innecesarias. Tool determinista añadido, ninguna skill nueva.
Estrategia siguiente: avanzar batería real mientras corre dependencia4B, no detener
objetivo entero ni confundir compatibilidad con calidad. Ledger s073 + pointer s060.
