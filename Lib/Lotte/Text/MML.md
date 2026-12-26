# MML {#doc_mml}

*Metalhead33's Markup Language: the specification and the CSS integration study*

> This is the language specification; `LteMml.hpp` is the parser,
> `LteHtmlEntities.hpp` the character reference table, and `LteMarkupColour.hpp`
> the colour grammar.

**MML** - short for **Metalhead33's Markup Language** - is a hybrid of [BBCode](https://en.wikipedia.org/wiki/BBCode) and [HTML](https://en.wikipedia.org/wiki/HTML), or more specifically, a union of a subset of each, with a few unique features.

* Both the HTML/XML-style `<tag>` and BBCode-style `[tag]` are equally valid and accepted, being interchangeable in MML.
    * In practice, `<tag]` and `[tag>` are also valid, but this usage is discouraged. The adoption of a consistent scheme is encouraged instead. Nevertheless, `<` is interchangeable with `[` and `>` is interchangeable with `]`.
* Any and all code within tags - including the name of the tag itself - is case-insensitive, meaning that `tag`, `TAG`, `tAg`, etc. are all equally valid and interchangeable. It is up to the parser to convert all non-lowercase alphabetic characters to their lowercase equivalents before further processing the tag.
    * This also applies to the arguments of tags, e.g. font names and colour names. Thus, care must be taken that all fonts within a font repository are mapped to fully-lowercase names.
