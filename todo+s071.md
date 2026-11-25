# todo+s071.md — continuidad autoritativa
2026-11-24 America/Hermosillo. Sucede s070. Objetivo autónomo activo.

## Dirección vigente del propietario (incluye últimas preguntas)
Programación, imágenes/vídeos y cultura general. No limitar búsqueda a HuggingFace;
seguir creadores y mejoras entre versiones. No llamar experto amplio a una etiqueta
ni a compatibilidad. No perder evidencia negativa/ámbito de tarea. No push ni
CLOSE/INSTALL/LAUNCH/CLEANremotos,9090cuarentena. PS4sigue1.54.

## PR-54 — seguimiento y búsqueda multiplaforma
- pc/expert_source_watch.py: metadata-only, pinned registry docs/expert-source-watch.json.
  CLI --out build/expert-source-check.json. Checks5fuentes:3HFcurrentweights,
  GitHubruvllm scope coding4B y Civitai landscape discoveryexampleSD1.5.
  Distingue weights/config/license/evaluation/docs. Githubrevision_kind=git_tree,
  NO commitSHA. Reporte no puede sobrescribirregistro. Errores/no metadata completa
  no pasan por unchanged. No download/autoadopt/rebase/qualityproof.
- Comando a correr al inicio de cada sprint de expertos; sin automatizaciónhoraria.
  Initial5/5unchanged. SHArawsourceweights3current matches local validatedsource;
  no prueba dehistoricaldownloadrevision fuera de equivalencia de contenido.
- ModelScope y Kaggle se consultaron pero NO poseen tracker per-model en herramienta:
  constan discovery-only. Kaggle API20firstpage,noexhaustivo. Civitai APIoficial
  devuelve modelos, autores, versionIDs ySHA256; ejemplosSD1.5 no cargar enQwentext.
- docs/EXPERT-SOURCE-TRACKING.md +validation/multi-platform-expert-discovery.json
  yvalidation/expert-source-watch-initial.json consolidan evidencia/alcance/límites.
- Corrección de conocimiento: Terse es edición de pesosrank1 training-free para
  brevedad; creadorpublicó regresiones enmatemáticas/código. Nuestra6items no
  calificaexperto amplio. No priorizarTerse enprogramación/culturageneral.

## Candidato concreto fuera deHF — prioridad próxima
GitHubruvnet/ruvllm weights/coding-4b. TreeSHAf88f939c7af964d41cc0ce2dbe4caaec96b5db1f
(árbol,no commit). Metadatos pinned en build/hardware-s071/ruvllm-coding-4b:
- baseQwen/Qwen3.5-4B, revision851bf6e806efd8d0a36b00ddf55e13ccb7b8cd0a.
- rank8 alpha16 down_proj capas16..31, PEFT weightsfp32 6,033,952B,
  SHA729d235e0c70c545ad15d73afd371f36a84fe828328ff366f450dc2f0a69f674.
- NO pesos descargados. Census preflightCOMPATIBLE_ARENA peroestima32layers
  6,029,496B, ignorando layers_to_transform. Cálculo16capas3,014,776B conservado
  como cálculo,no importverificado. Corregirscanner para selectoresPEFT y probar
  contra tensorheader/conversión --allow-sparse-layers antesde deployment.
- Manifestautor production_qualified=false,sota_verified=false. Reporta tool-use
  heldout; no asumir mejora codinggeneralPS4. Su r2 fue rechazado por regresión
  aritmética: versión nueva no garantiza mejora. License/NOTICE revisar al convertir.
- Para descargar fuente usar commitSHAreal obtenido de API commits/main y confirmar
  treeSHAobservado; no confundir treepin concommit ni importar código remoto.

## Próximos pasos
1. Revisar fuentes conwatcher cada sprint; cambios solo disparan revisión y pruebas
   pareadas. Ampliar adapters ModelScope/Kaggle si hay candidato concreto, no badges
   falsos de cobertura. Deduplicar por SHA/origen y rastrear changelogs/benchmarks.
2. Validación host del pequeño coding4B, mejorarpreflight layers_to_transform;
   preparar candidato y gatesfísicos4B sin pedir autorizaciones repetidas. Instalación
   ylaunch siguenmanuales al llegarhandoff concreto. No asumir mismaLoRA en9B.
3. Harnessrealcoding reutilizable pendiente: baseline4/4,4832checks de s070 tiene
   sourcehashyreview, pc/coding_battery.py sigueMOCK-ONLY. Ampliar C/SQL/debugging.
4. Motorvisual/ubicación explícita y artifactsverified pendientes; no confundir
   planJSON conimagen/vídeorender. Cultura más cobertura/fuentes/textintegrity.

## Cierre / aprendizaje / mejora
Conservado experto=calificación por dominio, no solo hardware. Nuevo tool ahorra
revisar huellas a mano y separa metadata/pesos. Sin skillnueva. Siguiente ajuste:
validar candidatoGitHub con tensoresreales y protocolo pareado; conservar regresiones.
KVcompleto y demás gates siguen en backlog, no prioridad principal. DOCXcongelado
intacto; docs/audit-2026-11-21 sin tocar. Suite y ledger cierre registran validación.
