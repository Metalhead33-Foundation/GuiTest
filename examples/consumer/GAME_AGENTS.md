# Agent rules for a game built on MhLib

> Template: copy this file to the game repository's root as `AGENTS.md` and fill in the
> placeholders (`<Game>`, build commands, test commands). It lives in MhLib as
> `examples/consumer/GAME_AGENTS.md` so that it is not mistaken for rules of the engine itself.

## Layout

| Path | What it is |
|---|---|
| `extern/MhLib/` | The engine: a git submodule, pinned to one commit. A real checkout, not a copy. |
| `build/mhlib-prefix/` | The engine installed by `scripts/bootstrap-mhlib.sh` (gitignored). |
| `build/game/` | The game's own build (gitignored). |

The game builds against the **installed** engine (`find_package(MhLib CONFIG)` or `MhLib.pri`),
never against `extern/MhLib/` sources directly. All build output stays under `build/`.

## Reading the engine

Before writing game code that touches an engine subsystem, read the engine's documentation at
the pinned commit, not from memory and not from a newer copy online:

- `extern/MhLib/README.md` and `extern/MhLib/docs/index.md` - the map;
- `extern/MhLib/docs/tutorials/` - task-oriented walkthroughs, including the road to a game;
- `extern/MhLib/docs/modules/index.md` - what each module implements and what is still a TODO;
- the module headers themselves (`extern/MhLib/Lib/<Module>/`), which are the reference.

If the documentation and the headers disagree, the headers win; note the discrepancy.

## Changing the engine

The engine is editable from here: a gap found while making the game is fixed in the engine and
propagated back, not worked around in the game. The rules exist to keep the two histories clean.

1. **Is it an engine gap?** A fix belongs in the engine when it is general - any game would want
   it. Game-specific behaviour stays in the game, plugged into an engine seam (an interface,
   hook, callback, plugin). If the seam is missing, adding the *seam* is the engine change.
2. **Branch in the submodule.** Work on a topic branch inside `extern/MhLib`
   (`git -C extern/MhLib switch -c game/<game>/<topic>`), never on a detached HEAD and never in a
   separate fork of the engine repository.
3. **Follow the engine's own rules.** Inside `extern/MhLib/`, its `AGENTS.md` applies in full:
   its build commands, its targeted test tags, `UnitTests "[docs]"`, `doxygen Doxyfile`, and its
   documentation policy. An engine change without its engine test is not done.
4. **Separate commits.** Commit the engine change inside the submodule first. Then, in the game
   repository, commit the submodule pointer bump together with the game code that needs it. Never
   mix engine and game edits in one commit, and say which engine commit the game now requires.
5. **Re-install, then build the game.** Run `scripts/bootstrap-mhlib.sh` after every engine
   change; the game only ever sees the installed engine.
6. **Land it upstream.** The topic branch is merged into the engine's main branch, and the
   submodule is re-pointed at the merged commit. A game must not stay pinned to an unmerged
   engine branch longer than the task that created it.
7. **Report engine changes separately.** In a task summary, list engine changes apart from game
   changes, with the engine branch and commit.

When unsure whether a change is an engine change, ask before making it.

## Runtime layout

The shipped game is one directory: the executable plus every engine shared object - linked
libraries, the Kaldi backends (`libKaldiVK.so`, `libKaldiGL.so`, ...) and the WasmJIT code
generators - side by side, as in Unreal (1998). The engine loads backends from the executable's
directory first. `mhlib_deploy_runtime()` (CMake) and `CONFIG += mhlib_deploy` (QMake) produce
that layout after every build; do not add `LD_LIBRARY_PATH` workarounds.

## Commands

```bash
scripts/bootstrap-mhlib.sh                                    # build + install the engine
cmake -S . -B build/game -DCMAKE_PREFIX_PATH=build/mhlib-prefix
cmake --build build/game -j16
# <Game>: test command(s) here
```
