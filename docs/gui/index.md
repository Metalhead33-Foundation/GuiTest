# gui {#docs_gui_index}

*The control model, the pop-up surface, and the rules a widget is built under*

Status: index (revision 1 — 2026-12-03). One note so far. It records the control model the GUI
hierarchy follows - the tree and its z-order, the two-phase text render, the pop-up surface that
lets a drop-down escape its owner, the selection/scroll model every list shares, and the input
rules that make a pop-up modal without a window manager. The API itself is in the headers under
`Lotte/Gui/` and in the [`Lotte`](../modules/index.md) module page; this note holds the reasoning a
header comment cannot carry.

| Note | What it covers |
|---|---|
| \subpage doc_gui_control_model | The control tree, the pop-up surface, the list model, input routing (hover, focus, modal pop-ups), the theming contract and what the next controls (list view, menu, tooltip, tree) need from this base. |

## References

- [`../index.md`](../index.md) - the root of the note tree and the map every folder index is
  reached through.
- [`../DOCUMENTATION.md`](../DOCUMENTATION.md) - the policy this note is written under.
- [`../../Lotte/README.md`](../../Lotte/README.md) - the module page that lists the controls as
  implemented or missing.
