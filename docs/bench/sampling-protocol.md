# PR-06: protocolo de pantalla categórica, v1

Este es un plan estadístico offline, no una campaña autorizada ni un cierre del
Gate GPU. Existe el helper offline de manifiesto y validación
(pc/sampling_campaign.py); antes de recolectar sigue faltando un recolector que
registre procedencia. No usar el benchmark actual sin adaptarlo: su seed por
defecto es 1. Las 30 corridas del benchmark de rendimiento no alcanzan para este
criterio de equivalencia categórica.

## Hipótesis fijadas antes de los datos

- Escenarios: los cinco de `bench.SCENARIOS`, con prompt, temperatura y presupuesto
  de tokens incluidos íntegramente en el plan JSON. Cualquier cambio obliga a
  registrar otra versión antes del muestreo.
- Brazos: normal, fijo y adaptativo. Se compara fijo-normal y adaptativo-normal.
- Clasificador: producto de finish_reason (stop, length, other) y primer punto
  de código de la respuesta (empty, ASCII letra, ASCII dígito, other). No quitar
  espacios, normalizar ni escoger categorías después de mirar resultados.
- Son 12 categorías excluyentes por respuesta, 5 escenarios y 2 comparaciones:
  M=120 diferencias de proporciones. La unidad es una respuesta, no cada token.
- Margen absoluto por celda: delta=0.05. Error familiar alpha=0.05. Potencia
  conjunta objetivo >=80% cuando todas las diferencias verdaderas son cero.
  No se promete esa potencia para diferencias cercanas al margen.
- Las respuestas deben ser conjuntamente independientes dentro y entre brazos,
  con condiciones idénticas dentro de cada brazo. No parear semillas ni repetir
  seed=1. Política propuesta: sorteo independiente uniforme uint32 con reemplazo
  por petición; una colisión aleatoria no se elimina ni se vuelve a sortear.
  Esto define el experimento sobre semillas; no prueba que el RNG GPU sea correcto.

## Cálculo reproducible

Para n respuestas independientes por brazo y categoría Bernoulli, la diferencia
empírica Dhat satisface P(|Dhat-D|>=r) <= 2 exp(-n r²). La unión sobre M celdas
da r_alpha=sqrt(log(2M/alpha)/n). Se declara cumplida la cota categórica únicamente
si abs(Dhat)+r_alpha < delta para todas las celdas.

Para planificar potencia conjunta a diferencias cero, r_beta usa beta=0.20.
Elegir n con r_alpha+r_beta < delta garantiza probabilidad >=1-beta de cumplir
todas las cotas, bajo los supuestos. El script calcula n=12430, es decir 186450
peticiones. Es conservador y exige evaluar el coste antes de cualquier campaña.
No reducir n ni modificar categorías tras ver resultados; un plan alternativo
debe justificarse y congelarse antes de obtener sus datos.

## Herramienta local

```text
python pc/sampling_protocol.py --selftest
python pc/sampling_protocol.py --plan-out build/sampling-plan.json
python pc/sampling_protocol.py --plan build/sampling-plan.json --counts counts.json --out screen.json
python pc/sampling_campaign.py --selftest
python pc/sampling_campaign.py --identity identity.json --manifest-out manifest.json [--campaign-id HEX32]
python pc/sampling_campaign.py --manifest manifest.json --records records.jsonl --report-out report.json [--records-sha256 HEX64]
```

El modo de validación es estrictamente excluyente con la preparación y con
`--selftest`: mezclar banderas es un error controlado de argparse, sin traceback.
El manifiesto se lee en modo estricto (claves duplicadas, NaN/Infinity y anidación
excesiva se rechazan) y los registros se validan en streaming contra el plan
congelado. Se escribe UN único informe atómico (`write_json_atomic`) en
`--report-out`, sin sidecar de conteos y sin recolector. Integridad completa =>
exit 0, aunque `categorical_bound_met` sea false: la pantalla es informativa y
nunca cambia el código de salida. Datos inválidos o incompletos => informe de
error atómico y exit 2. Si el informe no puede guardarse, la salida es nonzero y
nunca anuncia que se guardó. `--report-out` no puede ser alias (ortografía
resuelta, hardlink o symlink) del manifiesto, de los registros ni del propio
módulo; en preparación, `--manifest-out` tampoco puede serlo del módulo. Los
rechazos no sobrescriben nada.

## Estado de implementación (M3) y foto del preregistro

La implementación actual es solo manifiesto + validación offline: preparación del
manifiesto y validación streaming de registros. No hay recolector ni red. Los
campos congelados del plan JSON (por ejemplo el literal histórico
`collection_status="planning only; campaign provenance manifest and collector not
implemented"`) son una foto del preregistro, no un estado actual: se dejan
intactos porque cualquier edición cambia `plan_sha256`, y el plan, su hash y n no
se tocan. Este helper no acredita procedencia, equivalencia GPU ni independencia
conjunta (IID): `provenance_verified` y `gpu_gate_closed` permanecen false en
todos los informes y en toda salida del CLI, pase lo que pase la validación.

El evaluador exige el plan exacto soportado y su SHA256 canónico, los cinco
escenarios, los tres modos, todas las categorías y exactamente n observaciones
por brazo. Rechaza conteos negativos, bool, fraccionarios, incompletos o excesivos.
El JSON de conteos tiene schema_version=1, plan_sha256 y counts, donde counts
anida escenario -> modo -> categoría -> entero. No interpreta archivos remotos.

Siempre publica provenance_verified=false y gpu_gate_closed=false: los agregados
no acreditan independencia, semilla, ausencia de errores, modelo o condiciones.
Una cota no cumplida significa que esta pantalla no demuestra equivalencia;
no significa por sí sola que la distribución sea distinta. Una cota cumplida solo
cubre estas categorías gruesas, nunca la distribución completa de secuencias.

## Antes de una futura colección

Congelar hashes del plan, modelo, tokenizer, kernels y configuración, versión de
app, consola/firmware, orden intercalado y política de semillas. Conservar registros
por request_id: seed, escenario, modo confirmado, texto/finish_reason, errores y
condiciones. Restablecer el contexto de conversación por muestra. No sustituir
errores ni descartar respuestas: si hay fallo, detener la campaña y registrar el
motivo; no cerrar el criterio con una selección de éxitos. Verificar primero
que las respuestas caben sin truncamiento de transporte. Los conteos se derivarán
de esos registros mediante el clasificador congelado, no manualmente tras observar.

La auditoría del sampler, RNG, aceptación/residual y commit de cachés GPU sigue
siendo necesaria. Esta pantalla complementa el oráculo exacto de probabilidades
conocidas y la futura evidencia GPU; no los reemplaza.

## Aprendizaje y mejora del flujo

Calcular tamaño/potencia antes de medir revela experimentos demasiado costosos.
No reutilizar automáticamente un harness de rendimiento para inferencia estadística:
su semilla fija y unidad de observación pueden invalidar el análisis. Los dos
helpers offline de sampling forman parte de `python tests/run.py` para no olvidar
sus verificaciones. No se necesita otra skill para este procedimiento acotado.
