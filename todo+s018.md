# todo+s018.md — continuidad autoritativa
2026-11-20. Sucede s017. Privado.
## C. Completado
Usuario confirmó layout mexicano operativo en 1.33.
PR06 contexto largo: 3 pares limpios, 6 respuestas 100/3 tokens/stop. Traces unidas y restauración verificada. Medianas wall adaptive 16.600 s, untraced 16.582 s; post-DONE 0.190931/0.155637 s.
Corrida anterior detenida con 4 muestras guardadas: una salida 1/token/length frente a 100/3/stop. Coincidió con cierre del teclado por usuario. Posible cancelación manual, sin confirmar. Se restauraron fixtures por FTP tras detener cliente. Captura anterior conserva también una quinta petición ya en vuelo.
## D. Límites
Tres pares no satisfacen matriz de 30. Long-context produce respuesta corta sin decisiones adaptativas. No promover perfil.
Windows sigue pendiente. NavigateToGoHome produjo freeze medido. SDK carece de prototipo detallado. Puente PS permanece sin evidencia del bit PS. Se examinó ejemplo etaHEN PS5: declara int(void) y usa ShellUI URI con usuario; no demuestra compatibilidad PS4. No ejecutar alternativa sobre consola sin aislar contexto y recuperación.
## E. Artefactos
build/trace-ab-1.33-long-context*.json/log privados. API health 200 al final; fixtures restaurados.
## G. Siguiente
Matriz larga 30 pares con uso exclusivo y sin teclas. Medición previa controlada de cancelación para clasificar length prematuro si vuelve a ocurrir.
Investigar vía ShellUI PS4 desde fuente/ABI verificable, mantener Windows sin llamada de navegación en paquete estable.
## H. Reanudar
Siguiente s019. Preservar cuarentena remota.
