# Compiled-shader cache: the run-time era {#doc_shader_cache}

> **Superseded.** `offline-shaders-experiment` removed the run-time shader compiler
> and with it the reason for this cache: a module is now compiled at build time and
> linked into the library, so there is nothing to hit, miss or invalidate. This note
> is kept because it is the record of what the cache measured (the answer to "is
> start-up slow because of the shader compiler?" was **no** - six stages cost under
> 3 ms) and because **one half still runs**: the per-driver linked-program cache in
> the OpenGL backends (§7.2), which Lotte can never produce. The replacement is
> described in [`OFFLINE_SHADERS.md`](OFFLINE_SHADERS.md).

*Content-addressed compiled shaders, and what they are actually worth*

Status: experiment record (revision 1 — 2026-11-28). `Lotte::Gfx::ShaderCache`
stores one compiled artefact per shader identity under
`<root>/<target>/<id>.<ext>`, and `compileShaderProgram()` consults it before it
enters the compiler. The Vulkan path is implemented and measured; the GL, GLES and
D3D directories are defined and reserved (§7). Audience: anyone touching
`Lotte/GFX/LteShaderCache.*`, the compile path, or a start-up profile.

## 1. Document map

| Section | Question it answers |
|---|---|
| §2 | Why is there a cache, and what is it not? |
| §3 | How is a shader's identity computed, and what enters it? |
| §4 | What is the on-disk layout, and why that name? |
| §5 | What does it cost and what does it save, measured? |
| §6 | What happens when an entry is missing, corrupt or unwritable? |
| §7 | What is the state of the GL, GLES and D3D artefacts? |
| §8 | Result: does this help the start-up time it was written for? |
| §9 | References |

## 2. Why a cache, and what it is not

Compiling WGSL is the only expensive thing that happens between `main()` and the
first frame: Naga parses, validates and writes SPIR-V for every stage of every
pipeline. The input is a text file and a compiler version; the output is a byte
blob. Nothing about that changes between two launches of the same build, so the
work is done once and then repeated for no reason.

The cache exists to stop the repetition, and it stops there:

- it is **not** an asset pipeline. It decides nothing about what to compile, when,
  or how; `compileShaderProgram()` is still the only place a shader becomes SPIR-V.
- it is **not** a hot-reload mechanism. A changed source is a different identity,
  so it simply misses; nothing is invalidated by hand.
- it is **not** a build step. The same class and the same ids serve a build tool
  that wants to pre-populate the directory, which is why the identity function and
  the toolchain tag are public.

The identity is the whole design. Everything else is `open`, `read` and `write`
through `Elv::Io::System`, so the cache works on PhysFS, on a plain filesystem and
on the in-memory double the tests use, and no new I/O abstraction was invented for
it.

## 3. The identity of a shader

`computeShaderId()` hashes a sequence of length-prefixed fields into a 128-bit
FNV-1a value, and the text form of that value is the file name:

| Field | Why it is there |
|---|---|
| format tag (`lotte-shader-cache/1`) | a key-layout change must not silently reuse old entries |
| toolchain tag | Naga version, bridge ABI, SPIR-V target: an upgraded compiler invalidates everything |
| source language | `wgsl` and `glsl` can both contain the same text |
| stage | one module per stage; the same source compiled as two stages is two modules |
| entry point | Naga writes one entry point per blob |
| debug-info flag | `OpSource`/`OpLine` change the bytes |
| debug name | **only** when debug info is on, because only then does the name reach the module |
| the fully include-expanded source | the text the compiler actually reads |

Three consequences are worth stating, because each one was a decision:

- **The key covers the text after `#include` expansion.** An edit to an included
  file changes the expanded text and therefore the id, without the include file
  being hashed separately - one identity, one invalidation path.
- **Nothing environmental enters the key.** Not the file name, not the mtime, not
  the window size, not the mount point. Renaming a shader or moving the project
  keeps the entry, so the cache survives a refactor that changes no bytes.
