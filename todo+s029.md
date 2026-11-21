# todo+s029.md — continuidad autoritativa
2026-11-21 America/Hermosillo. Sucede s028. Privado.
## C. Completado
Búsqueda ampliada FTP solo LIST/SIZE/RETR y nombres locales. No dumpShellUI.
Tres vistas de sce_coredumps vacías;12 consultas exactas550. Temporales/becore
sin contexto. Recorrido FTP limitado160dirs más vistas adicionales documentadas.
Preservados3 logs debug,2vshlog,system_log.db y sce_logs/log.bin16MiB con hashes.
SQLite localRO:quick_checkOK,2093eventos,55mencionesNPXS20001;sin eventos en
ventanaUTC07:17..07:20. Sin registros CPU/ucontext recuperados.
Vshlog registra shutdown00:21:28 y boot00:22:01 posteriores a crash00:18:32.
## D. Límites
Sin payloads, escrituras consola, debugger ni nueva caída. No cambios código.
Log.bin no decodificado; ausencia de matches crudos NO excluye contexto codificado.
F: búsqueda parcial interrumpida;sin inspección exhaustiva de archivos comprimidos.
Klog previo NO confirma fin exitoso del dump;no afirmar que existió o fue borrado.
Relación causal cargador/ShellUI sigue sin confirmar.
## E. Artefactos
usb-kbm-ps4/docs/shellui-dump-search-20261121.md.
build/loader/shellui-search-20261121/:inventarios,hashes,logs,db,log.bin,conteos.
## G. Siguiente
Analizar formato log.bin offline o copias externas/archivos identificados.
No volver a buscar en rutas vacías sin evidencia nueva. Falta contexto original.
## H. Reanudar
Siguiente s030. No autoriza payloads ni ejecución nueva. Sin publicación/syncUSB.
