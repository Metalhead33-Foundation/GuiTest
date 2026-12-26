# Blur {#doc_blur}

*Ping-pong buffers, box and Gaussian convolution, Kawase downsampling, and the bokeh exception*

Status: note - It records the reasoning behind the blur family and the
pieces that are implemented: the **ping-pong buffer** (`Lib/Lotte/GFX/LtePingPong.hpp`), the
separable **box and Gaussian blur** (`Lib/Lotte/GFX/LteBlur.hpp`), the **bloom chain**
(`Lib/Lotte/GFX/LtePostChain.hpp`, §7) and the **dual Kawase** blur as a compute pass over
`Gfx::StorageTarget` (`Lib/Lotte/GFX/LteDualKawase.hpp`, §5), and the **bokeh depth-of-field
gather** (`Lib/Lotte/GFX/LteDofPass.hpp`, `Lib/Lotte/GFX/LteBokehDof.hpp`, §6). Each ships with
its CPU reference.
Audience: whoever writes the next blur-family pass, and whoever wonders why the tree owns a
two-buffer helper before it owns a blur.

Blur is the entry point to the post chain, not a decorative effect. Bloom is a blur of the
bright parts; depth of field is a blur whose radius depends on depth; the temporal and spatial
denoisers behind screen-space effects are blurs; and a grade applied to a noisy image is a blur
of the wrong kind - the point being that the same three primitives (a separable convolution, a
downsample, a two-buffer swap) appear in all of them.

## 1. The ping-pong buffer (implemented)

A pass cannot read the buffer it writes. That is not a performance rule but a correctness one:
the same texel would be sampled after being overwritten within the same draw, and on tiled
architectures the result depends on tile order. Multi-pass processing therefore needs **two
buffers of identical shape** and a rule for which one is which.

`Lotte::Gfx::PingPong<T>` is that rule, and nothing else:

| Member | Meaning |
|---|---|
| `read()` | the buffer a pass samples |
| `write()` | the buffer a pass renders into |
| `swap()` | promotes `write()` to `read()`; moves **no data** |
| `readIndex()` | `0` or `1`, for logging and for tests |

It is a template over the storage type because the pattern is about two buffers, not about
textures: `PingPong<std::vector<float>>` in a CPU reference, `PingPong<Image2D<PixelRGBA_U8>>`
for an intermediate image, `PingPong<Lotte::Texture>` for the GPU. The GPU case gets a helper -
`createPingPongTexture(factory, format, width, height)` - which records two `CreateTexture2D`
commands with *identical* descriptions, because the two sides are swapped into the same binding
slot and a difference in size or format would show up as a pass that changes shape every other
frame. `isValid()` overloads exist for the texture pair (both handles live) and the image pair
(same extents).

Two habits the class cannot enforce, so this note does:

1. **`swap()` after recording, never before.** A forgotten swap does not crash; the next pass
   reads the buffer it just wrote, and the picture is simply wrong.
2. **The parity belongs to the caller.** After an even number of passes `read()` holds the
   original image again; after an odd number it holds the result. An effect that runs a
   variable number of passes either fixes the parity or blits the final image into its
   destination.

## 2. Box blur

A box blur replaces each pixel with the **unweighted** average of its neighbours inside a
`w x w` window (`w = 2r + 1` for radius `r`). It is the simplest convolution there is, and it
looks like one: a single pass leaves square-shaped halos and a visible flatness, which is why it
is discouraged *as a final filter* and used constantly as a building block.

The cost question is where implementations diverge:

| Form | Taps per pixel | Notes |
|---|---|---|
| Naive 2D | `w^2` | every sample fetched once per pixel; discouraged |
| Separable 2D | `2w` | horizontal then vertical pass; **mathematically identical** to the 2D window because the box kernel is a product |
| Running sum | `O(1)` per pixel per axis | slide the window: add the entering column, subtract the leaving one; exact, but sequential |

The separable saving is the one worth memorising. At 1920x1080 with `r = 20`:

```text
naive   (2r + 1)^2 = 41 * 41 = 1681 taps per pixel
separable 2(2r + 1) = 82 taps per pixel
saving  1 - 82 / 1681 = 95.122 %
```

