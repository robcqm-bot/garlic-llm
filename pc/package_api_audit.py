#!/usr/bin/env python3
"""Export a whitelisted offline API audit snapshot; never copies a checkout/history."""
import argparse
import ast
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile
import zipfile

ROOT = Path(__file__).resolve().parents[1]
FILES = [
    "LICENSE", "chat/api.c", "chat/api.h", "chat/api_proto.c", "chat/api_proto.h",
    "chat/api_transport.c", "chat/api_transport.h", "chat/api_run.inc",
    "chat/api_memory.c", "chat/api_memory.h", "chat/telemetry.c", "chat/telemetry.h",
    "chat/lora.c", "chat/lora.h", "chat/sha256.c", "chat/sha256.h",
    "chat/spec_trace.c", "chat/spec_trace.h", "chat/spec_control.c", "chat/spec_control.h",
    "chat/spec_bench.h", "chat/spec_figures.h", "chat/assets/openapi.json",
    "chat/tokenizer.c", "chat/tokenizer.h", "chat/chat_prompt.inc", "chat/lora_files.inc",
    "tests/api_server_test.c", "tests/api_test_orbis.h", "tests/api_soak.inc",
    "tests/api_run_test.c", "tests/api_proto_test.c", "tests/api_transport_test.c",
    "tests/api_message_oom_test.c",
    "tests/tokenizer_test.c", "tests/lora_files_test.c",
    "tests/api_memory_test.c", "tests/telemetry_test.c", "tests/api_soak.py",
    "tests/api_soak_test.py", "tests/run.py", "docs/API-TRANSPORT.md",
    "docs/design/api-bug-hunt-spec.md", "docs/AUDIT-HARDENING-1.45.md",
]
SUITES = {"api_server_test.c", "api_proto_test.c", "api_transport_test.c",
          "api_run_test.c", "api_memory_test.c", "telemetry_test.c", "api_message_oom_test.c",
          "tokenizer_test.c", "lora_files_test.c"}
EXCLUDED = ["models/", "toolchain/", "build/ (original artifacts)", ".git/", "private continuity",
            "credentials/key files", "original logs/dumps", "deploy tools", "SDK binaries/headers",
            "full chat/main_api.inc and chat/expert_library_api.inc (only named integration excerpts "
            "exported; chat/main.c itself now holds neither and is just a stack of #include lines)"]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def build_metadata(data):
    # Never import the builder: its imports and command-line handling have side effects.
    tree = ast.parse(data.decode("utf-8"))
    guard = ast.dump(ast.parse('"--4b" in sys.argv', mode="eval").body)
    branches = [n for n in tree.body if isinstance(n, ast.If) and ast.dump(n.test) == guard]
    stores = [n for n in ast.walk(tree) if isinstance(n, ast.Name)
              and n.id == "VERSION" and isinstance(n.ctx, ast.Store)]
    if len(branches) != 1 or len(stores) != 2:
        raise ValueError("build version layout changed; review export metadata reader")
    target = ast.dump(ast.parse("TITLE, VERSION, TITLE_ID, SUFFIX = ()").body[0].targets[0])
    bindings = [n for n in branches[0].orelse if isinstance(n, ast.Assign)
                and len(n.targets) == 1 and ast.dump(n.targets[0]) == target]
    if len(bindings) != 1:
        raise ValueError("default build metadata missing or ambiguous")
    try:
        title, version, title_id, suffix = ast.literal_eval(bindings[0].value)
    except (TypeError, ValueError) as error:
        raise ValueError("default build metadata must be four literal strings") from error
    if (not all(isinstance(s, str) and s for s in (title, version, title_id, suffix))
            or not re.fullmatch(r"[0-9]+\.[0-9]+", version)
            or not re.fullmatch(r"[A-Z]{4}[0-9]{5}", title_id)
            or not re.fullmatch(r"[0-9]{2}", suffix)):
        raise ValueError("invalid default build metadata")
    return dict(version=version, title=title, title_id=title_id, variant="default (without --4b)",
                source="build_chat.py", source_sha256=sha(data))


