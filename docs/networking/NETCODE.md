# Netcode foundation {#doc_netcode}

This note records the layer boundaries and the current state of the networking
foundation. The headers are the API reference; this page explains where the
pieces live and what is deliberately not implemented.

**Status: M0 through M5 protocol, security, NAT traversal, replication policy and
reference pipeline implemented.** The remaining gap is broader WinSock/IPv6 socket-path
coverage in CI.

## Layer split

The networking layer follows the same dependency rule as the device layer:
platform-independent contracts and protocol logic live in Elvavena, concrete OS
sockets and cryptographic/STUN backends live in Euphemy.

| Layer | Module | Contents |
|---|---|---|
| Wire primitives | `Lib/Elvavena/Io/ElvBitStream.hpp`, `Lib/Elvavena/Util/Serialization/ElvChecksum.hpp`, `Lib/Elvavena/Util/Containers/ElvRingBuffer.hpp` | Bit packing, quantized floats, varints, stable CRC-32C/FNV-1a, fixed-capacity history |
| Packet protocol | `Lib/Elvavena/Net/ElvNetProtocol.hpp`, `ElvNetSequence.hpp`, `ElvNetFragment.hpp` | Header/handshake/fragment layouts, wrap-safe ack window, bounded reassembly |
| Transport seam | `Lib/Elvavena/Net/ElvDatagramTransport.hpp` | Non-blocking datagram send/receive over opaque endpoints |
| Session | `Lib/Elvavena/Net/ElvNetSession.hpp/.cpp`, `ElvNetCongestion.hpp`, `ElvNetSecurity.hpp` | Handshake, per-channel reliability, acking, fragmentation, heartbeat/timeout, fixed/adaptive pacing seam (`AdaptiveCongestion`), per-peer telemetry (`PeerTelemetry`/`ChannelTelemetry`), per-peer security seam |
| Clock sync | `Lib/Elvavena/Net/ElvNetClockSync.hpp` | Lowest-RTT offset estimate, EWMA smoothing, tick/time conversion |
| RPC | `Lib/Elvavena/Net/ElvNetRpc.hpp` | Typed argument codecs, registry, encoder, dispatcher, policy, target enum |
| Replication core | `Lib/Elvavena/Net/ElvNetId.hpp`, `ElvNetReplicationSchema.*`, `ElvNetReplicationRegistry.hpp`, `ElvNetInterest.hpp` | Generation-checked ids, validated component/entity-kind descriptors, non-owning entity/component slots, batch interest hook |
| Replication policy | `Lib/Elvavena/Net/ElvNetReplicationPolicy.hpp/.cpp` | `ReplicationRole`/`RoleTable`, priority-budgeted `ReplicationScheduler`, `BunchCoalescer` |
| Snapshot/delta | `Lib/Elvavena/Net/ElvNetSnapshot.hpp`, `ElvNetFieldDelta.hpp` | Spawn/update/despawn framing, full or field-delta component payloads, acknowledged-baseline delta, ack-tag promotion/rejection, filtered per-interest writes, schema fixed-field delta codec |
| Interpolation/jitter | `Lib/Elvavena/Net/ElvNetInterpolation.hpp` | `InterpolationOps`, arithmetic and schema-field interpolation, generic tick `JitterBuffer`, snapshot payload jitter buffer |
| Prediction | `Lib/Elvavena/Net/ElvNetPrediction.hpp` | Ordered input queues, delay buffer, checksum history, `PredictionSession` mismatch detection, `replayInputs` |
| Lockstep | `Lib/Elvavena/Net/ElvNetLockstep.hpp` | All-peers-ready input collector, per-peer checksum exchange, first-divergence lookup |
| Replication pipeline | `Lib/Elvavena/Net/ElvNetReplicationPipeline.hpp` | Per-peer snapshot writers driven by `InterestManager`, ack/loss routing, client receive/jitter buffer |
| Test wire | `Lib/Elvavena/Net/ElvLoopbackTransport.hpp` | Deterministic latency/jitter/loss/duplication; seeded RNG |
| NAT traversal seam | `Lib/Elvavena/Net/ElvNetNatTraversal.hpp` | Reflexive/relay discovery and candidate probing |
| Security backend | `Lib/Euphemy/Net/EuphNetSecurity.hpp/.cpp` | Concrete `AeadSessionSecurity`: AEAD ciphers, X25519 key agreement, HKDF directional key derivation, `ReplayWindow` |
| STUN NAT traversal | `Lib/Euphemy/Net/EuphStunNatTraversal.hpp/.cpp` | Concrete RFC 5389 STUN `StunNatTraversal` over UDP |
| OS transport | `Lib/Euphemy/Net/EuphUdpTransport.hpp` | UDP socket adapter over `Euph::Io::Socket`, with optional `UdpSecurityPolicy` callback seam |
| Socket hardening | `Lib/Euphemy/Io/EuphSocket.hpp/.cpp` | Endpoint conversion, datagram methods, non-blocking mode, `addrinfo` ownership, state fixes |

