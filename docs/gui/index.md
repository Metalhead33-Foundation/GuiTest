# gui {#docs_gui_index}

*The control model, the pop-up surface, and the rules a widget is built under*

Status: index (revision 4 — 2026-12-13). Four notes: a tutorial that builds a screen step by
step, the control model the hierarchy follows - the tree and its z-order, the two-phase
text render, the pop-up surface that lets a drop-down escape its owner, the selection/scroll
model every list shares, and the input rules that make a pop-up modal without a window
manager - the delegation guide that turns an abstract C++ class into a script
implementation, and the render-surface guide for live 3D previews and cached images. The API
itself is in the headers under `Lotte/Gui/` and in the [`Lotte`](../modules/index.md) module
page; these notes hold the reasoning and the walkthrough a header comment cannot carry.

| Note | What it covers |
|---|---|
| \subpage doc_gui_tutorial | **Start here.** The virtual canvas, the two arrays a screen is made of, theme roles, one worked settings row, global chrome and the pop-up surface, and the headless capture that verifies a layout. |
| \subpage doc_gui_control_model | The control tree, the pop-up surface, the list model, input routing (hover, focus, modal pop-ups), the theming contract and what the next controls (list view, menu, tooltip, tree) need from this base. |
| \subpage doc_gui_delegation | Script-implemented models (`GUI.ListModel`, `GUI.TableModel`, `GUI.ItemModel`) and composite widgets (`GUI.Widget`): the rooted delegate, value conversions, change notifications, child ownership, the focus/paint limits, and how to add another delegated class. |
| \subpage doc_gui_render_surfaces | The producer/presenter seam: `Gfx::RenderSurface`, `Gui::TextureView`, the root vs nested placement, the prepass rule, and the 2D-z/3D-depth boundary. |

## References

- [`../index.md`](../index.md) - the root of the note tree and the map every folder index is
  reached through.
- [`../DOCUMENTATION.md`](../DOCUMENTATION.md) - the policy this note is written under.
- [`../../Lotte/README.md`](../../Lotte/README.md) - the module page that lists the controls as
  implemented or missing.
