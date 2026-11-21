# todo+s017.md — continuidad autoritativa
2026-11-20. Sucede s016. Privado.
## C. Completado
Usuario reportó ñ ausente y congelamiento al pulsar Windows en 1.32.
FTP accesible, log recuperado en build/freeze-1.32.log.
1.33 retira NavigateToGoHome del polling. Conecta kb.layout seleccionado con el mapa físico. Añade diagnóstico limitado a 64 eventos de key/mods/locks y layout, sin texto.
## D. Límites
Atajo Windows retirado por fallo real. Volver al menú requiere mando. ñ sigue pendiente de prueba física. El teclado virtual español ya contiene ñ en la tabla; falta determinar si el fallo reportado era selección física, glifo o inserción.
## E. Artefactos
build/releases/Garlic-LLM-1.33-keyboard-diagnostic.pkg compilado.
## G. Siguiente
Instalar manualmente 1.33. Elegir español en teclado virtual, pulsar ñ y Shift+ñ físicos. Probar seleccionar ñ con mando en tercera fila, tras l. Recuperar log para comprobar keycode real.
## H. Reanudar
Siguiente s018. Cuarentena remota vigente.