- **The identity is cross-API.** The same shader compiled for Vulkan and for D3D11
  has one id and therefore two files in two directories, which is what makes the id
  usable as a cache key for artefacts Lotte does not produce itself (§7).

FNV-1a 128 lives in `Elvavena/Util/ElvChecksum.hpp` next to the 32- and 64-bit
variants and is checked against the three published reference vectors. It is a
non-cryptographic hash and it is used as a *name*, not as a security boundary: an
attacker who can write into the cache directory owns the process anyway.


## 4. The on-disk layout

```text
<root>/vulkan/<id>.spv      the SPIR-V module itself, byte for byte
<root>/gl/<id>.glsl         reserved: SPIRV-Cross output for desktop GL
<root>/gles/<id>.glsl       reserved: SPIRV-Cross output for OpenGL ES
<root>/d3d11/<id>.hlsl      reserved: SPIRV-Cross output
<root>/d3d11/<id>.dxil      reserved: FXC/DXC output
<root>/d3d12/<id>.hlsl      reserved: SPIRV-Cross output
<root>/d3d12/<id>.dxil      reserved: DXC output
```

`<id>` is the 36-character UUID form of the hash, `8-4-4-4-12`. The `<target>`
directory is named by `Lotte::Gfx::ShaderCacheTarget` and the extension by
`ShaderArtifactKind`, and those two name tables *are* the layout: changing a name
moves every file, which is why both are enums with one name function rather than
strings assembled at the call site.

An entry is **the artefact and nothing else**. `<id>.spv` is a SPIR-V module, so
`spirv-dis` and `spirv-val` read it directly, a build tool can copy it into a
package, and the file does not have to be parsed by this class to be useful. The
price is that the file carries no checksum of its own (§6).

The default root is `/shadercache`, which under PhysFS means "inside the write
directory the application set", so the Sandbox writes
`overwrite/shadercache/vulkan/*.spv` next to its configuration.

## 5. What it costs and what it saves

The numbers below are from one machine: an eight-core desktop, a SATA SSD for the
project, and - this matters - a **mounted directory on a sleeping USB hard disk**
in PhysFS's search path. They are the whole reason this note has a §8.

| Run | Stages | Cache hits | Compiler time | Cache I/O | Files written |
|---|---|---|---|---|---|
| Cold (empty cache) | 6 | 0 | 0.9 - 2.9 ms | 288 - 305 ms | 6 |
| Warm (populated) | 6 | 6 | **0.00 ms** | **0.1 - 0.2 ms** | 0 |

The GUI renderer compiles two programs (coloured and textured) and the text
renderer one, so "6 stages" is three vertex/fragment pairs.

Two readings, and the second is the surprising one:

- **The cache does what it says.** A warm start does not enter Naga at all - the
  counter proves it, and `ShaderCacheTests` asserts it - and six entries cost a
  fifth of a millisecond of I/O to serve.

The same six entries serve the whole GL family as well: `KaldiGL` and `KaldiGLES`
consume those exact SPIR-V words and translate them to GLSL, so a warm cache removes
Naga from all three backends and there is nothing GL-specific to store (§7).
- **Six stages of Naga cost under three milliseconds.** Whatever the owner's
  2.87-second start-up is made of, it is not shader compilation. The cache cannot
  fix it, and on a cold run this machine actually pays *more* for the cache than
  it pays Naga.

The cold-run 300 ms is not the writes: writing the same six files through the same
PhysFS API takes 0.3 ms, and `PHYSFS_mkdir` is free. It is the **first miss**, which
is a search-path walk: PhysFS probes every mounted directory in order to decide that
`/shadercache/vulkan/<id>.spv` is absent, and one of those mounts is the sleeping
USB drive. Probing a missing file inside that mount costs about 300 ms on this
machine, measured directly with 20 `stat` calls on the mount (5.98 s total). The
first entry that is stored creates `/shadercache/vulkan` inside the write directory,
which is the *first* mount in the search path, so every later lookup and store is
answered without reaching the slow mount.