The dependency direction is one-way: `Euphemy` links `Elvavena`, never the reverse.
A game that only needs the protocol can link Elvavena and supply its own transport.

## Session contract

`Elv::Net::Session` is poll-driven and owns no thread and no tick loop:

```cpp
Elv::Net::TimePoint now = /* game or test clock */;
session.poll(now);   // drain incoming datagrams
session.flush(now);  // retransmit, heartbeat, expire peers
session.send(peer, payload, options, now);
```

- **Channels.** Each channel has a configured `ChannelReliability`:
  `Unreliable`, `UnreliableSequenced`, `ReliableUnordered`, `ReliableOrdered`.
  Reliability is a property of the channel, not of an individual send.
- **Acking.** Reliable datagrams carry a 16-bit per-channel sequence and a
  64-entry ack window. `SendOptions::userTag` is reported back through
  `SessionEvents::onPacketAcknowledged`/`onPacketLost`.
- **Fragmentation.** Payloads larger than the MTU are split into indexed
  fragments and reassembled with a timeout. Reliable channels acknowledge each
  fragment and `ReliableOrdered` channels deliver reassembled messages in strict
  FIFO order relative to both fragmented and unfragmented messages using each
  message's starting sequence span; unreliable fragmented messages are best-effort.
- **Handshake.** The client sends a versioned request with a nonce and optional
  schema hash; the server assigns a peer id and a connection token. The client
  retries the request while connecting, and the server re-sends the accept for a
  repeated request.
- **Heartbeats.** Idle peers exchange Ping/Pong; a peer that stays silent for
  `peerTimeout` is removed with `NetError::Timeout`.
- **Errors.** Protocol methods return `NetError`; malformed packets never throw
  through the network loop. The transport is single-threaded and must outlive
  the session.

The wire header is documented in `ElvNetProtocol.hpp`. It is 21 bytes, followed
by type-specific fields: 10 more bytes for a fragment. Multi-bit fields are
written MSB-first by `ElvBitStream`.

## Hooks and extension points

There are two deliberate mechanisms:

- **Abstract interfaces** for services selected at runtime:
  `DatagramTransport`, `CongestionController`, `InterestManager`, `RpcPolicy`,
  `SessionSecurity` (handshake authorization plus datagram seal/open, wired through
  `SessionConfig::security` or `Session::setSecurity`; concrete `AeadSessionSecurity` lives
  in `EuphNetSecurity.hpp`) and `NatTraversal` (reflexive/relay discovery and candidate
  probing; concrete RFC 5389 `StunNatTraversal` lives in `EuphStunNatTraversal.hpp`).
- **Function-pointer ops tables** for per-type/per-schema hot paths, following
  the existing `Elv::Io::CompositeOps` precedent. `ComponentOps` drives snapshot
  payloads; `InterpolationOps` drives jitter-buffer sampling and schema field
  interpolation. Snapshot deltas compare encoded component payloads by default;
  components may install an optional `FieldDeltaOps` table (`ElvNetFieldDelta.hpp`
  provides a schema fixed-field implementation) to send a changed-field mask plus
  raw changed bytes instead.

Notification callbacks (`SessionEvents`) have no-op defaults, so a game only
overrides what it needs. Setup-time callbacks may use `std::function`; per-packet
and per-entity paths should not.

## What is intentionally not here

