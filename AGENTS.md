**Never EVER put Makefiles, executables, libraries, .o files into any folder outside "build"! The "build" folder exists for a good reason! This is a QMake project!**

**Call `make` with an explicit absolute path.** In a terminal the shell rewrites `argv[0]`, so
   GNU make derives its `MAKE` variable from the Cursor binary and recursive `make` spawns new Cursor
   windows. Work around it with:

   ```bash
   env MAKE=/usr/bin/make /usr/bin/make -j16
   ```

   The same rewrite affects `QMAKE`, so a changed `.pro` file or a new subproject
   must be regenerated explicitly with `/usr/bin/qmake6`, and recursive make must
   inherit the override:

   ```bash
   env MAKE=/usr/bin/make /usr/bin/make -j16 QMAKE=/usr/bin/qmake6
   ```

**Call the compiler through `env` too.** The `argv[0]` rewrite hits the GCC driver as well: a bare
   `/usr/bin/g++ ...` typed into the Cursor terminal resolves its own program prefix (where `cc1plus`,
   `cc1`, `as`, `ld` live) from the rewritten `argv[0]`, so it looks next to the Cursor AppImage instead
   of `/usr/libexec/gcc/...` and dies with:

   ```
   Cursor-2.1.46-x86_64.AppImage: fatal error: cannot execute 'cc1plus': posix_spawnp: No such file or directory
   compilation terminated.
   ```

   The tell-tale sign is that the diagnostic is prefixed with `Cursor-…-x86_64.AppImage:` instead of
   `g++:` (the trailing errno text is localized, e.g. Hungarian "Nincs ilyen fájl vagy könyvtár"). It
   affects every GCC on the machine (`g++`, `g++-11`, `g++-16`, …), not just one version.
   `env` re-executes the real binary with a correct `argv[0]`, so prefix it on every *direct* compiler
   call:

   ```bash
   env /usr/bin/g++ -std=gnu++2a -I. -c foo.cpp -o /tmp/foo.o
   ```

   Equivalents, if `env` is not an option: `COMPILER_PATH=/usr/libexec/gcc/x86_64-pc-linux-gnu/15/` or
   `-B/usr/libexec/gcc/x86_64-pc-linux-gnu/15/` on the command line. The version directory must match
   the active driver (`/usr/bin/g++ -dumpversion`, `gcc-config -c` → `x86_64-pc-linux-gnu-15`).
   `GCC_EXEC_PREFIX` does **not** work for this. Compiler invocations spawned by `make` (the generated
   Makefiles use a bare `CXX = g++`) are unaffected — only the first process the terminal execs is
   rewritten — which is why the normal build works while a manual `g++` does not.

   Scratch/probe programs that link the built libraries (keep them in `/tmp`, never in the repo):

   ```bash
   env /usr/bin/g++ -std=gnu++2a -ILib /tmp/probe.cpp \
     -Lbuild/Desktop-Debug/Lib/{Haruka,Euphemy,Elvavena} \
     -lHaruka -lEuphemy -lElvavena -lopenmpt -o /tmp/probe
   LD_LIBRARY_PATH=build/Desktop-Debug/Lib/Elvavena:build/Desktop-Debug/Lib/Euphemy:build/Desktop-Debug/Lib/Lotte:build/Desktop-Debug/Plugins/Gltf:build/Desktop-Debug/Plugins/Assimp:build/Desktop-Debug/Plugins/Procedural:build/Desktop-Debug/Lib/Haruka /tmp/probe
   ```

   `-ILib` is the module headers' include root: the libraries live under `Lib/`, so
   `<Lotte/LotteLib.hpp>` resolves against `Lib/` rather than the repository root.

   For a probe that uses the window layer, add `-ISandbox -ILib/Sepha` and link
   `-Lbuild/Desktop-Debug/Lib/Sepha -lSepha`; the Catch2 suite also needs the Kaldi stub libraries on
   the library path:

   ```bash
   cd build/Desktop-Debug && \
   LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Plugins/Gltf:Plugins/Assimp:Plugins/Procedural:Plugins/Bsp:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests
   ```

**Never hand-roll binary/endian I/O (`readLe*`, `writeLe*`, `readBe*`, `writeBe*`, `putLE*`,
`putU*`, `getU*`, `appendU*`, `appendLe*`, `readWord`, `writeWord`, or manual byte-shift/`memcpy`
integer codecs) in `Lib/`, `Plugins/`, `Sandbox/`, or `UnitTests/`.** Always use
`Elv::Io::DataStream<Elv::Util::Endian::Little>` or
`Elv::Io::DataStream<Elv::Util::Endian::Big>` (`<Elvavena/Io/ElvDataStream.hpp>`) over:

- `Elv::Io::Device&` directly, when you already have a device;
- `Euph::Io::MemoryDevice` (`<Euphemy/Io/EuphMemoryDevice.hpp>`) for growable writable buffers and
  synthetic test payloads;
- `Euph::Io::StaticBufferWrapper` (`<Euphemy/Io/EuphBufferDevice.hpp>`) for fixed-size writable
  headers/buffers with zero heap allocation;
- `Euph::Io::ConstBufferDevice` (`<Euphemy/Io/EuphConstBufferDevice.hpp>`) for read-only
  `std::span<const std::byte>` parsing;
- a local `DeviceLike` adapter inside `Elvavena` itself (which sits below `Euphemy`).