Two mitigations, one implemented and one recorded:

- `ShaderCache::load()` asks whether the target directory exists before it probes
  for a file. That turns a cold run's per-stage probes into one directory probe and
  keeps the cost at one slow walk per process with an empty cache. The pathological
  case that remains is a cache directory that exists while individual entries are
  missing, where each new shader pays one walk.
- An index file (one file listing the ids present per target) would remove the
  remaining probes entirely. It is deliberately not implemented: it adds write
  consistency to a cache whose current failure mode is "compile it again", and it
  should be written with the numbers of a real game shader set in hand.

## 6. Missing, corrupt, or unwritable

The cache is on the critical path of a start-up and must therefore be unable to
fail it. The rules, in the order they are applied:

| Situation | What happens |
|---|---|
| The entry is absent | a miss; the caller compiles and stores |
| The target directory is absent | a miss without a file probe (see §5) |
| The entry is present but not valid | rejected: not served, counted, and **left on disk** so the next store overwrites it |
| The store fails, or the filesystem is read-only | counted in `storeFailures` and ignored; the compile that produced the bytes already succeeded |
| The I/O system throws | treated as a miss or a failed store, never propagated |
| The cache is disabled (`iosys == nullptr`) | pass-through, and the counters still work |

"Not valid" is deliberately narrow: a SPIR-V payload must be non-empty,
word-aligned and start with the SPIR-V magic number, and a text payload must be
non-empty. There is no checksum, so an in-place bit flip inside an otherwise
well-formed module is **not** detected here; it is caught by the backend's own
validation when the module is turned into a pipeline, which is the same gate an
uncached compile faces. The alternative - a header with a CRC - would have cost the
one property §4 is built on, that the file *is* the artefact.

A torn entry can only be produced by a crash during the single `write()` that
creates it, because the cache never rewrites an entry in place and never stores a
partial buffer: `compileShaderProgram()` offers the words only after the compiler
returned them. There is no rename in the `Elv::Io::System` seam, so a
write-then-rename dance is not available; that is why the "reject and let the next
store heal it" rule exists.


## 7. The other backends: what is already true

Two claims in the first revision of this note were wrong, and checking them changed
the plan: GLAD was already installed, and the loader it generates for OpenGL ES
already had `GL_OES_get_program_binary` with both entry points, while desktop GL has
had `glGetProgramBinary`/`glProgramBinary` since 4.1. Nothing about program binaries
was ever blocked on the loader.

| Artefact | Directory | State |
|---|---|---|
| Vulkan SPIR-V | `vulkan/<id>.spv` | **implemented** - what `compileShaderProgram` reads and writes |
| OpenGL / OpenGL ES | *none needed* | **served from the same entries.** Both GL backends consume those exact words and translate them with SPIRV-Cross, so the cached module removes Naga from their start-up too and only the translation and the driver's own compile remain |
| GLSL text | `gl/`, `gles/` | the seam exists (`GlslCacheCallbacks` in `GlSpirvShader`) and is unused: the backend would have to name the entry itself, because the id Lotte derives from the WGSL never reaches it (§7.2) |
| Driver program binaries | `gl/*.bin`, `gles/*.bin` | entry points present (core GL 4.1 and `GL_OES_get_program_binary`); **implemented**: the GL and GLES backends store the driver's linked program and install it again on a warm start, which removes SPIRV-Cross *and* the driver's compile (§7.2) |
| HLSL and DXIL | `d3d11/`, `d3d12/` | blocked on Windows: FXC/DXC cannot be run or validated here, and the D3D backends do not link on Linux |

### 7.1 A rejected experiment: feeding the Vulkan module to `GL_ARB_gl_spirv`