The 95.122 % figure is not a benchmark; it is that division. It is also why *no* production blur
is written the naive way - the separable form is not an approximation of the 2D box, it is the
same convolution.

Edge handling is a design decision, not an implementation detail: clamp-to-edge keeps the
brightness at the border, zero-padding darkens it (the classic "vignette" from a naive blur with
an unnormalised kernel), and the running-sum form needs the same choice encoded in its initial
window. This tree's convention is **clamp-to-edge**, because every sampler the engine creates
defaults to it and a border that darkens is a bug the eye notices.

## 3. Why repeated boxes approximate a Gaussian

One box pass convolves the image with a rectangle. Two passes convolve it with the *autocorrelation*
of the rectangle - a triangle. Three passes give a piecewise-quadratic bell. This is the central
limit theorem in disguise, and it is the reason the "three box passes" recipe is everywhere.

The arithmetic is worth keeping, because it lets a blur budget be chosen rather than guessed:
a box of width `w` has variance `(w^2 - 1) / 12`, and variances **add** under convolution. So
`n` passes of width `w` approximate a Gaussian with

```text
sigma ≈ w * sqrt(n / 12)        (n = 3  ->  sigma ≈ w / 2)
```

That is also the cheap way to check a GPU blur against a CPU reference: match the variance, not
the weights. A three-pass box at `w = 9` is a `sigma ≈ 4.5` Gaussian; the same `sigma` from a
true Gaussian kernel needs a support of about `3 * sigma = 13` texels per axis.

What repeated boxes do *not* fix is the corners of the kernel: a box is anisotropic at 45°, and
the artefacts land there. For bloom, where the blur runs at quarter resolution and is then added,
that is invisible. For a depth-of-field or a grade-wide softness it is not, which is why those
want a real Gaussian (or Kawase, §4).

## 4. Gaussian blur

A Gaussian blur weights the neighbours by `exp(-d^2 / (2 sigma^2))`, normalised so the weights
sum to one. Two properties make it the preferred filter:

- **Separability.** An isotropic Gaussian is a product of two 1D Gaussians, `G(x, y) = G(x) G(y)`,
  so the same two-pass trick as the box applies, with the same `w^2 -> 2w` saving and *no*
  approximation.
- **A defined support.** Beyond about `3 sigma` the weights are below 0.3 %, so a kernel is
  truncated there and renormalised. That is what makes the tap count finite and the shader
  writable without a loop-bound argument.

Implementation choices that matter more than the weights:

- **Sample in HDR, before tonemapping.** A blur of tonemapped values bleeds a clamped highlight
  into its neighbourhood as grey; the same blur of HDR radiance keeps the highlight and lets the
  tonemap decide. This is the argument that puts the grade after the curve (§5.7 of
  `RENDERING_ROADMAP.md`), and it is why the example at the top of this note creates its pair with
  `RGBA16F`.
- **Fixed tap count, variable sigma.** A shader compiles one loop bound; the *weights* come from a
  uniform block or a small texture, so a quality tier changes the filter without another module.
- **The kernel is separable but the *image* is not.** Two 1D passes equal one 2D Gaussian only when
  both sample the same source - which is exactly what the ping-pong pair guarantees and a single
  texture cannot.

## 5. Kawase blur

Kawase's insight is that the GPU's bilinear filter *is* a two-tap average, so a box blur can be
assembled from fewer fetches than it has texels - and that the same trick can halve the resolution
on every pass, which quarters the work each time.

The two ingredients:

1. **Bilinear midpoint taps.** Sampling at the midpoint between two texels fetches the average of
   both for the price of one. Four such taps at the diagonal half-texel offsets, plus the centre,
   cover a `5 x 5` neighbourhood in **five** fetches instead of twenty-five; the reference
   implementation lands at nine taps across its two passes, which is where the "25 -> 9" figure
   comes from.
2. **Downsampling.** Each pass writes into a buffer at half the size of its input. The effective
   kernel radius in *screen* space doubles per pass while the per-pass cost falls by four, which is
   why Kawase blurs look cheap and why they get wide quickly.

What this costs in fidelity: the result is a box approximation evaluated on a coarser grid, so
fine detail is lost on the first downsample and cannot come back; the kernel is a stack of boxes
with the corner anisotropy of §3; and the bilinear assumptions (texel-centre alignment, clamping)
must hold, which is a reason to keep target extents even and to sample with clamp-to-edge.

