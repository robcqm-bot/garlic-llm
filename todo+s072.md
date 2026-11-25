# todo+s072.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s071; objetivo autónomo activo.

## Prioridades vigentes
Expertos en programación, imágenes/vídeos y cultura general; búsqueda multiplaforma
y seguimiento de autores. No volver ainfraKV como prioridad. No llamar experto
amplio a un adaptador por nombre, compatibilidad o 4casos. No push. Cuarentenas
CLOSE/INSTALL/LAUNCH/CLEANy9090 siguen. PS4está1.54/9B; no runtimecambiado este sprint.

## PR-55 — candidato coding4B real y compatibilidad corregida
- Watcher cada sprint: --out build/... . s072live5/5unchanged. Cambio de metadata
  explícitoenregistro: GitHubcommits/main da commitf88f939c7af964d41cc0ce2dbe4caaec96b5db1f,
  árbolrealca68c489027d27e0a3adceb8153f2f1135fc302b. El endpoint git/trees/main
  devolvíaidentificadorigualacommit y PR54lohabíaetiquetadotree. Se rechazódownload
  antesdepesos, luego se resolviócommit->árbol y semigrómetadata comprobandofiles
  idénticos. Tool ahora verifica ambos campos yrecusa inconsistencia. Noautoadopción.
- GitHubruvnet/ruvllm weights/coding-4b, fuenteF32 6,033,952B SHA729d235e...f674,
  bajada acotada traspreflight; Gitblob ySHAmanifest yLICENSE/NOTICE verificados.
- PEFT r8 alpha16 down_proj capas16..31, baseQwen3.5-4B revisión851bf6e...cd0a.
  Fuente/pair en build/hardware-s072/ruvllm-coding-4b/{source,pair}.
- Pair ruvllm-coding-4b,3,014,776B,
  SHA280a5bd528a3645c193db1c60479ba9fc2ab18451d5577275d1839518001ce30. 16bloques.
- Sourcefingerprint y baseconfigpin en build/hardware-s072. Registrocompleto y
  comprobaciónC en docs/validation/coding-4b-github-host-validation.json.
- Cconsumerreal carga contra chat/assets_4b/model.idx,16/16capasparidadF16 oracle
  rtol1e-4,atol1e-5. ErrorL2 máximo0.000651952 vsFP32 enentrada fija; NO es calidad.
- Preflight/importer comparten selectorPEFT layers_to_transform, rechazanbadselectors
  y tensorsfuera; familias inactivas no serializan targets vacíos. Estimate antes
 6,029,496B contaba32capas; ahora exacto3,014,776B coincideconimport16capas.
- Bug4Breal corregido: wo columnasheads*head_dim=4096 y wout columnasnvh*dv=4096,
  rows2560; no cuadradas2560. index_source y cálculo/import usanproductos reales.
  Fixturesviejosíndice sintético corregidos para coincidirconsu propia declaración
  DeltaNet; pruebaCnumérica rectangular añadida. Estimacionesantiguas4B wo/wout
  hayquerefrescar antesdeadmisión; no reutilizar count13delcensoviejo comoaval.
- Reconversión de3adaptadores9B originaSHAsbinariasexactasanteriores(terse/chain/chart).
  No archivos desplegados reemplazados. Full76/76 (importer13/census5/watcher6) y
  APISStandalone1047/0. SoloPython/tests/docs cambiados, paquetesruntime previos.

## Gate físico concreto y próximos pasos
- Backbone4B /data/qwen3.5-4b-q4i.bin ausenteen2pathPS4comprobados ymodels/ locales.
  Primerprobe accidental duplicó/data y NOseusócomoevidencia; receiptcorrecto en
  build/hardware-s072/4b-hardware-dependency-preflight.json. PKG4B no subido/instalado.
- HFpublic garlic-llm/garlic-llm-ps4 metadatos no listan4B. No se bajóbackbone4B.
  Local models tiene9B+MTP+voz. Referencias: pc/modal_qwen35.py describeconvert4B
  ypc/relayout_q4i.py; Modalremote puedeimplicarcosto: no lanzar rentals/conversión
  pagada. Explorar conversión local o fuente pública verificable sin asumirpesos.
- Próximo: prepararbackbone4Bconhash/índiceverificado, luego handoffmanualconcreto
  cuandohaya paquete+dependencias. Instalar/launch siguenmanualporcuarentena.
  Mientras: harnessrealcodingmásduroC/SQL/debugging concontrolbase9B, no bloquear
  objetivoentero porunadependencia4B. pc/coding_battery.py SIGUE MOCK-ONLY.
- s070baseline9B real4/4 funciones,4832checks y6/6MCQbásicas, creativo2planesJSON
  peroceroartifactsrender. Motorvisual/ubicacióngeneraciónpendienteexplícito;
  no asumir queLoRAtextualcreapíxeles. Cultura/fuentes/integridadtexto pendientes.

## Cierre / aprendizaje / estrategia
Conservados selectoresPEFT y dimensionesrectangulares4B conevidenciaindependiente,
revisionescommit/tree contrastadas y límitesfísicos. Herramientasshared reducen
estimacioneserróneas; no skillnueva. Próximaestrategia: cerrarentorno4B ycalidad
pareada; continuartareasprogramaciónmásfuertes en9B mientras tanto. DOCXcongelado
intacto; audit2026-11-21 no tocar; no push ni instalaciónremota.
