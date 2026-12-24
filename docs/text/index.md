# Text {#docs_text_index}

*The MML language specification and its CSS integration study*

Status: index (revision 3 — 2026-12-23). Lotte owns the rich-text pipeline; this folder
holds the language-level document it is written against. The parser, layout and renderer
are described in the [`Lotte`](../modules/index.md) module page and in the headers.

| Note | What it covers |
|---|---|
| \subpage doc_text_font_shaping | **Text shaping, bidi and breaking**: the WODF v4/v5 data flow into HarfBuzz, the vendored SheenBidi bidi layer, libunibreak word/line breaking, glyph-index resolution into the atlas, and the remaining limits. |
| \subpage doc_mml | **MML — Metalhead33's Markup Language**: the language specification (tag spellings, case rules, parameters, numeric weights) that `Lotte::Text::MmlParser` implements, plus the CSS integration study: what libcss can and cannot do for MML, the resolved attributes, the layout boundary, the libcss 0.9.2 landmines and the optional build switch. |

The CSS study follows the tag vocabulary in the same page, so the two cannot drift apart.
The specification itself lives in [`Lib/Lotte/Text/MML.md`](../../Lib/Lotte/Text/MML.md), next to
the parser.