* During the parsing of tags, all whitespace is removed.
* Tags that have parameters must delimit the tag name and the list parameters with an equality sign `=`. For multiple-parameter tags, each parameter must be separated by comma `,`.
* [HTML escapes](https://en.wikipedia.org/wiki/List_of_XML_and_HTML_character_entity_references) are both supported and encouraged. In fact, they are mandatory for certain special characters, namely `<`, `>`, `[`, `]` and `&`. They are also encouraged for most non-ASCII characters.
* [The full palette of both basic and extended web colours](https://en.wikipedia.org/wiki/Web_colors#HTML_color_names) are supported, as well as hexadecimal RGB(A) colour codes and normalized *(0.00 - 1.00)* decimal RGB(A).
    * Due to the case-insensitive nature of the parser, care must be taken in implementations to map the web colours to fully-lowercase names, as well as support the parsing of hexadecimal numbers with lowercase letters.
    * An example to each usage would be `[color=blue]`, `[color=#00FF0000]` and `[color=1.0, 0.332, 0.75, 1.0]` respectively. For the latter two examples, the alpha-component is entirely optional, and defaults to fully opaque, if absent.

### Currently supported tags:

|               |    **Tags**    |                         **Parameters**                        |
|:-------------:|:--------------:|:-------------------------------------------------------------:|
|   Line break  |      br, p     |                              N/A                              |
|    **Bold**   |    b, strong   |                    N/A (weight 700)                           |
|    _Italic_   |      i, em     |                              N/A                              |
|   <ins>Underscore</ins>  |        u       |                              N/A                              |
| ~~Strikethrough~~ | s, del, strike |                              N/A                              |
|   <span style="font-family:Arial">Font name   |      font      |                          A font name</span>                          |
|  <span style="color:blue">Font colour</span>  |  color, colour | A colour name, hexadecimal colour or normalized colour values |
|   <span style="font-size:18px">Font size</span>   |      size      |                          A font size                          |

### Font weights

A version 5 WODF face carries its OS/2 `weightClass`, which is the face's weight;
older files and hand-built faces have none, so the weight comes from the
`FontRepository` registration instead (a non-default registration overrides the
container value). An unannotated face is treated as **normal (400)**;
`b`/`strong` are the conventional alias for **bold (700)**. Of 245 regular/bold
font pairs on the development host, 243 used exactly 400 and 700 (mean difference
299.18), which is why those values are the defaults.

MML's boolean `bold` field remains for compatibility, but the effective weight is
the numeric value used by layout and rendering. CSS `font-weight` values are
preserved numerically (100-900), with `bolder` and `lighter` resolved relative to
the parent. The SDF/MSDF/MSDFA shader shifts its sampling threshold by the
difference between the requested weight and the registered face weight; a
regular face rendered at normal weight therefore uses the same threshold as
before.

### Provisionally: `class=` and `id=` (CSS)

A tag may carry `class=` and `id=` parameters, so a stylesheet can target it. Both
spellings are accepted, because MML otherwise removes all whitespace inside a tag
and `<b class=warn>` would collapse into `bclass=warn`:

```
<b class=warning>careful</b>
<b=class=warning,id=loud>loud and careful</b>
[span class=note]
```

Class and id names are lowercased like everything else inside a tag, so write them
lowercase in the stylesheet too. They have no effect unless a stylesheet is attached;
without one they are ignored and the built-in tag behaviour applies.

## CSS integration study

> Status: **feasible, implemented as an optional module, deliberately narrow.** This
> section records what NetSurf's `libcss` can and cannot do for MML and GUI themes, what
> the integration cost was, and what we may and may not promise. The code lives in
> `Lib/Lotte/Text/LteCssStyle.{hpp,cpp}` and builds from the vendored `extern/netsurf`
> stack by default (with `LOTTE_USE_SYSTEM_CSS=1` as the host-library escape hatch).

### What libcss provides

`libcss` (`dev-libs/libcss`, version 0.9.2) is a *style resolver*, not a layout engine:
give it a node tree and it returns one computed style per node.

| Layer | Provided by libcss? |
|---|---|
| CSS tokenizer and parser (properties, values, at-rules) | yes |
| Selector matching (type/class/id/attribute, combinators, tree pseudo-classes) | yes |
| Cascade: origin, specificity, `!important`, `@media` filtering | yes |
| Inheritance (`css_computed_style_compose()`) | yes, if the caller supplies the parent chain |
| Unit resolution (`em`, `pt` -> px) | partly - see the units table |
| DOM, boxes, layout, line breaking, painting | **no** |
| Font loading (`@font-face` consumption) | **no** - it only parses the descriptors |

### Scope and verified capabilities

Locked in by `UnitTests/tests/text/CssStyleTests.cpp` (14 test cases).

#### Selectors that work

| Selector | Note |
|---|---|
| `b`, `p`, `font` | MML tags become element names |
| `.warning` | needs the provisional `class=` parameter (above) |
| `#title` | needs `id=` |
| `p b`, `p > b`, `b + i`, `b ~ i` | the element stack provides parents and siblings |
| `:first-child`, `:nth-child()`, `:not()`, `:root` | tree information is available |
| `:hover`, `:focus`, `:active`, `:visited`, `:link` | always false - rich text has no interaction or history |

#### Supported properties (the six that reach `TextAttributes`)

| Property | Effect on `TextAttributes` |
|---|---|
| `color` | colour, 8-bit precision (libcss stores `css_color`) |
| `font-weight` | numeric @ref Lotte::Text::FontWeight (100-900); `bold` = 700, `bolder`/`lighter` step relative to the parent, `normal` = 400 (`bold` flag is true for weights >= 600) |
| `font-style` | `italic` and `oblique` set `italic`, `normal` clears it |
| `text-decoration` | underline and line-through **add** along the ancestor chain |
| `font-size` | size in pixels, after unit conversion |
| `font-family` | first *named* family, lowercased (MML font repositories use lowercase) |

When a stylesheet is attached, built-in tags (`<b>`, `<i>`, `<u>`, `<s>`, `<code>`,
headings) keep their defaults through a `CSS_ORIGIN_UA` stylesheet (`CssStylesheet::markupDefaults()`),
so author rules such as `b { font-weight: normal }` outrank and undo them.

**Also used by GUI themes:** `CssElementStyle` and `computeElementStyle()` extract box
metrics and tint hints (`padding`, `border-width`, `background-color`, etc.) alongside
text attributes so `Lib/Lotte/Gui/Core/LteThemeCss.hpp` can style JSON themes with real
CSS declaration blocks.

#### Parsed and ignored (do not promise)

Layout, box, and interaction properties have no effect for MML runs: `margin`, `padding`,
`border`, `background`, `width`, `height`, `position`, `display`, `float`, `clear`,
`overflow`, `line-height`, `text-align`, `text-indent`, `letter-spacing`, `word-spacing`,
`white-space`, `text-transform`, `vertical-align`, `opacity`, `visibility`, `columns`,
`flex`, `grid`, transforms, inline `style="..."` attributes, `@import`, `@font-face`
loading, and interactive pseudo-classes.

#### Units

| Unit | Behaviour |
|---|---|
| `px` | as written |
| `em` | resolved by libcss against the composed parent style |
| `pt`, `pc`, `in`, `cm`, `mm`, `q` | converted by our adapter at `CssMetrics::deviceDpi` |
| `%` | relative to the parent size |
| `ex`, `ch` | approximated as `0.5em` (no font metrics available) |
| `rem`, `lh`, `vw`, `vh`, `vmin`, `vmax` | mapped onto the metrics |
| `xx-small` ... `xx-large`, `larger`, `smaller` | resolved by libcss with *its* table (`large` = 1.125 x `medium`, not 1.2) |

`font-size` is the only text property where units matter; everything else is length-based
and ignored for MML runs.

### Integration design

1. **Element stream.** `MmlParser` emits `onElementOpen(name, classes, id)` and
   `onElementClose(name)` through `MmlElementObserver`. With an observer attached, built-in
   attribute handlers step aside (`ownsElementStyling()`); `br` stays purely structural,
   and `p` is both an element and a line break.
2. **Provisional tag grammar.** The compactor preserves one space before `class=`/`id=` so
   `<b class=warn>`, `<b=class=warn,id=loud>` and `[span class=note]` work without
   affecting positional arguments (`<font=Arial>`, `<color=1.0,0.332,0.75>`).
3. **Node tree.** Each open tag becomes a `CssNode` with interned name, class array and
   id, plus parent/children links for combinator and tree-selector callbacks.
4. **Inheritance and conversion.** `css_select_style()` returns specified styles;
   `css_computed_style_compose(parent, child, ...)` resolves inheritance and `em` units.
   `composeAttributes()` converts the computed style into `TextAttributes`, applied
   atomically via `RichTextProcessor::setCurrentAttributes()`, with `text-decoration`
   unioned across ancestors so `<u>a<b>b</b></u>` underlines `b` too.

#### libcss 0.9.2 landmines (worked around in `LteCssStyle.cpp`)

| Problem | Workaround |
|---|---|
| `computed.h` uses the C `restrict` keyword, so the headers are not C++-clean | `#define restrict __restrict__` around the includes in `LteCssStyle.cpp` only |
| `css_unit_ctx` has a `const` function-pointer member | aggregate-initialise it once; it cannot be assigned |
| `css_stylesheet_create()` answers `CSS_BADPARM` when `params.resolve` is null, even for an in-memory sheet | a pass-through URL resolver that refs the relative URL |
| A partially filled `css_select_handler` segfaults inside `css_select_style()` | all 36 callbacks are implemented |
| `ua_default_for_property()` returning `CSS_PROPERTY_NOT_SET` for pointer-valued properties (`font-family`, `quotes`) segfaults: the `initial_*` helpers feed the hint straight into the property setter | return a generic family / "no quotes" hint instead |
| `node_name`/`node_id`/`node_classes` are *consumed*: libcss may release the reference it is handed | hand out a fresh reference per call (`lwc_string_ref`) and keep the node's own |
| Absolute units are not converted; keyword font sizes use libcss's own scale table | convert in the adapter; mirror libcss's table for the unresolved fallback |
| No `node_data` caching, because we pass null through `set/get_libcss_node_data` | correct but re-selects ancestors for every element; fine for documents |

### Next steps

1. **`text-align` and `line-height` into `TextLayout`.** Both already exist as concepts,
   so this is the cheapest way to broaden CSS support for rich text.
2. **`white-space` and `text-transform`** - affect only the text buffer before shaping.
3. **Inline `style="..."` MML parameter** via `css_select_style(..., inline_style, ...)`.
4. **`@font-face` into `FontRepository`** - descriptors are parsed by libcss; loading
   and atlas registration remain engine work.
5. **`@import`** only if documents become multi-file.

### Trying it

```cpp
#include <Lotte/Text/LteCssStyle.hpp>

const Lotte::Text::CssStylesheet sheet(
	"p { font-size: 14px; color: #223344 }\n"
	".warning { color: #cc3300; font-weight: bold }\n",
	Lotte::Text::CssMetrics{ /* viewport, default size, dpi */ });

const Lotte::Text::TextRunList runs = Lotte::Text::styleMarkup(
	"<p>plain <b class=warning>careful</b></p>", sheet);
```

`styleMarkup()` is the one-call form. For a streaming pipeline, construct a
`CssStyleResolver` and attach it with `MmlParser::setElementObserver()`.

### Build

`Lotte.pro` includes `extern/netsurf/netsurf.pri`, which builds the vendored NetSurf
stack (`libcss`, `libparserutils`, `libwapcaplet`) statically into the shadow build tree
and defines `LTE_WITH_LIBCSS`. Set `LOTTE_USE_SYSTEM_CSS=1` at qmake time to link the
host's system `libcss` via `pkg-config` instead. When `LTE_WITH_LIBCSS` is not defined,
the header is inert, `LteCssStyle.cpp` compiles to an empty translation unit and
`UnitTests/tests/text/CssStyleTests.cpp` is excluded from the suite.

## References

- [`LteMml.hpp`](LteMml.hpp) — the parser that implements this grammar, including its tag tables.
- [`LteHtmlEntities.hpp`](LteHtmlEntities.hpp) — the character-reference table.
- [`LteMarkupColour.hpp`](LteMarkupColour.hpp) — the colour grammar.
- [`LteCssStyle.hpp`](LteCssStyle.hpp) — the optional libcss integration (`CssStylesheet`, `CssStyleResolver`, `CssElementStyle`, `computeElementStyle`).
- [`../Gui/Core/LteThemeCss.hpp`](../Gui/Core/LteThemeCss.hpp) — JSON theme CSS declaration resolver built on `computeElementStyle()`.
- \ref mod_lotte — the module page for the rich-text pipeline as a whole.
