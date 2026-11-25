# todo+s075.md — continuidad autoritativa
2026-11-25 America/Hermosillo. Sucede s074. Objetivo autónomo activo.

## PR-58 — control de cultura general más amplio
- Global-MMLU español oficialCohereLabs,14,042filas/57materias. Revisiónpinned
  0e619dbeb34206cd48705a1a0ea7fb21cae09993. Parquet4,327,396B SHA
  efbcc4ce1cf14f2f43f7b05be49a9a1153b2893c59d2f660c3bb58679801dccb.
  CardApache2 verificadaGitblob+SHA. PyArrow ya instalado, sin dependencias nuevas.
  Fuente/card/receipts/planes en build/hardware-s075; no preguntas agregadas aGit.
- pc/knowledge_campaign.py prepare/collect/compare: selecciónhash estable2por
  materia (114preguntas) y2órdenes de opciones=228requests. Full28,084requests
  preparado, no ejecutado. Reordenar requiere mover respuesta esperada; tests cubren.
- Pilotplan6442e43ca9e6e0a13ec2411ad303f741195e67a05cf34a6c715fa8006479249b;
  full54f8b9a04190d5d7e9453d1827ffc97c913e5b2d36dc84ef43aae04fe72b1b76.
- Genera soloA-D,temperature0 seed17 max_tokens16. No expected/annotations enpayload.
  ProfileLoRA exacto/idle/modelmetadata estable, OpenAPIcapturado. Comparador exige
  reportescompletos+planidéntico+todositems, recalcula raw; no confía enbooleans.
  Accuracyall,macro57materias,parejasambascorrectas/consistencia y formato/U+FFFD/
  truncación separados. No scoreoficialMMLUlogprob ni preguntasindependientes2órdenes.
- 5tests herramienta pasan. Ninguna puntuación real nueva, API8080yFTP2121timeout
  enrecheck s074. No arrancar/instalar remotamente. ÚltimoPS4verificado1.54/9B.
- Dataset tiene límites culturales/traducción y contaminaciónbenchmark posibles;
  no mideactualidad2026. No llamarexperto aLoRA por ganancias de este piloto.
  Ver docs/KNOWLEDGE-CAMPAIGN.md + validation/knowledge-campaign-preparation.json.
- Watcher6/6unchanged sprint, build/hardware-s075/source-watch.json.

## Dependencias que siguen vivas
DownloaderPID15744/session59932 ycolaPID1572 de s073 revalidados. Cola espera
fuenteSHAcompleta yhashes4dependencias antesdeconvertir, toolhandlecola perdido.
No reiniciar solo por timeout ni editar convertidor/q4/import_lora/census sin
manejar cola. Primero shardsource>4.8GB/5.329GB; total9.319GB. Aúnno output4B.
Status/logs s073. LICENSE/card4B preservados recibohash. Ver s073/s074 para gates.

## Próximo y cierre
Obtener controlreal9B con baterías coding y conocimiento cuandoAPI vuelva; luego
mismoscasos4Bbase+LoRA y9B. Completar fuente/conversión/SHA yFTPreadback antes de
handoffmanualpaquete4B. No prometerexperto porcompatibilidad/hostfixtures.
Visual aún0renderizados; arquitectura backendpendiente. No push, no cambiosruntimeC,
paquetesanteriores intactos, DOCXcongeladoSHA99210b2c...ae58intacto, audit2026-11-21
no tocar yclaves privadas. Conservarbenchmarkpinned yscorepareado evita trivia
seleccionada después delresultado; toolnuevo justificado, ninguna skill nueva.
Próximaestrategia: medir ambas baterías, evitar más infraestructura sin resultados
físicos; continuar visual/generalknowledge con evidencia, no nombres de modelos.

Cierre: full79/79 + APIStandalone1047/0. Auditoría fuente:2opcionesvacías,12
preguntasopcionesduplicadas,6duplicanrespuestaesperada,0U+FFFD. Piloto incluye1
caso conincorrectasA/Bduplicadas ycorrectaDdistinta; nofiltrar/reparar silenciosamente.
IDs enrecibopúblico. Revisar erroresfuente antes deavalarlacalidaddeunexperto.
