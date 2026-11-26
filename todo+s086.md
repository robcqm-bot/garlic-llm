# s086 — candidato de paridad MTP; hardware pendiente

Fecha local:26 de noviembre de2026. Predecesor:s085/8e9f75e. PR-68 local.
Informe: docs/knowledge/MTP-PARITY-s086.md.
Estado: IMPLEMENTED_CANDIDATE_PENDING_HARDWARE, no corrección validada en PS4.

## Cambio y evidencia
- Inspección: SWAR normal usa variante v[0], batch MTP v[n-1], con waves/split-K
  y orden de suma distintos. Causalidad sobre respuestas todavía pendiente.
- Candidato1.57: target especulativo usa productos de una fila como normal;
  prefill/borrador sin cambio. Flag scoped y reseteado por generación.
- fixed_legacy control negativo; fixed_probe compara geometrías reales Q4s/Q3s
  con filas2/3/4 contra single-row y escribe reporte diagnóstico JSONL por FTP.
- Captura host de dispatch real28checks; parser34checks; recolector8/evaluador10;
  suite previa92/92, final94/94; standalone API1047/0.
- Builds OpenOrbis9B1.57 y4B1.21 PASS, sin upload. Paquete9B41,418,752bytes:
  build/hardware-s086/Garlic-LLM-1.57.pkg
  SHA98b3ddb21b7c819c4f6e849aff1ff7368cf94748500433042e3b8fa23541514e.
- Plan de16mensajes congelados: build/hardware-s086/gate-plan.json.
  Fuentes: build/hardware-s086/frozen-source; probe-source vacío intencional.
- Snapshot revalidado79bf80899e92a10c718e7eb492d3eed90650ab1bc05fa27e02eb27b7c2b5a087.

## Falta para satisfacer el pedido del propietario
PS4 recuperó conexión tras fallos iniciales. Baseline1.54:6solicitudesGPU completas,
música/finanzas reproducen divergencia normal/MTP, coincidentes con s085.
Selector restaurado/verificado. Candidato transferido a /data/pkg/Garlic-LLM-1.57.pkg
y SHA completo verificado. Instalación/apertura manual solicitada, aún pendiente.
Ninguna generación GPU del candidato; no instalación remota.
No usar la evidencia s085 como si fuera prueba del candidato. No declarar root cause
cerrada ni mejora comprobada. La ruta canónica podría ser más lenta: medirla.

Con consola accesible: subir y verificar paquete, instalación/apertura manual;
comprobar OpenAPI1.57/9B/LoRA=None. Ejecutar fixed_probe y conservar JSONL;
comparar normal/fixed/fixed_legacy en los16mensajes, evaluar con mtp_parity_eval.py,
repetir música/finanzas y medir coste. Rechazar cualquier divergencia restante;
continuar por DeltaNet/residuales/estado si los productos ya son idénticos.

## Restricciones y cierre
Corpus, LoRAs, persistencia avanzada y multimodelos congelados. Sin nuevas
dependencias ni pesos, sin tocar docs/audit-2026-11-21/ ni claves. DOCX congelado.
CLOSE/INSTALL/LAUNCH/CLEAN remotos en cuarentena; no payload9090 ni push.
Aprendizaje y límites guardados; mejora pequeña: dispatch real testeable y gate
que exige especulación activa e igualdad exacta. No nueva skill necesaria.
