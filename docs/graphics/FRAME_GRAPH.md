# The frame graph {#doc_frame_graph}

*Passes, resources and dependencies - the interface, and the stub that proves the ordering*

Status: revision 1 — 2026-11-28. `Lotte/GFX/LteFrameGraph.hpp` and `.cpp` hold the interface and
one implementation, `LinearFrameGraph`, covered by `UnitTests '[lotte][framegraph]'`. The graph
schedules; it does not record, allocate or synchronise. Everything device-side is deferred and
listed in §5.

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

None of the following is in this tree, and none of it belongs in a scheduler that has no
backend:

- **Barriers.** The hazard list is the input; the emitter must know each backend's barrier
  vocabulary. Kaldi has the command opcodes; the graph does not speak them yet.
- **Transient allocation and aliasing.** Two resources with disjoint lifetimes can share one
  device allocation. That needs sizes, formats and a lifetime analysis, so it waits for the
  resource descriptions.
- **Queue assignment and async compute.** Splitting the graph into a graphics and a compute
  queue is a scheduling decision the hazard list enables but does not make.
- **Dead-pass culling.** A pass whose outputs nobody reads can be dropped; with the current
  model the last writer of an unread resource is simply executed.
- **Recording.** Turning the plan into `Kld::GfxOp` streams is the renderer's job, and there is
  no renderer yet.
- **A GPU test.** The stub is CPU-only; when a backend exists, the plan can be compared against
  the recorded command stream.

## References

- [`index.md`](index.md) — the graphics node of the note tree this page belongs to.
- `Lotte/GFX/LteFrameGraph.hpp` — the interface, the record types and `LinearFrameGraph`,
  documented declaration by declaration.
- `UnitTests/tests/FrameGraphTests.cpp` — the executable specification of the scheduler.
- [`CULLING.md`](CULLING.md) — the pass that fills the depth resource an occlusion pass reads.
- `Kaldi/KldCommandBuffer.hpp` — the command stream a graph will eventually record into.
