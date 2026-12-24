# GUI {#docs_gui_index}

*The control model, the widget rules, and the render-surface seam*

Status: index (revision 5 — 2026-12-19). Four notes on the interface layer; the API itself
is in the headers under `Lib/Lotte/Gui/` and in the [`Lotte`](../modules/index.md) module page.
Start with the tutorial.

| Note | What it covers |
|---|---|
| \subpage doc_gui_tutorial | **Start here.** Putting a screen together: the virtual canvas, the two arrays a screen is made of, theme roles, one worked settings row, global chrome and the pop-up surface, and the headless capture that verifies a layout. |
| \subpage doc_gui_control_model | The control tree and its z-order, the two-phase text render, the pop-up surface that lets a drop-down escape its owner, the selection/scroll model every list shares, and the input rules that make a pop-up modal without a window manager. |
| \subpage doc_gui_delegation | Implementing a C++ interface in TypeScript: script-implemented models and composite widgets, the rooted delegate, value conversions, change notifications, child ownership, and the focus/paint limits. |
| \subpage doc_gui_render_surfaces | The producer/presenter seam: `Gfx::RenderSurface`, `Gui::TextureView`, root vs nested placement, the 2D-z/3D-depth boundary, and the prepass rule. |