That trade is exactly right for **bloom**, where the blur is a wide, low-frequency glow added to a
sharp image; it is wrong for anything the eye reads as a lens (§6). The usual bloom chain is
therefore Kawase-style downsampling with a Gaussian-ish upsample - and it is tractable here at all
only because of the ping-pong pair plus a render target that can be sampled (§3.2 of
`RENDERING_ROADMAP.md`, implemented in `GFX/LteRenderTarget.hpp`).

The standalone construction is `Gfx::DualKawasePass` (`Lib/Lotte/GFX/LteDualKawase.hpp`,
`Shaders/dual_kawase.comp.hlsl`): a down kernel of centre 4 plus four diagonal half-texel taps
over 8, an up kernel of four axis taps over 1 and four diagonal taps over 2 divided by 12, and a
chain of halving levels (`levels` 1..6) that writes and reads back. It is a **compute** pass over
`Gfx::StorageTarget` (`GFX/LteRenderTarget.hpp`), not a fullscreen fragment pass: a storage image
needs no rasterizer state and the dispatch is sized to each level, and `recordImageBarrier` orders
the write behind the next read. The fragment form is still the reference semantics, and the CPU
reference (`dualKawaseDown`, `dualKawaseUp`, `dualKawaseBlur`) is the same arithmetic the shader's
linear sampler performs - the `[blur][kawase]` tests pin the weights, clamp and orientation.

## 6. Bokeh blur, and why it is a different animal

Depth of field from a real lens is not a smoothing of the image: it is the **convolution of the
image with the aperture's shape**. A circular aperture produces a disc whose edge is sharp - the
bokeh highlights a photographer recognises - and a polygonal diaphragm produces the matching
polygon. That is why a Gaussian applied by depth cannot substitute for it: it is the wrong kernel,
not a cheaper one.

The shape also breaks every optimisation above:

- **It is not separable.** A disc is not a product of two 1D kernels, so the `w^2 -> 2w` trick does
  not apply.
- **It is not a box, so bilinear midpoints do not help.** Kawase assembles boxes; an aperture is
  not one, and averaging across the disc's edge would round it off - which is precisely the feature
  being drawn.
- **The radius varies per pixel.** The circle of confusion is a function of depth, so neighbouring
  pixels do not share a kernel, and the half-resolution shortcuts lose the depth discontinuity that
  makes the effect read as depth rather than as blur.

The practical implementations are therefore **scatter-as-gather**: sample the neighbourhood with a
golden-angle spiral (137.5°) or another low-discrepancy pattern, scale the radius by the circle of
confusion, and accept noise that a small second blur or a temporal accumulation cleans up. Tiled
gathers exist for wide apertures, and they are why depth of field is tier 3 rather than tier 2: it
needs the depth buffer *after* transparency and, realistically, a temporal resolve to look like a
lens instead of like noise.

## 7. What this engine will build, and on what

The order is deliberate: each row stands on something that exists by the time it is written.

| Step | Uses | Status |
|---|---|---|
| Ping-pong buffers | `GFX/LtePingPong` | **implemented**, with `[pingpong]` tests |
| Box blur, separable, fixed radius | ping-pong, `StorageTarget`, compute pass | **implemented** (`Gfx::blurImage`, `Gfx::BlurPass`, `Shaders/blur.comp.hlsl`, `[blur]`) |
| Gaussian blur, fixed tap count | the same, plus kernel weights in a uniform block | **implemented** (`Gfx::BlurPass` box/Gaussian modes, `[blur]`) |
| Kawase downsample/upsample | ping-pong at several sizes; sampled render targets | **implemented** as the compute pass `Gfx::DualKawasePass` (`Shaders/dual_kawase.comp.hlsl`, `[blur][kawase]`) over `Gfx::StorageTarget`; the bloom chain also records the 2x2 area downsample (`Shaders/bloom_downsample.comp.hlsl`, `[bloom]`) |
| Bloom | Kawase plus the grade pass's tonemap chain | **implemented** (`Gfx::BloomPass`, `Gfx::BloomPyramid`, `UnitTests '[bloom]'`) - bright pass, half-res level 0, halving downsamples, 0.5/0.5 combine walk |
| Bokeh depth of field | depth-aware gather, tiling, temporal resolve | **implemented** (`Gfx::DofPass`, `Gfx::BokehDofPass`, `bokeh_{coc,fill,gather,composite}.comp.hlsl`, wired into `HdrChain`, `[postchain][dof][bokeh]`) |