Use `Elv::Io::BitReader`/`BitWriter` (`<Elvavena/Io/ElvBitStream.hpp>`) for bit-packed wire
protocols and `Elv::Util::convert_endian` (`<Elvavena/Util/Serialization/ElvEndianness.hpp>`) for
single in-place byte swaps. Watch two `DataStream` gotchas: its default endianness is
`Elv::Util::Endian::Big` (always spell it out), and `std::array`/`std::span` transfer raw bytes
whereas `std::vector`/`std::string`/`std::string_view` transfer a `uint32_t` length prefix (plus
trailing NUL for strings). `UnitTests "[docs]"` enforces this rule automatically and fails on
violations.

**Documentation is checked, not remembered.** A header, a note or a module README is part of
   the generated reference: `doxygen Doxyfile` writes `build/doxygen/html/` and must report
   nothing, and `UnitTests "[docs]"` checks the Markdown tree (note ids, folder indexes,
   module pages, "References is last"). Run both after touching a header or a `.md` file;
   `docs/DOCUMENTATION.md` is the policy they enforce. The render never writes into the
   source tree.

Whenever calling `git`, always use `--no-pager`.

**Be frugal with this machine's memory. It has 32 GiB and the desktop crawls below ~10 GiB free.**
   This is not theoretical: twice, the *harness's own* process tree (not this application) reached
   about 28 GiB while an agent was running things here, and the machine had to be rebooted once.
   Both times the cause was the same three-way combination:

   - **A child left attached to the output capture.** `cmd &` and `nohup cmd &` do not detach; the
     harness keeps reading that pipe and only appends to what it holds, so the capture grows for as
     long as the child lives. The harness says so itself — *"background processes still running;
     their output is no longer captured"* is the warning, not an all-clear.
   - **A very chatty producer.** `UnitTests` writes ~24 000 assertion lines and dumps whole recorded
     operation lists on failure; a windowed program logs per frame and never exits on its own.
   - **Re-reading that capture.** Each `tail`/`grep`/`cat` inside the same session touches what has
     already accumulated, so the cost compounds instead of resetting.

   The rules that follow from it:

   - Run synchronously, redirect to a file, and read back a handful of lines:
     `(cmd >/tmp/x.log 2>&1; echo exit=$?)` then `grep -E "…" /tmp/x.log`. Never print a whole log.
   - Never `nohup … &` followed by `sleep` and a poll. If a run genuinely must outlive the command,
     detach the pipe as well as the process: `setsid cmd >/tmp/x.log 2>&1 </dev/null &` — `setsid`
     **and** `</dev/null`, because either one alone still leaves the pipe attached.
   - Put a `timeout` on anything long-lived, even synchronously (`timeout 60 …`). A program with no
     natural end is a leak with a schedule.
   - **Do not run windowed programs on the developer's display** — neither `Sandbox` without
     `--headless` nor `UnitTests` unrestricted: windows appear on their desktop, the process never
     exits, and the capture rules above turn that into the 28 GiB case. Captures belong to
     `Sandbox --headless --steps <file>`; verification belongs to narrow Catch2 filters
     (`"[bsp]"`, `"[docs]"`) rather than the whole suite.
   - Leave `Sandbox`'s own guard alone: `main()` caps the address space with `RLIMIT_AS`
     (default 6 GiB, `--memory-limit=<MiB>`). It is deliberately far above the program's needs
     because the cap counts what the graphics driver and the script engine *reserve*; 2 GiB was
     already too small to finish a start-up.
   - Check before and after: `free -g`, `pgrep -x Sandbox`, `pgrep -x UnitTests`. If a run was left
     behind, `pkill -x` it rather than starting a second one.

## Where the project's rules live

The rules above are about *running things in this repo*. Every other policy has one
document that owns it; read the owning document before changing behaviour, not this file.

| Topic | Document |
|---|---|
| JSON/YAML, enums, localization keys, noise, CSS in themes | [`docs/PROCEDURAL.md`](docs/PROCEDURAL.md) |
| Adding a type that may already exist (containers, conversions, samplers, geometry helpers) | [`docs/REUSE.md`](docs/REUSE.md) |
| GUI layout on a virtual canvas, the localization loader | [`Sandbox/README.md`](Sandbox/README.md) |
| Anything about shaders: authoring, offline compilation, no vendored compiler, no run-time compiler | [`docs/graphics/SHADERS.md`](docs/graphics/SHADERS.md), [`docs/graphics/OFFLINE_SHADERS.md`](docs/graphics/OFFLINE_SHADERS.md) |
| Cache keying (`gl/`, `gles/` program binaries) | [`docs/graphics/SHADER_CACHE.md`](docs/graphics/SHADER_CACHE.md) |
| Assembling SPIR-V from code or from a graph | [`docs/graphics/SPIRV_ASM.md`](docs/graphics/SPIRV_ASM.md) |
| Which host compiler can produce what | [`docs/graphics/SHADER_PROVENANCE.md`](docs/graphics/SHADER_PROVENANCE.md) |
| Comment style, note ids, the doc tree and its checks | [`docs/DOCUMENTATION.md`](docs/DOCUMENTATION.md) |
| What a module implements, and what is still a TODO | [`docs/modules/index.md`](docs/modules/index.md) |
| Adding or changing a plugin (`Plugins/`, what a plugin is, its build wiring) | [`docs/PLUGINS.md`](docs/PLUGINS.md) |
| What the engine owns versus what a converter does (glTF, Assimp, canonical formats) | [`docs/ASSET_PIPELINE.md`](docs/ASSET_PIPELINE.md) §3 |