def sanitized(text):
    text = re.sub(r"\b192\.168\.\d{1,3}\.\d{1,3}\b", "192.0.2.1", text)
    if re.search(r"(?i)\b[a-z]:[\\/]|RobertoQ|(?:^|[\s\"'])\\\\[A-Za-z0-9_.-]+\\[A-Za-z0-9_.-]+|/Users/|/home/[^/\s]+/", text):
        raise ValueError("private/absolute host path detected; export refused")
    return text


def runner(text):
    tree = ast.parse(text)
    lines = text.splitlines(keepends=True)
    edits = []
    for node in tree.body:
        if isinstance(node, ast.Assign):
            names = [t.id for t in node.targets if isinstance(t, ast.Name)]
            if "TESTS" in names:
                selected = [t for t in ast.literal_eval(node.value) if t[0] in SUITES]
                if {t[0] for t in selected} != SUITES:
                    raise ValueError("audit suite missing")
                edits.append((node.lineno-1, node.end_lineno, "TESTS = " + repr(selected) + "\n"))
            if "PYTHON_TESTS" in names:
                edits.append((node.lineno-1, node.end_lineno, 'PYTHON_TESTS = ["tests/api_soak_test.py"]\n'))
        if isinstance(node, ast.FunctionDef) and node.name == "find_compiler":
            replacement = '''def find_compiler(arg):
    requested = arg or os.environ.get("GARLIC_AUDIT_CC")
    if requested:
        return requested
    for name in ("zig", "gcc", "clang"):
        found = shutil.which(name)
        if found:
            return found
    sys.exit("external compiler required: --compiler PATH or GARLIC_AUDIT_CC")
'''
            edits.append((node.lineno-1, node.end_lineno, replacement))
    if len(edits) != 3:
        raise ValueError("runner structure changed; review export transform")
    for start, end, value in sorted(edits, reverse=True):
        lines[start:end] = [value]
    result = "".join(lines)
    marker = '    for flags in (["-fsanitize=address,undefined"], []) if san else ([],):'
    if result.count(marker) != 1:
        raise ValueError("compiler flags structure changed; review export")
    if result.count('    if os.name != "nt": libraries.append("-lm")') != 1:
        raise ValueError("POSIX math linkage missing; review export runner")
    compile(result, "tests/run.py", "exec")
    return result


def main_excerpt(main_api_text, expert_lib_text):
    # Since the F1 main.c module split, the telemetry state lives in main_api.inc (included where
    # the OpenAI-compatible API section used to be) and the main-loop claim/run/done call site
    # ended up in expert_library_api.inc (the last section before it in the original file).
    # chat/main.c itself is now just a stack of #include lines and holds neither marker.
    start = main_api_text.index("static OrbisPthreadMutex tel_mu;")
    claim = expert_lib_text.index("        ApiJob* api_job_now =")
    claim_end = expert_lib_text.index("        uint32_t buttons =", claim)
    return ("// REVIEW EXCERPTS ONLY: not a replacement main.c and not compiled by host tests.\n"
            "// Source: chat/main_api.inc + chat/expert_library_api.inc (chat/main.c only includes them).\n"
            "// Omitted: UI, hardware initialization and unrelated features.\n\n"
            + main_api_text[start:] + "\n// Main-loop claim/run/done call site (surrounding loop omitted):\n"
            + expert_lib_text[claim:claim_end])


VERIFY = '''#!/usr/bin/env python3
"""Verify the exported snapshot before editing or running tests."""
import hashlib
import json
from pathlib import Path

root = Path(__file__).resolve().parent
manifest = json.loads((root / "MANIFEST.json").read_text(encoding="utf-8"))
seen = set()
for entry in manifest["files"]:
    path = (root / entry["path"]).resolve()
    if not path.is_relative_to(root) or entry["path"] in seen:
        raise SystemExit("unsafe or duplicate manifest path")
    seen.add(entry["path"])
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    if digest != entry["exported_sha256"]:
        raise SystemExit("snapshot mismatch: " + entry["path"])
print(str(len(seen)) + " exported files verified")
'''