`GL_ARB_gl_spirv` would let desktop GL take the module directly (`glShaderBinary` +
`glSpecializeShader`) and drop SPIRV-Cross from that backend, which is why it was
tried. It was measured, it was wrong, and it was reverted:

| Observation | Result |
|---|---|
| GLAD regenerated with the extension; six Sandbox stages specialized in the real window | **no error** - accepted and linked |
| What the GL window showed | near-black rectangles: no atlas texture, no glyphs |
| The same build with the path disabled | identical to the Vulkan frame, 8 pixels of cursor rounding apart |

**`ARB_gl_spirv` consumes OpenGL SPIR-V.** A Vulkan module (what Naga writes, §2) is a
different environment profile of the same format: no descriptor sets, a different
clip-space origin, different interface rules. A driver is not required to reject it,
and NVIDIA's did not - hence a link that succeeds and pixels that are nonsense. The
legal desktop chain is Vulkan SPIR-V -> SPIRV-Cross -> GLSL -> glslang (OpenGL
profile) -> OpenGL SPIR-V, which means **SPIRV-Cross is never skipped on GL**: it
feeds the glslang step rather than being replaced by the driver. Adding glslang back
would make the desktop path longer, to save a driver GLSL compile, for about a
millisecond of shader work per start-up.

So the cache stays as the table says: the GL family reads the `vulkan/` entries and
translates them. `docs/graphics/SHADERS.md` §5.1 states the same finding from the
pipeline side, and `Sandbox/README.md` documents the three-backend pixel check that
caught it.

### 7.2 The driver's linked program: `gl/*.bin`, `gles/*.bin`

A program binary is the strongest artefact available on the GL family. Installing one
skips SPIRV-Cross, `glShaderSource`, the driver's GLSL compile *and* the link - it is
the only thing that removes the driver's work rather than shortening it. Both halves
are implemented:

| Piece | Where |
|---|---|
| `glGetProgramBinary` / `glProgramBinary` (core GL 4.1) | `GlExecutorPipelines::linkProgram` |
| `glGetProgramBinaryOES` / `glProgramBinaryOES` (ES) | the same function, `KALDIGL_IS_GLES` |
| Store, key policy, entry format | `KaldiGLCommon/GlProgramCache` |
| The seam | the optional `kld_attach_shader_cache` export, probed by `KaldiContext` |

The seam is what took the design work, because a backend never sees the WGSL-derived
id - it is handed `Kld::ShaderBinaryDescriptor` and nothing else - and the HAL has no
command that returns a linked program. Rather than grow the command vocabulary, the
host hands the backend its own `Elv::Io::System` plus the cache root through one
optional export, and the backend keeps its own keys in its own namespace:

- the key is a 128-bit hash of the **dialect**, the **driver identity**
  (`GL_VENDOR`, `GL_RENDERER`, `GL_VERSION`) and the module words of every stage;
- an entry is `Kglp` + format + length + the driver blob, and a wrong magic, a length
  mismatch or a driver that rejects the blob all fall through to a normal compile.

The consequence is the one §3 predicted: two namespaces, not one. `vulkan/<id>.spv` is
named after the source; `gl/<key>.bin` is named after the driver's view of the compiled
program. Merging them needs the HAL to carry a caller-supplied key and to hand back a
linked program, which is a contract change nobody needs yet - the entries are per
backend and per driver anyway, and a program binary must not travel between machines.

Measured on this tree (llvmpipe under Xvfb, one cold and one warm run):

```text
cold: [shadercache] stored linked program (4932 bytes) as 69ae0a37-...
      [shadercache] stored linked program (5437 bytes) as c95a2690-...
      [shadercache] stored linked program (6445 bytes) as 69f56027-...
warm: [shadercache] linked program served from the cache   (x3)
      [shadercache] 6 hit(s), 0 miss(es); compiler ran 0.00 ms, cache I/O 0.21 ms
```

