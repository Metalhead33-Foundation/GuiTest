# Networking {#docs_networking_index}

*Netcode, the minimal HTTP layer, and the OS-facing I/O seams*

Status: index (revision 2 — 2026-12-19). Platform-independent protocol contracts live in
Elvavena, the OS calls live in Euphemy; the module pages are
[`Elvavena`](../modules/index.md) and [`Euphemy`](../modules/index.md).

| Note | What it covers |
|---|---|
| \subpage doc_netcode | The transport-agnostic session: packet/fragment layout, reliable channels, snapshots and deltas, interpolation/jitter, prediction/rollback, lockstep, the reference replication pipeline and the remaining milestones. |
| \subpage doc_http | The deliberately minimal HTTP/1.1 layer over `Euph::Io::Socket`: parser/serializer split, client/server, limits, and what is intentionally absent. |
| \subpage doc_platform | Readiness (`EventPoller`) vs completion (`IoUring`/`Iocp`), the wakeup seam, the polling event loop, and the two ring-buffer contracts. |
