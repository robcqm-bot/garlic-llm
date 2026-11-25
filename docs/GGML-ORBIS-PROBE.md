# Isolated GGML visual operator probe (s077)

This is a concrete prerequisite for a native image renderer, not an image model
integration. Garlic's C99 core, package contents and native API remain unchanged.
No GGML library was added to the default build. Optional probe source:
`pc/probes/ggml_visual_probe.c`.

## Pinned dependency and platform adaptation

The studied stable-diffusion.cpp commit pins `leejet/ggml` submodule revision
`eeda9ec48fc84a3df0bb9dcc19ae9053075a2539`. The verified .gitmodules file identifies
the actual fork, not an assumed ggml-org checkout. 129 bounded source/header/CMake
files (about6MB) were verified by Git blob into build/hardware-s077/ggml-source;
its MIT license is retained there. Receipts record original SHA256 for every file.
This is an isolated source study, not a new installed runtime dependency.

CMake and Ninja were already installed. Static CPU builds disabled dynamic
backends, OpenMP, LLAMAFILE and automatic downloads. Native flags use the existing
OpenOrbis SDK/FreeBSD target, btver2, PIC and _GNU_SOURCE; AVX and F16C are enabled,
AVX2 and FMA disabled. Host reference libraries use a portable SIMD baseline with
AVX/AVX2/F16C/FMA disabled. Do not infer native performance from the host build.

Only one upstream source adaptation was made: guard the FreeBSD-only
`#include <pthread_np.h>` with `!defined(__ORBIS__)`. The installed SDK lacks that
header; the selected generic non-Linux affinity/priority fallback does not use
it. No math operator, thread-creation syscall or error return was stubbed out.
Original file and exact before/after SHA256 live in orbis-port-changes.json.
The native OS macro remains FreeBSD; it was not replaced with a false platform.

CMake initially stopped because the bounded source selection omitted ggml.pc.in;
that exact pinned template was fetched and verified. CMake Git autodiscovery was
explicitly disabled (GIT_EXE=OFF) to prevent a source snapshot nested in this repo
from falsely identifying Garlic's parent commit as GGML's revision. The generated
library version says unknown; the separate source receipt supplies the exact pin.

## Meaningful arithmetic checks

The probe constructs actual GGML graphs for F16-kernel/F32-input2D convolution
followed by GroupNorm. Three cases exercise padding/borders, stride2 and dilation2,
with rectangular6x5 inputs,2input/4output channels and batch2. Each runs with
one and two CPU threads. Expected convolution is an independent double-precision
nested-loop oracle. Expected normalization uses independent double-precision
population statistics over the spatial/channel groups.

Host result:2048checks,0failed; maximum convolution error0, maximum GroupNorm
absolute error2.53852695e-7. An explicit negative control alters one kernel weight
without changing the oracle:650checks fail, process exit1. Default successful
execution exits0. This shows the checks detect a real numerical discrepancy.
It does not establish correctness for every shape, reduced precision or model.

The probe itself compiles with -Wall -Wextra -Werror. Upstream public headers
repeat typedefs permitted in C11, so this optional third-party probe uses C11;
C99 with strict warnings rejects those upstream headers. Any future integration
needs a narrow C-compatible boundary rather than leaking these requirements into
Garlic's portable core. GGML's C++ internals require C++17.

## Native link evidence and hard limit

The same probe cross-compiles for OpenOrbis and links as an x86-64 ELF using
libggml/libggml-cpu/libggml-base plus SDK libc++, libc++abi, libc++experimental,
libc, libm, pthread and kernel libraries, grouped with the normal OpenOrbis link
script and crt1.o. Missing symbols were not ignored. A separate minimal C++17
probe including vector/mutex/thread/filesystem also linked successfully.

Native ELF hashes and result receipts: validation/ggml-visual-operator-probe.json.
The native ELF has NOT run on PS4. No FSELF/package/payload was sent. Link success
does not prove SDK thread behavior, allocator limits, native numerical agreement,
GCN acceleration or a complete diffusion pipeline. There are still zero rendered
images/videos. A future manual hardware gate must execute these checks before
using the operators in a visual runtime.

Reproduction artifacts in build/hardware-s077 include orbis-toolchain.cmake,
compiler/archive wrappers, CMake caches/compile_commands.json, source manifests,
configuration/build/link logs and both host outputs. The relevant commands are:

```powershell
cmake --build build/hardware-s077/ggml-orbis --parallel 3
cmake --build build/hardware-s077/ggml-host --parallel 3
# Compile pc/probes/ggml_visual_probe.c as strict C11 with the pinned include path.
# Link against the matching host or native archives; do not mix their formats.
build/hardware-s077/ggml-visual-host.exe
build/hardware-s077/ggml-visual-host.exe --negative-control
```

The default host suite intentionally does not fetch or build this optional
third-party engine. It remains79/79 from the unchanged core; the separate native
and host probe checks above are the evidence for this source addition.