README = """# Paquete de auditoría offline de Garlic API

Empieza por `docs/design/api-bug-hunt-spec.md` y después `docs/API-TRANSPORT.md`.
`docs/AUDIT-HARDENING-1.45.md` registra las correcciones del repositorio completo;
este archivo sigue siendo un subconjunto API, no exporta todos los tools de host.
Este paquete no es un checkout completo ni permite compilar/desplegar la app PS4.
Snapshot de producto: @BUILD_VERSION@; @BUILD_TITLE@, variante predeterminada sin `--4b`.
La versión se lee estáticamente de `build_chat.py` sin importar ni ejecutar el build.
El manifiesto registra sus metadatos y el SHA256 de ese fuente (no incluido).
El spec conserva baseline histórico y correcciones
por versión para contrastar informes de agentes sobre copias anteriores.
La versión exacta está identificada en MANIFEST.json: HEAD base, dirty por whitelist,
SHA256 original/exportado y transformaciones. No contiene historial Git.

## Restricciones

Sólo tests host y loopback. No consola, LAN, FTP, payloads, despliegues ni servicios
externos. No ampliar `/health` ni LoRA. Los archivos lora/spec auxiliares sólo
permiten enlazar la ejecución API y comprobar su limpieza; no hay pesos/adaptadores.
No confundir hipótesis con bugs confirmados ni mocks con prueba de GPU/PS4.

## Compilar y probar

Requisitos externos: Python 3.10+ y compilador C disponible. Zig 0.13.x es el
compilador de referencia; GCC/Clang sirven para estos tests host. No se distribuyen
toolchain, SDK o dependencias. Ejecuta desde la raíz descomprimida:

```text
python verify_manifest.py
python tests/run.py --compiler /ruta/al/zig
```

Alternativa: colocar zig/gcc/clang en PATH. Para el soak:

```text
python tests/api_soak.py --seconds 300 --report build/audit-soak.json
```

El soak acepta `GARLIC_AUDIT_CC` para la ruta de compilador. En PowerShell:
`$env:GARLIC_AUDIT_CC = 'ruta-al-compilador'`; en POSIX:
`GARLIC_AUDIT_CC=/ruta/al/compilador python tests/api_soak.py --seconds 300`.
Las claves unit-key/fixtures son ficticias y se crean sólo bajo build local.
Los sanitizers dependen del compilador/plataforma; declarar los realmente usados.

El runner exportado selecciona @C_SUITE_COUNT@ suites C y el test Python del supervisor.
Los tests incluyen el api.c real mediante fachada orbis local; api_run.inc usa un
motor/tokenizador simulado. `review/main_api_excerpt.c` es referencia de integración,
no un archivo enlazable ni una afirmación de ABI validada en PS4.

## Privacidad y entrega

Sólo se incluyó la whitelist declarada en el manifiesto. Fuera: modelos, claves
reales, logs, dumps, SDK, binarios, historial, notas de continuidad y rutas del
propietario. Ejemplos de IP privada se transforman en la dirección documental
192.0.2.1. No ejecutar un cliente contra esa dirección: los tests usan loopback.
No se ha enviado este paquete a nadie. Devuelve hallazgos, regresiones y parches
aislados siguiendo el spec; no integrar ni publicar automáticamente.
El control automático busca rutas del propietario y selecciona archivos; no
sustituye la revisión del contenido antes de compartir manualmente.
"""


