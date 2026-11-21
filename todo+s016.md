# todo+s016.md — continuidad autoritativa
2026-11-20. Sucede a s015. Privado.
## C. Completado
1.31 validada en hardware: health 200 durante generación, apagado y reapertura.
PR06: 30 pares repetitivos, 60 requests, texto idéntico, trazas unidas y fixtures restaurados. Medianas wall 3.6785/3.6725 s y post-DONE 0.3237245/0.1384805 s. Gate de rendimiento completo pendiente.
1.32 compilada. Mapa mexicano con ñ/Ñ, AltGr, acentos y diéresis. Se usa con UI española. Ambas Windows solicitan volver al menú mediante NavigateToGoHome por flanco. Revisión independiente corrigió limpieza de modificadores y acento. 13/13 suites host.
## D. Límites
Windows vuelve a inicio desde Garlic. Menú rápido y funcionamiento global fuera de Garlic quedan sin verificar. Llamada SDK y teclado físico pendientes de hardware. Cuarentena remota vigente.
## E. Artefactos
build/releases/Garlic-LLM-1.32-mx-keyboard.pkg.
build/trace-ab-1.31-repetitive.json, trace-ab-1.31-console.log y trace-ab-1.31-joined.json privados.
## G. Siguiente
Instalar 1.32 manualmente y probar ñ Ñ á é í ó ú ü, @ con AltGr+Q, signos y Windows breve. Comprobar menú y volver con mando. No inferir equivalencia de menú rápido.
## H. Reanudar
Siguiente nota s017. USB canónico sin sincronización, comprobar montaje.