Each of them is testable the way the light clusters and the grade are: a **CPU reference** that
implements the same convolution, and a shader asserted against it at fixed sample points. A blur is
arithmetic on a grid, so it does not need a GPU to be proved - which is also why the ping-pong
buffer could be written, tested and reviewed before any blur existed.

## 8. Deliberately not planned

- **A naive `w x w` blur in production.** It is here as the baseline that justifies the separable
  form, not as something to ship; the 95.122 % above is that argument.
- **In-place blurs.** Every "single pass" blur that writes to its own input relies on the driver
  not reordering texel reads. The ping-pong pair exists so that this is never tempting.
- **FFT convolution.** It wins for kernels too large to sample (a hundred texels and up) and costs
  a transform, a twiddle table and a padding scheme. Bloom and depth of field stay far below that,
  where the log factor does not beat the tap count.

## References

- [`index.md`](index.md) - the graphics node this note belongs to.
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) - §3.2 (a pass that owns a target), §5.7 (HDR,
  tonemapping, bloom, depth of field) and §5.10 (the grade the blur feeds).
- [`MATERIALS.md`](MATERIALS.md) - the material model the grade and the post chain read from.
- `Lib/Lotte/GFX/LtePingPong.hpp` - the implemented two-buffer pattern, documented in place.
- `Lib/Lotte/GFX/LteBlur.hpp` - the implemented separable box/Gaussian CPU reference and `BlurPass`.
- `Lib/Lotte/GFX/LteDualKawase.hpp` - the implemented dual-Kawase CPU reference and compute pass (§5):
  level extents, down/up kernels, the full chain, and `DualKawasePass` over `Gfx::StorageTarget`.
- `Lib/Lotte/Shaders/dual_kawase.comp.hlsl` - the compute shader the pass records.
- `Lib/Lotte/GFX/LtePostChain.hpp` - the implemented bloom chain (§7): bright pass, area downsample,
  tent upsample, and the `BloomPyramid` CPU reference that pins its energy.
- `Lib/Lotte/GFX/LteRenderTarget.hpp` - the sampled render target a ping-pong pair is made of, plus
  the `StorageTarget` and `recordImageBarrier` seam a compute pass writes through.
- `UnitTests/tests/graphics/PingPongTests.cpp` - the executable specification of the swap semantics.
- `UnitTests/tests/graphics/BlurTests.cpp` - the separable blur and dual-Kawase CPU references and
  the recorded compute op stream.
- `UnitTests/tests/graphics/PostChainTests.cpp` - the same for the bloom chain and the AA resolve.
- Masaki Kawase, *Frame Buffer Postprocessing Effects in DOUBLE-S.T.E.A.L (Wreckless)*, GDC 2003 -
  the downsampled bilinear-tap blur.
- Marius Bjørge (ARM), *Bandwidth-Efficient Rendering*, SIGGRAPH 2015 course notes - the
  mobile-oriented treatment of post-processing bandwidth and the origin of several of these
  figures: <https://community.arm.com/cfs-file/__key/communityserver-blogs-components-weblogfiles/00-00-00-20-66/siggraph2015_2D00_mmg_2D00_marius_2D00_notes.pdf>
- Garrett Gunnell, *AcerolaFX* (ReShade HDR post-processing) - reference implementations of the
  bloom, separable blur and bokeh blurs: <https://github.com/GarrettGunnell/AcerolaFX>
- Garrett Gunnell, *AcerolaFX-Godot* (Godot post-processing effects) - reference implementations of
  the Kawase and dual-Kawase blurs: <https://github.com/GarrettGunnell/AcerolaFX-Godot>
- Jorge Jimenez, *Next Generation Post Processing in Call of Duty: Advanced Warfare*,
  SIGGRAPH 2014 - the bloom/tonemap chain the blur feeds.