def export(out):
    out = out.resolve()
    if not out.is_relative_to((ROOT / "build").resolve()):
        raise ValueError("output must stay under local build/")
    out.mkdir(parents=True, exist_ok=True)
    sources = FILES + ["chat/main.c", "chat/main_api.inc", "chat/expert_library_api.inc", "build_chat.py"]
    before = {name: (ROOT / name).read_bytes() for name in sources}
    build = build_metadata(before["build_chat.py"])
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    dirty = subprocess.check_output(["git", "status", "--porcelain", "--", *sources], cwd=ROOT, text=True)
    manifest = dict(format_version=2, baseline_head=head, dirty_whitelist=bool(dirty), build=build, files=[],
                    exclusions=EXCLUDED, privacy="explicit whitelist; no history, logs, keys or binaries")
    exported = {}
    for name in FILES:
        text = before[name].decode("utf-8")
        transformations = []
        if name == "tests/run.py":
            text = runner(text)
            transformations.append("restricted audit suites; external compiler resolution only")
        cleaned = sanitized(text)
        if cleaned != text:
            transformations.append("private IP examples replaced with documentation address")
        exported[name] = cleaned.encode("utf-8")
        manifest["files"].append(dict(path=name, original_sha256=sha(before[name]),
                                      exported_sha256=sha(exported[name]), transformations=transformations))
    excerpt = sanitized(main_excerpt(before["chat/main_api.inc"].decode("utf-8"),
                                      before["chat/expert_library_api.inc"].decode("utf-8"))).encode("utf-8")
    exported["review/main_api_excerpt.c"] = excerpt
    excerpt_sources = ["chat/main_api.inc", "chat/expert_library_api.inc"]
    manifest["files"].append(dict(path="review/main_api_excerpt.c", source=excerpt_sources,
                                  original_sha256=[sha(before[n]) for n in excerpt_sources],
                                  exported_sha256=sha(excerpt),
                                  transformations=["named telemetry/SDK/claim excerpts only; rest omitted"]))
    exported["README_AUDITOR.md"] = (README.replace("@BUILD_VERSION@", build["version"])
                                    .replace("@BUILD_TITLE@", build["title"])
                                    .replace("@C_SUITE_COUNT@", str(len(SUITES)))).encode("utf-8")
    manifest["files"].append(dict(path="README_AUDITOR.md", exported_sha256=sha(exported["README_AUDITOR.md"]),
                                  transformations=["generated audit-only instructions"]))
    exported["verify_manifest.py"] = VERIFY.encode("utf-8")
    manifest["files"].append(dict(path="verify_manifest.py", exported_sha256=sha(exported["verify_manifest.py"]),
                                  transformations=["generated exported-file hash verifier"]))
    for name, data in exported.items():
        if sanitized(data.decode("utf-8")).encode("utf-8") != data:
            raise ValueError("unrecorded privacy transform: " + name)
    if any((ROOT / name).read_bytes() != data for name, data in before.items()):
        raise ValueError("source changed during export; retry after snapshot freeze")
    if subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip() != head:
        raise ValueError("HEAD changed during export")
    payload = json.dumps(manifest, indent=1, ensure_ascii=False).encode("utf-8")
    exported["MANIFEST.json"] = payload
    destination = out / "garlic-api-audit.zip"
    with tempfile.TemporaryDirectory(prefix="audit-stage-", dir=out) as directory:
        temporary = Path(directory) / destination.name
        with zipfile.ZipFile(temporary, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name, data in sorted(exported.items()):
                archive.writestr(name, data)
        with zipfile.ZipFile(temporary) as archive:
            if archive.testzip() is not None or set(archive.namelist()) != set(exported):
                raise ValueError("ZIP verification failed")
        temporary.replace(destination)
    (out / "MANIFEST.json").write_bytes(payload)
    (out / "garlic-api-audit.zip.sha256").write_text(sha(destination.read_bytes()) + "  garlic-api-audit.zip\n", encoding="utf-8")
    return destination


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", type=Path, default=ROOT / "build/external-audit")
    args = ap.parse_args()
    print(export(args.out))


if __name__ == "__main__":
    main()