The warm frame is pixel-identical to the Vulkan one, which is the check that matters:
`glProgramBinary` can "succeed" and still be wrong (`GL_LINK_STATUS` is re-read after
installing, and a rejection compiles instead).

### 7.3 Out of scope, on purpose

- **A purge or a size budget.** Deleting entries correctly needs a policy (by age,
  by compiler version, by total size) and a lock against a concurrent run. The
  directory is a handful of kilobytes per shader; a manual `rm -rf` is honest until
  a game ships hundreds of megabytes of them.
- **Asynchronous compilation or loading.** The compile happens during start-up on
  the main thread today. Moving it to a worker needs the pipeline creation order to
  change, which is a bigger change than "do not compile twice".
- **A pre-population tool.** The identity function and the toolchain tag are public
  so that a build-time tool can compute exactly the same ids with `naga-cli`, but
  writing that tool is a separate step and would need the CLI's Naga to be provably
  the same revision as the bridge's (it is the same vendored crate, which is a
  start, not a proof).
- **Compression.** The artefacts are a few kilobytes; a decompressor on the start-up
  path would cost more than it saves.


## 8. Result

The cache is correct, cheap when warm, and measured - and it is **not** the answer
to the question it was built for.

| Claim | Status |
|---|---|
| A warm start never runs the compiler | proven: `compileNanos == 0` with six hits, and the words are byte-identical to a fresh compile |
| The cache survives a compiler upgrade | proven by construction: the toolchain tag is part of the id |
| The cache survives renaming a shader | proven by construction: the debug name is not part of the id |
| The GL family reuses the Vulkan entries | proven by running the Sandbox on `libKaldiGL.so` and `libKaldiGLES.so`: 6 hits, 0 misses, and the frames match the Vulkan one to within eight cursor pixels |
| The cache shortens start-up on this machine | **no**: it saves 0.9 ms of compilation and costs about 0.1 ms warm, but a cold run costs one ~300 ms search-path walk |
| Shader compilation explains the 2.87-second start-up | **no**: six stages of Naga take under three milliseconds |

The useful outcome is the negative result plus the number that produced it: the
shader compiler is roughly 0.1% of the start-up, so the remaining 2.8 seconds are
elsewhere. The ~300 ms cost of a *single missing file probe* inside the mounted USB
music directory is a strong hint about where to look next, and it is a property of
the search path rather than of the shaders: any asset lookup that has to probe that
mount pays it.

The cache is kept because a real game shader set is orders of magnitude more
expensive per stage than the GUI and text shaders measured here, and because the
mechanism - content-addressed artefacts in a per-API directory - is also how the
cross-compiled GLSL and HLSL will be stored once the backends produce them.

## 9. References

- [`Lotte/GFX/LteShaderCache.hpp`](../../Lotte/GFX/LteShaderCache.hpp) - the
  contract: identity, layout, settings, statistics and the failure rules.
- [`Lotte/GFX/LtePipeline.hpp`](../../Lotte/GFX/LtePipeline.hpp) -
  `compileShaderProgram()`, `shaderToolchainTag()` and the cache parameter that ties
  the two together.
- [`Elvavena/Util/ElvChecksum.hpp`](../../Elvavena/Util/ElvChecksum.hpp) - CRC-32C,
  FNV-1a 32/64 and the 128-bit variant the identity is built from.
- [`UnitTests/tests/ShaderCacheTests.cpp`](../../UnitTests/tests/ShaderCacheTests.cpp)
  - the behaviour above as executable specification, including the warm-run
  assertion that the compiler time stays zero.
- [`Sandbox/GameSystem.cpp`](../../Sandbox/GameSystem.cpp) - the only place that
  constructs a cache, logs its counters, and can switch it off with
  `[Graphics] bShaderCache`.
- \subpage doc_shaders - the shader pipeline itself: WGSL, Naga, and what that
  experiment cost.
- The FNV reference page for the algorithm and its test vectors:
  <https://github.com/FNV/fnv>.