- No concrete encryption, authentication or NAT-traversal implementation inside Elvavena
  (they live in Euphemy's `EuphNetSecurity` and `EuphStunNatTraversal`). The handshake
  token prevents casual spoofing and cross-address injection; it is not a security
  mechanism on its own. Matchmaking, TURN relay infrastructure and full ICE belong to the
  application.
- No internal network thread and no tick loop. Wrap the session in
  `Elv::Util::EventLoop` if a dedicated network thread is wanted.
- No game-state ownership. The replication registry stores non-owning component pointers;
  the game owns its ECS storage.
- `AdaptiveCongestion` provides AIMD pacing and RFC 6298 RTT/RTO estimation per peer
  (`ElvNetCongestion.hpp`), while `FixedRateCongestion` and `NullCongestion` stay available
  as simpler policies. `Session::peerTelemetry()` exposes per-peer RTT, jitter, loss rate,
  retransmits and per-channel packet/byte counts.
- Strict ordering across fragmented messages is enforced on `ReliableOrdered`
  channels using each message's starting sequence (`header.sequence - fragment.index`)
  and fragment count span; `ReliableUnordered` and unreliable channels still deliver
  each message as soon as reassembly completes.

## Milestones

| Milestone | Surface | State |
|---|---|---|
| M0-M2 | Wire primitives, packet protocol, UDP/loopback transports, `Session` (channels, acks, fragmentation, handshake, heartbeats), clock sync | Implemented |
| M3 | RPC, replication core, `ElvNetSnapshot.hpp`, `ElvNetFieldDelta.hpp`, `ElvNetReplicationPolicy.hpp` (`RoleTable`, `ReplicationScheduler`, `BunchCoalescer`) | Implemented |
| M4 | `ElvNetInterpolation.hpp`, `ElvNetPrediction.hpp`, `ElvNetLockstep.hpp` | Implemented |
| M5 | `ElvNetReplicationPipeline.hpp`, `EuphNetSecurity.hpp`, `EuphStunNatTraversal.hpp`, Sandbox loopback demo, WinSock/IPv6 socket CI | Implemented; WinSock/IPv6 CI remains |

The snapshot writer owns the acknowledged baseline and keeps candidate baselines
pending by the `SendOptions::userTag` of the in-flight snapshot. `acknowledge(tag)`
promotes the candidate; `reject(tag)` drops it. `ReplicationServer` keeps one
writer per peer and feeds it the ids returned by `InterestManager`, so visibility
changes naturally become spawn/despawn records. `ReplicationClient` parses
payloads and keeps recent encoded frames in a jitter buffer; applying records to
the game ECS remains game-owned.

Interpolation is opt-in: use `makeInterpolationOps<T>()` for arithmetic types or
`schemaInterpolationOps()` with explicit per-field rules. Prediction and lockstep
provide the bookkeeping only; the game supplies the simulation/replay callback.

## Tests

The networking tests run without the OS socket path:

```sh
cd build/Desktop-Debug
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[net]"
```

The localhost UDP smoke test is tagged separately:

```sh
LD_LIBRARY_PATH=Lib/Elvavena:Lib/Euphemy:Lib/Lotte:Lib/Haruka:Lib/Sepha:Lib/KaldiVK:Lib/Kaldi ./UnitTests/UnitTests "[net][socket]"
```

`[net]` covers bit streams, sequence/ack windows, checksums, ring buffers,
loopback delivery/loss/duplication, handshake retry, reliable delivery over a
35% loss link, fragmentation, heartbeat timeout, disconnect, channel
validation, clock estimation/tick conversion, typed RPC dispatch, NetId reuse,
component schema validation, the object-schema codec, entity registry/component
masks, interest filtering, replication policy (`RoleTable`, `ReplicationScheduler`,
`BunchCoalescer`), snapshot spawn/delta/removal/despawn/ack baselines,
interpolation/jitter buffers, prediction input/checksum rollback, lockstep
input/checksum exchange, the per-peer replication pipeline, `AeadSessionSecurity`
(AEAD/X25519/HKDF/replay window), `StunNatTraversal` (RFC 5389) and the
`SessionSecurity`/`NatTraversal` seams. `[net][socket]` adds the localhost UDP
path and `[http][socket]` adds the HTTP TCP/UDP path.

## References

- [`index.md`](index.md) — the networking folder this note belongs to.
- [`Lib/Elvavena/Net`](../../Lib/Elvavena/Net) — the protocol headers this note describes.
- [`Lib/Euphemy/Net/EuphUdpTransport.hpp`](../../Lib/Euphemy/Net/EuphUdpTransport.hpp) — the concrete UDP transport.
- [`Lib/Euphemy/Net/EuphNetSecurity.hpp`](../../Lib/Euphemy/Net/EuphNetSecurity.hpp) and [`Lib/Euphemy/Net/EuphStunNatTraversal.hpp`](../../Lib/Euphemy/Net/EuphStunNatTraversal.hpp) — concrete AEAD security and RFC 5389 STUN backends.
- [`UnitTests/tests/net/NetSessionTests.cpp`](../../UnitTests/tests/net/NetSessionTests.cpp) and its siblings — the executable contract for every milestone row above.
- \ref mod_elvavena and \ref mod_euphemy — the module pages that own the two halves.
