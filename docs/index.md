# Documentation {#docs_index}

*The long-form notes, the module pages, and the rules they are written under*

Status: index - The root of the documentation tree. The headers
are the API reference, `<Module>/README.md` is the status report for that module (**what
exists, what is a TODO**), and the notes listed here are the *design reasoning* — the
things that do not fit above a declaration. The policy they are all written under is
[`DOCUMENTATION.md`](DOCUMENTATION.md).

Each row below is a `\subpage` link, which is what nests the target under this page in the
generated tree. **Adding a note** takes two steps: give its `# Title` line an explicit id
(`# Title {#doc_what_it_is}`) and add one row to its folder's index. A note that is missing
from its index, or an index that is missing from this page, fails `UnitTests '[docs]'`
([`DOCUMENTATION.md`](DOCUMENTATION.md) §11).

| Node | What lives there |
|---|---|
| \subpage docs_tutorials_index | **Start here.** Hands-on subsystem tutorials and the end-to-end roadmap to building a game on MhLib |
| \subpage docs_graphics_index | The Kaldi walkthrough, the shader pipeline, and the passes and matrices a renderer is built on |
| \subpage docs_gui_index | The control model, the widget rules, the render-surface seam and the in-game GUI roadmap |
| \subpage docs_modules_index | One page per module: status, implemented surface, TODOs |
| \subpage docs_networking_index | Netcode, the HTTP layer and the platform I/O wrappers |
| \subpage docs_text_index | The MML specification (with CSS study) and the font shaping pipeline |
| \subpage docs_wasmjit_index | The imported WasmJIT module's own note tree: core, backends, proposals, language studies and test guides |

The WasmJIT note-tree node is the module-owned `WasmJIT/docs` tree; the module page itself
is \ref mod_wasmjit, listed under [Modules](modules/index.md).

The notes that live directly in `docs/`:

| Note | What it answers |
|---|---|
| \subpage doc_asset_pipeline | Canonical engine formats, the offline asset transformation pipeline, and the longer-term Wasm/QuickJS direction |
| \subpage doc_asset_streaming | Where the engine's responsibility for assets ends, and the `.epak` archive container that carries the canonical payloads |
| \subpage doc_binary_formats | The rules a new engine-owned binary payload follows: device, stream, magic, version, compression, tests |
| \subpage doc_documentation | The comment policy, the note tree, and the checks that keep both honest |
| \subpage doc_level_formats | Post-mortem of the four clean-room level plugins (Bsp, Jkl, Build, Daggerfall), pitfalls hit, genre fit, and hybrid cell-grid + sector-portal design |
| \subpage doc_plugins | The plugin layout: what a plugin is, the build wiring, and the eight plugins (glTF, Assimp, procedural materials, four level formats, scripting) |
| \subpage doc_procedural | Why the noise, the Voronoi, the GUI forge and the theme schema are shaped the way they are |
| \subpage doc_reuse | The rule against a second copy of what the tree already has |
| \subpage doc_scripting | The TypeScript sandbox, direct-QuickJS runtime, generated bindings, `Binary` module and `Plugins/Scripting` (`QuickJS` + `WasmJIT`) |
| \subpage doc_wasi | Sandboxed WASI 0.1, 0.2, and 0.3 host implementation in `Plugins/Scripting` with PhysFS IO, network whitelist, and opt-in terminal sink |
| \subpage doc_scripting_boundary | What to expose above WASI, Quake 3 / industry precedent, the canonical 3-tier model (QuickJS, WasmJIT, opt-in native plugins), and alternative languages via `HostBridge` |
| \subpage doc_sdk_roadmap | Production-readiness gaps across Elvavena, Euphemy, Sepha, Kaldi and Lotte within the settled engine-versus-game boundary |

A note is one of five kinds, and the kind decides what a sentence in it means. The
distinction matters because a module README's TODO list, a study's verdict and a contract
all read alike.

| Kind | What a sentence in it means | Where it lives |
|---|---|---|
| **Contract / reference** | a statement about shipped behaviour; changing it needs a decision, not a commit | [`DOCUMENTATION.md`](DOCUMENTATION.md), the headers, the "Implemented" halves of the module pages |
| **Guide** | how to use the shipped thing, with worked examples | @ref docs_tutorials_index, @ref doc_kaldi_tutorial, @ref doc_shaders, @ref doc_gui_tutorial |
| **Study** | a question answered with evidence; it opens no work, and its verdict may be "boundary" | the CSS section of @ref doc_mml |
| **Status report** | a dated snapshot of implemented vs TODO for one module | every `<Module>/README.md` (@ref docs_modules_index) |
| **History** | what happened and why, not what is true today | git history; a note records the current contract, not its ancestry |

Two consequences are easy to get wrong: **"Implemented" does not imply "tested"** (the
module pages keep the two apart; coverage is recorded on the
[`UnitTests`](modules/index.md) page and in each module's TODO list), and **a TODO on a
module page is a gap, not a promise** (a design that deliberately excludes something says
so in the same list rather than leaving a checkbox that will never be ticked).
