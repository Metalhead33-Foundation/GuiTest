# Frame graph {#doc_frame_graph}

*Passes, resources and dependencies - the interface, and the stub that proves the ordering*

Status: note - `Lib/Lotte/GFX/LteFrameGraph.hpp` and `.cpp` hold the interface and
`LinearFrameGraph` (`UnitTests '[lotte][framegraph]'`), which schedules, derives a barrier plan,
plans transient aliasing, assigns passes to the graphics/compute queues and optionally culls dead
passes. `Lib/Lotte/GFX/LteFrameGraphExecutor.hpp` and `.cpp` execute compiled plans into
`Kld::GfxOp` streams with derived `OpImageBarrier`/`OpBufferBarrier` emission and physical
transient aliasing (`[framegraph][executor]`, §5).

## 1. Start from the question

| If you are about to… | Read |
|---|---|
| add a render pass and wonder where it belongs | §2 |
| ask why this is not part of a scene graph | §2 |
| implement or consume the graph | §3, §4 |
| port the scheduler to barriers, aliasing or async compute | §5 |
| look for the missing half | §5 (it is not missing by accident) |

## 2. What a frame graph is, and what it is not

A **scene graph** answers "what exists": a tree of nodes, transforms and attachments. A **frame
graph** answers "what happens this frame": a list of passes, each declaring the resources it
reads and writes, from which a scheduler derives the execution order and a barrier compiler
derives the synchronisation.

The two are independent on purpose. This tree has no scene graph yet (a genre-agnostic one is a
design question, not an implementation detail), but the frame graph's model - passes and
resources - is exactly what a renderer of any genre needs. That is why the graph comes first:
a pass list is a smaller commitment than a scene model, and every renderer has one whether it
writes it down or not.

The concepts, in the vocabulary this file uses:

| Term | Meaning |
|---|---|
| resource | a buffer, a sampled texture or a render target that passes hand to each other |
| pass | one unit of work that reads some resources and writes others |
| dependency | "pass B must run after pass A because both touch resource R" |
| hazard | *why* that dependency exists: read-after-write, write-after-read or write-after-write |
| schedule | a topological order of the passes that respects every dependency |

## 3. What the code owns

`FrameGraph` is the interface: reset, declare a resource, add a pass, compile, read the order.
It deliberately knows nothing about Kaldi handles, formats or sizes, because a graph that knew
about handles could not be tested without a device. A concrete graph is free to add those
descriptions; the seam stays.

`FrameGraphResourceDesc` carries a name and a kind (`Buffer`, `Texture`, `RenderTarget`).
`FrameGraphPassDesc` carries a name and the resource handles it reads and writes.
`FrameGraphHazard` records one ordering constraint with its kind, which is what a future
barrier compiler consumes:

| Kind | Meaning | What a backend will do |
|---|---|---|
| `ReadAfterWrite` | the reader needs the writer's data | one barrier against the writer's usage |
| `WriteAfterRead` | the writer must not clobber data still being read | one barrier, or a copy |
| `WriteAfterWrite` | two producers of one resource | one barrier; the later writer wins |

## 4. What `LinearFrameGraph` proves

The stub does three things, and each is tested:

1. **Producer binding.** A reader binds to the pass that *produces* the resource: the most
   recent write before it, or the first write after it when the producer has not been declared
   yet. That second case is the normal one, because a graph is usually built by walking a scene
   (draw this material, which needs lighting, which needs geometry), so the pass list is written
   consumer-first. Binding to the producer - rather than to "the previous pass" - is what lets
   the list be written in any order, which is the whole point of a graph.
2. **Hazard reporting.** `WriteAfterRead` and `WriteAfterWrite` are derived from the same walk
   and recorded with their kind, so the plan says not only what order to use but where a
   barrier will be needed.
3. **Refusal.** A read-write cycle has no schedule; an undeclared resource handle is a
   programming error. `compile()` returns false and `errors()` explains why, because a silently
   dropped edge produces a frame that looks correct most of the time and wrong exactly when the
   cycle's passes matter.

The schedule keeps insertion order among the passes that are ready, so two runs of the same
frame produce the same plan and a rendering difference is a bug rather than a scheduling
accident.

## 5. What a real frame graph adds

The CPU plan now includes the four pieces that do not need a device:

- **Barriers.** Every hazard becomes a `FrameGraphBarrier` before its later pass: RAW is a
  write-to-read transition, WAR is read-to-write and WAW is write-to-write. The graph names the
  resource and the access pair; a backend maps those to its own barrier vocabulary.
- **Transient allocation and aliasing.** A resource with a known `bytes` size gets a lifetime from
  its first to its last use in the schedule. Resources of the same kind and size whose lifetimes do
  not overlap share an alias slot; external and unsized resources are excluded.
- **Queue assignment.** A pass declares `FrameGraphQueue::Graphics` or `Compute`; `passesOn()` reads
  the compiled schedule for one queue. Cross-queue dependencies remain ordinary hazards.
- **Dead-pass culling.** With `setCullDeadPasses(true)`, the graph keeps only passes that write an
  `external` resource or declare `sideEffects`, plus the transitive producers of what they read.

Implemented in `FrameGraphExecutor`:

- **Recording and barriers.** `Lib/Lotte/GFX/LteFrameGraphExecutor.hpp` walks
  `LinearFrameGraph::executionOrder()`, emits `OpImageBarrier` (including MRT colour attachments
  and depth) or `OpBufferBarrier` for each `FrameGraphBarrier`, brackets active passes with
  optional `DebugLabelBegin`/`DebugLabelEnd` markers, and skips culled passes.
- **Physical transient aliasing.** Disjoint transients sharing a `FrameGraphAlias::slot` and
  compatible physical descriptors reuse a single pooled `RenderTarget`, `StorageTarget` or
  `Buffer`; incompatible descriptors sharing a byte-size slot safely receive distinct allocations.

Still deferred:

- **A live GPU test** comparing rendered output across aliased and non-aliased schedules.

## References

- [`index.md`](index.md) — the graphics node of the note tree this page belongs to.
- `Lib/Lotte/GFX/LteFrameGraph.hpp` — the interface, the record types and `LinearFrameGraph`,
  documented declaration by declaration.
- `UnitTests/tests/graphics/FrameGraphTests.cpp` — the executable specification of the scheduler.
- [`CULLING.md`](CULLING.md) — the pass that fills the depth resource an occlusion pass reads.
- `Lib/Kaldi/KldCommandBuffer.hpp` — the command stream a graph will eventually record into.
