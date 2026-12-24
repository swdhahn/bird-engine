# Bird Engine Multiplayer: Review and Roadmap

## Progress

- [x] Phase 0: sockets, network simulator, bit packing, quantization
- [x] Phase 1: post-quantum handshake, encrypted channel, reliable connection
- [x] Phase 2: `NetSession`, `NetClock`, pinned server keys, the `FixedStepClock` tick counter and
  time scale, `NetworkSystem` in the frame loop, and the headless `--server` mode. `NetInput` moves
  to Phase 4, where prediction first consumes it.
- [x] Phase 3: replicated component fields and `ReplicationSystem`, with the departures listed there
- [x] Phase 4: player input, prediction of characters, and remote calls
- [x] Phase 5: the Dart interface, with the departures listed there, and documentation
- [x] Phase 6: scale, fairness, tooling, with the departures listed there
- [x] Phase 7: level changes for all players
- [x] Phase 8: shared animations
- [x] Phase 9: identity, bans, and returning players
- [x] Phase 10: finding and running servers
- [x] Phase 11: vehicles and predicted physics
- [x] Phase 12: readiness for release; the trial by people remains, see
  [Tutorial 10](../tutorials/10_multiplayer_trial.md)
- [x] Recording and replay of sessions, encrypted and started from the command line only

## Context

The `multiplayer` branch adds `src/network/` (about 2,500 lines plus 455 lines of tests), untracked and
referenced by nothing outside its own directory and `tests/NetworkTest.cpp`. The request: assess the
implementation, enumerate the omissions, and chart the route toward a system that is both effortless for
game authors and optimal on the wire.

Decisions already made by the user:

- **Game profile:** fast action (server authority, prediction, interpolation, lag compensation).
- **Transport:** one UDP socket with an in-house reliability layer; TCP is retired.
- **Security:** encrypted and authenticated, with post-quantum resistance desired.
- **Scope:** complete phased roadmap; Phase 0 and Phase 1 executable immediately.

Decisions made at implementation time:

- **Web:** native first; web builds compile with networking disabled and fail with a clear error.
- **Server trust:** pin the Ed25519 key on first contact; optional fingerprint in the join address.
- **Signatures:** Ed25519 now, versioned slot reserved for ML-DSA. libsodium 1.0.22 supplies X-Wing.
- **Prediction:** characters and rigid bodies/vehicles. Phase 4 therefore exposes Jolt
  `SaveState`/`RestoreState` on `PhysicsWorld` and re-simulates the world during reconciliation.

## Part A: Assessment of the existing module

### Verdict

A tidy, well-documented, well-tested **session skeleton**: handshake, ping, codecs, a fault-injecting
in-memory transport. Code quality is high (endian-safe buffers, failed-reader pattern, non-finite
rejection, smallest-three quaternions, transport abstraction). Functionally, however, roughly one tenth
of a multiplayer system exists: no gameplay byte ever crosses the wire. `Input` and `Snapshot` datagrams
have codecs yet are never sent, received, or dispatched; eight of eleven `TcpMessageType` values are
unhandled.

### Defects in the present code

| # | Location | Defect |
|---|----------|--------|
| 1 | `NetServer.cpp:27-41` | `makeToken` falls back to `mt19937(0xB17D)`: every token identical and predictable when `random_device` throws. |
| 2 | `NetServer.cpp:184,228,247` | Client failure paths set `m_role = Offline` without closing the transport; sockets leak and the next `connect()` throws `already open`. |
| 3 | `NetServer.cpp:116-125` | `TcpFramer::failed()` is never inspected; a peer that sends an illegal length lingers, and each further chunk refreshes `lastHeard`. |
| 4 | `NetServer.cpp:117` | Any TCP byte from an unwelcomed peer refreshes `lastHeard`; an unauthenticated peer holds a slot indefinitely and may buffer 1 MiB (`kNetMaxTcpBody`) x 128 peers. |
| 5 | `NetServer.cpp:137-143` | Timeout scan covers `m_peers`, which is empty on a client; a client never detects a silent server. |
| 6 | `NetServer.cpp:296-305` | Pong sequence is not matched against the ping sent; `m_serverTick = pong.tick` is a raw overwrite (may move backward, ignores RTT/2), so no usable clock synchronisation exists. |
| 7 | `NetServer.cpp:148-161` | `close()` leaves `m_lastPingTime`, `m_pingSentAt`, `m_smoothedRtt`, `m_token`, `m_notices` stale; a reconnect inherits them. No Disconnect frame is sent on a voluntary close. |
| 8 | `NetServer.cpp:278,293` + `SocketTransport.cpp:353,379,387` | Transport exceptions (unknown peer, queue overflow, `sendto` errno) propagate out of `poll()`; one misbehaving peer can abort the host loop. |
| 9 | `NetServer.cpp:254`, `ServerSettings.cpp:90` | Password travels in plaintext and is persisted in plaintext. |
| 10 | `NetServer.cpp:288` | `peer->address = datagram.from` on any datagram bearing the (cleartext) token: a captured token redirects the host's UDP stream toward an arbitrary victim. |
| 11 | `NetTypes.h:70-79` | `PeerInput` datagrams carry no token or peer identity; the host cannot authenticate input. |
| 12 | `NetServer.h:90`, `NetServer.cpp:367-377` | `peers()` on a client returns the local id although the documentation promises the host id; `PeerJoined`/`PeerLeft` are never broadcast, so clients cannot learn the roster. |
| 13 | `NetServer.cpp:263` | Listen-host local player (peer 0) is promised by comments yet absent; `m_localPeerId != 0` doubles as the client "welcomed" flag, colliding with that promise. |
| 14 | `SocketTransport.cpp:287-290` | `SO_NOSIGPIPE` is applied to the connecting socket only, not to accepted sockets (SIGPIPE hazard on Apple SDKs lacking `MSG_NOSIGNAL`). Moot once TCP is retired. |
| 15 | `NetServer.cpp:101-103` | Empty conditional block (dead code). |

### Efficiency shortcomings

- `NetAddress` stores the host as `std::string`; `sendUdp` reparses the text through `inet_pton` per
  datagram (`SocketTransport.cpp:374`), and `recvfrom` formats text through `inet_ntop` per datagram.
- A 65,507-byte vector is allocated per received datagram (`SocketTransport.cpp:483`); every
  `take*()` and every `encode*()` returns a fresh heap vector.
- `outgoing.erase(begin, begin + sent)` and `m_buffer.erase` are O(n) per send or frame.
- Peer lookup is a linear scan by id and by token.
- Snapshots are absolute, byte-aligned, unquantized in position (23 to 35 bytes per actor), unbounded
  in size (no MTU awareness: beyond roughly 50 actors the datagram fragments at the IP layer), with no
  delta against an acknowledged baseline, no priority, no relevancy.
- A 12-byte header (4 magic bytes plus version) on every datagram.
- One input per datagram with no redundancy; a single lost datagram loses a tick of input.

### Usability shortcomings

- `NetServer` also acts as the client; the name misleads.
- Hostnames are rejected (numeric literals only); no DNS, no LAN discovery.
- The input schema (`moveX/Y/Z`, `yaw`, `pitch`, `buttons`) is frozen into the engine.
- Nothing forwards `Notice` values onto the event bus; no Dart surface; no Application hook.
- `MemoryTransport` pairs exactly two endpoints and cannot model latency or jitter, so three-peer and
  lag scenarios are untestable.

### Absent subsystems

Replication (network ids, spawn/despawn, ownership, late join), property synchronisation, RPCs,
interpolation, prediction and reconciliation, lag compensation, clock synchronisation, reliability over
UDP, fragmentation, congestion and bandwidth control, interest management, encryption, connection-flood
protection, reconnection, scene transitions, dedicated headless executable, statistics overlay, network
condition simulation on the live path, editor multi-instance play, documentation.

## Part B: Target architecture

```
Game / Dart scripts          Net.host() / Net.join() / @replicated / rpc()
        |
Replication layer            NetworkIdentity, ReplicationSystem, RpcRegistry,
                             SnapshotInterpolator, PredictionSystem, LagCompensator
        |
NetSession                   roster, roles, tick clock, clock sync, notices -> EventBus
        |
NetConnection                handshake, AEAD, seq/ack, channels, fragmentation,
                             RTT / loss / bandwidth estimators
        |
NetSocket (interface)        UdpSocket | MemoryHub | NetSimulator(decorator)
```

### B1. Socket layer

- `NetEndpoint`: 16 address bytes, port, family, precomputed hash; trivially copyable. Text parsing and
  DNS (`getaddrinfo`, run off the main thread) happen once at `connect`.
- `NetSocket` interface: `send(endpoint, span)`, `receive(callback)` into a caller-owned arena; zero
  per-packet heap traffic. `recvmmsg`/`sendmmsg` batching on Linux; plain loops elsewhere.
- Dual-stack IPv6 socket by default; `SO_RCVBUF`/`SO_SNDBUF` raised; `SIO_UDP_CONNRESET` disabled on
  Windows.
- `MemoryHub`: N endpoints, deterministic. `NetSimulator`: decorator over any `NetSocket` adding
  seeded latency, jitter, loss, duplication, reordering; usable in tests and in live builds.

### B2. Connection layer

- Packet header (inside AEAD associated data): `u16 sequence`, `u16 ack`, `u32 ackBits`; 8 bytes
  replacing the present 12, and delivering acknowledgment of the 33 newest packets for free.
- Channels: unreliable, unreliable-sequenced, reliable-ordered (message granularity, retransmit when
  the carrying packet is reported lost or after RTO), plus fragmentation and reassembly for reliable
  blocks exceeding the 1,200-byte payload budget.
- Estimators: RTT (EWMA plus variance), jitter, loss percentage, bytes per second. Token-bucket send
  budget per connection that the replication layer must respect.
- All per-connection state in flat arrays indexed by a dense slot; endpoint to slot through one
  open-addressing hash map: O(1) per packet.

### B3. Security (authorized: encrypted and authenticated, hybrid post-quantum)

X25519 alone is **not** quantum-resistant; XChaCha20-Poly1305 with 256-bit keys is. The plan therefore
specifies a hybrid exchange, so a recorded session stays confidential unless both primitives fall.

- **Key exchange:** X25519 combined with ML-KEM-768 (FIPS 203), the X-Wing construction. Source:
  libsodium (verify at implementation time that the vendored release exposes ML-KEM/X-Wing; otherwise
  vendor `mlkem-native` beside libsodium). Never hand-written primitives.
- **Packet protection:** XChaCha20-Poly1305 AEAD, separate keys per direction, nonce derived from a
  64-bit packet counter, 256-entry replay window, rekey before counter exhaustion.
- **Server identity:** long-term Ed25519 key signing the handshake transcript; clients pin the
  fingerprint on first contact (SSH model) or receive the fingerprint from a server listing.
  Signatures face no harvest-now-decrypt-later exposure; an ML-DSA hybrid slot is reserved in the
  handshake version field.
- **Password:** transmitted only inside the encrypted, server-authenticated channel; stored in
  `server.json` as an Argon2id hash, never plaintext.
- **Flood protection:** stateless cookie (MAC over endpoint and timestamp) before the server allocates
  state or performs any asymmetric operation; client hello padded to at least the response size
  (no amplification); per-address rate limit. ML-KEM keys (1,184 bytes) exceed one safe datagram
  alongside the remaining fields, so the handshake carries explicit two-part fragmentation.
- **Identifiers:** protocol version, game identifier, and content hash bound into the transcript;
  distinct rejection reasons (`version`, `game`, `full`, `password`, `banned`).
- **Input hardening:** every decoded field range-checked; per-connection RPC and message rate limits;
  server never trusts client-reported positions, ownership, or ticks.

### B4. Session and clock

- Rename `NetServer` to `NetSession`; roles `DedicatedServer`, `ListenHost`, `Client`. The listen host
  owns a genuine loopback connection (peer 0) so one code path serves local and remote players.
- Fixed network tick drives simulation through a callback; the client estimates server time from
  sequence-matched pings (minimum-RTT filter), runs remote entities `interpolationDelay` behind and
  predicted entities `RTT/2 + jitter margin` ahead, and corrects drift by dilating the tick length by
  at most a few percent instead of jumping.
- Roster replication, graceful disconnect, timeout on both sides, reconnect with resumable identity.

### B5. Replication

- `NetworkIdentityComponent`: `netId` (u32, server-assigned, generation-tagged), owner peer, prefab
  reference, authority mode (`Server`, `OwnerPredicted`).
- Replicated properties declared through the existing reflection registry with a replication flag and
  quantisation hints (range, precision); the engine generates the bit-packed delta codec. Authors write
  no serialization code.
- `BitWriter`/`BitReader` replace byte-aligned buffers on the snapshot path; positions quantised to
  bounded fixed point, rotations smallest-three at 10 bits per component, changed-field masks.
- Per connection and per entity: last acknowledged baseline, priority accumulator (distance, velocity,
  ownership, staleness). Each tick fills one 1,200-byte packet in priority order; the ack bitfield
  advances baselines. Cost per tick: O(relevant entities) per connection.
- Interest management: uniform spatial grid with per-entity relevancy radius, plus always-relevant and
  owner-only sets.
- Spawn and despawn travel on the reliable channel with full initial state; late joiners receive the
  identical stream. Scene transitions through a reliable `SceneAssign` with a client acknowledgment
  barrier.

### B6. Client-side feel

- `SnapshotInterpolator`: per-entity ring of timestamped states; Hermite interpolation when velocity is
  present; bounded extrapolation; teleport threshold.
- `PredictionSystem`: game-defined input struct (reflected, bit-packed), ring buffer of inputs and
  predicted states, three redundant inputs per datagram, server echoes the last processed input
  sequence, client rewinds to the authoritative state and replays; visual error smoothed over several
  frames.
- `LagCompensator`: server ring of collider transforms per tick; `rewind(tick, fn)` for hit validation
  bounded by a maximum rewind window.

### B7. Messaging

- RPC registry: name to u16 id table agreed during the handshake; targets `Server`, `Owner`, `All`,
  `Others`; reliable or unreliable; server-side ownership validation and rate limiting by default.

### B8. Authoring surface (the ease-of-use goal)

```dart
await Net.host(port: 7777, scene: 'levels/arena.scene');   // or Net.join('host.example', 7777)

class Player extends BirdScript<WorldObject> {
  late final health = replicated<double>('health', 100, precision: 0.01);
  late final fire = rpc<Vector3>('fire', target: RpcTarget.server, handler: _onFire);
  @override void netProcess(NetInput input, double fixedDelta) { ... } // client and server
}
```

Attaching `NetworkIdentity` plus `NetworkTransform` to a prefab is sufficient for a moving, smoothed,
predicted actor. C++ mirrors the same surface. Explicit handles are chosen over annotations because Dart
AOT offers no reflection; annotation sugar through a source generator may follow.

### B9. Tooling

Headless `Bird_server` executable; `server.json`; statistics overlay (RTT, loss, bytes per second,
entities per packet, prediction error); simulator settings exposed at runtime; editor "play as host plus
N clients"; packet capture and deterministic replay; codec fuzz tests.

### B10. Threading

Socket I/O and AEAD on one network thread exchanging packets with the simulation through
single-producer single-consumer rings; per-connection snapshot construction parallelisable because
baselines are per connection. Phase 1 stays on the main thread behind interfaces that permit the move.

## Part C: Phased roadmap

### Engine constraints discovered (shape every phase)

- `Application::tick` (`src/Application.cpp:105-223`) steps physics through `FixedStepClock`
  (`src/physics/FixedStepClock.h`, 60 Hz, backlog dropped past 8 steps) and holds **no tick counter**.
- `Application::start` always constructs `GLPipeline`, UI, and audio; HEADLESS is a compile-time EGL
  platform that exits after N frames. `src/main.cpp:99-108` parses arguments by hand; no flags.
- Global singletons (`APPLICATION`, `INPUT`, `EVENT_BUS`, `PhysicsServer::get()`, `PrefabManager::get()`)
  forbid two simulations in one process. Consequences: the listen host is one authoritative world with
  a loopback peer; replication classes take `Scene&` and interfaces, never globals, so unit tests need
  no Application; end-to-end tests launch two processes.
- `FieldDescriptor` (`src/serialization/ComponentRegistry.h:227-250`) carries no flags; only four
  component types are registered; no physics component is reflected. `Archive` is JSON only.
- `WorldObject::m_id` is process-local; UUIDs are random per instantiation; only a `Scene` may parent.
  `PrefabManager::instantiatePrefabDetached` (`src/serialization/PrefabManager.h:133`) is the spawn
  primitive; `AssetID` is a path string.
- `WorldObject::getTransformRevision()` already provides dirty detection for transforms.
- Jolt backs physics; no state save or rollback is exposed. `CharacterVirtual` can be stepped in
  isolation, which makes owner prediction of characters feasible without re-simulating the world.
- `INPUT->tick()` runs once per rendered frame after simulation; no per-tick input or history.
- `EventBus` is single-threaded with a 1,024-entry queue; payloads lack quaternion and byte types.
- `DartApiGenerator` exports every public member of headers listed in `BIRD_SCRIPT_HEADERS`
  (`src/dart/CMakeLists.txt:6-94`); `BIRD_NO_EXPORT` opts out; byte buffers are unsupported.

### Proposed layout of `src/network/`

```
socket/      NetEndpoint.h  NetSocket.h  UdpSocket.{h,cpp}  MemoryHub.{h,cpp}  NetSimulator.{h,cpp}
wire/        BitBuffer.h  Quantize.h  NetBuffer.h (kept for handshake)
crypto/      NetCrypto.{h,cpp}  Handshake.{h,cpp}  ReplayWindow.h
connection/  NetConnection.{h,cpp}  ReliableChannel.{h,cpp}  Fragmenter.{h,cpp}  NetStats.h
session/     NetSession.{h,cpp}  NetClock.{h,cpp}  ServerSettings.{h,cpp}  NetErrors.h
replication/ NetworkIdentityComponent.{h,cpp}  NetworkTransformComponent.{h,cpp}
             ReplicationSystem.{h,cpp}  ReplicatedField.h  SnapshotInterpolator.{h,cpp}
             PredictionSystem.{h,cpp}  NetInput.{h,cpp}  RpcRegistry.{h,cpp}  LagCompensator.{h,cpp}
Net.{h,cpp}  script-facing facade (added to BIRD_SCRIPT_HEADERS)
```

### Phase 0: Groundwork (pure refactor, no behaviour added)

1. Introduce `NetEndpoint`, `NetSocket`, `BitWriter`/`BitReader`, `Quantize.h`, `NetErrors.h`
   (`NetError` hierarchy; nothing escapes `poll()` because of a single peer).
2. Replace `MemoryTransport` with `MemoryHub` (N endpoints) and `NetSimulator` (seeded latency,
   jitter, loss, duplication, reordering).
3. Delete the TCP path: `SocketTransport` TCP half, `TcpFramer`, `TcpMessageType`, the `PeerEvent`
   plumbing. Defects 2 to 4, 8, 14, and 15 disappear with the deleted code; no effort is spent
   repairing them in place.
4. Port the retained tests; add property tests for bit packing and quantisation bounds.

### Phase 1: Secure connection layer (security design per B3, already authorized)

1. Vendor libsodium under `libs/`; confirm ML-KEM-768/X-Wing availability, else add `mlkem-native`.
2. `Handshake`: cookie, two-part hybrid exchange, transcript signature, key derivation; `NetCrypto`:
   AEAD seal/open, replay window, rekey.
3. `NetConnection`: sequence/ack header, three channels, fragmentation, RTT/loss estimators, send
   budget. `ServerSettings` gains the identity key path and the Argon2id password hash.
4. Tests: handshake against fixed vectors; tamper, replay, and downgrade rejection; reliable delivery
   under 30 percent simulated loss with reordering; fuzzing of every decoder; amplification bound.

### Phase 2: Session and engine integration

1. `NetSession` (roles, roster broadcast, graceful leave, timeouts on both sides, loopback peer 0);
   `NetClock` (sequence-matched pings, minimum-RTT filter, tick dilation).
2. `FixedStepClock`: add a monotonically increasing tick counter and a per-tick scale factor.
3. `Application`: own a `NetSession` through `NetworkSystem`. Receiving and flushing happen once per
   frame, outside the fixed steps, because a paused simulation must still answer its peers. Inside
   each step: apply inputs, `physicsProcess`, physics step, replicate. Events are emitted as
   `net.peer_joined`, `net.peer_left`, `net.connected`, `net.disconnected`, `net.failed`.
4. Dedicated server: `ApplicationConfig{ bool headless }` that skips pipeline, UI, and audio;
   `Bird --server server.json` plus `--connect host:port`, with a small validated flag parser in
   `main.cpp`. `NetInput` sampled once per simulation tick from `Input` actions.

### Phase 3: Replication core (first playable milestone)

1. `ComponentMetaBuilder::field(...).replicated(NetQuant)`; registration instantiates typed
   bit-pack thunks (no `SerializedValue` variant on the hot path). Register `RigidBodyComponent` and
   `CharacterControllerComponent`.
2. `NetworkIdentityComponent`, dense `netId` table with generations, prefab table (sorted `AssetID`
   list hashed into the handshake transcript, u16 index on the wire).
3. `ReplicationSystem`: reliable spawn/despawn with initial state, late join, per-connection
   baselines, changed-field masks, priority fill of one MTU per tick.
4. `NetworkTransformComponent` plus `SnapshotInterpolator` for non-owned actors.
5. Milestone: one headless server, two clients, each seeing the other's actor move smoothly at
   150 ms simulated latency with 5 percent loss.

Built as follows, where the outcome differs from the list above:

- The host spawns through `Application::getReplication().spawn(prefab, position, rotation, owner)`;
  removal from the scene despawns everywhere, and objects of a departing owner go with that player.
- Ids are never reused within a session, so they need no generations.
- A spawn names its prefab and carries a hash of the replicated layout. A client that lacks the prefab,
  or holds a different layout, leaves with a precise reason. No prefab table is hashed into the
  handshake, which therefore remains untouched.
- The transform is always replicated, so no `NetworkTransformComponent` exists.
- Clients display host time minus half the round trip minus `interpolationDelay`; the delay thus
  covers jitter and loss only, whatever the latency.
- A tick sends several datagrams when bandwidth allows, most deserving objects first.
- Mirrored rigid bodies become kinematic, and mirrored characters stop simulating.

Not covered yet: strings, UUIDs, and entity references as replicated fields; children of a prefab
scene after the spawn; relevancy by distance (Phase 6); and changing scenes during a session.

### Phase 4: Prediction, RPC

1. `PredictionSystem`: input ring, redundant input datagrams, server echo of last processed input,
   rewind and replay of the owned `CharacterControllerComponent` (new `saveState`/`restoreState`/
   `simulate(dt)` on that component), visual error smoothing.
2. `RpcRegistry` with targets, channels, ownership validation, rate limits.

Item 1 is built as follows:

- A component derived from `PlayerInputComponent<Input>` samples the owner's devices and simulates one
  step's input. Prediction happens when the object also has a `CharacterControllerComponent`; rigid
  bodies and vehicles accept input but are not predicted, so their owner sees a round trip of delay.
  (Phase 11 has since added their prediction.)
- Every datagram repeats the last eight inputs. The host queues them (`InputQueue`) and consumes one
  per step, so sending more inputs than real time allows grants no meaningful speed.
- The host answers with the input it reached and the exact character state. `PredictedMotion` compares,
  and on a difference restores that state and repeats the later steps. The drawn position glides to
  the corrected one; `getInterpolatedPosition()`, which a camera should follow, includes the glide.
- The client never slows or hastens its clock; the queue on the host absorbs drift instead.

Item 2 is `RemoteCalls`, reached through `Application::getRemoteCalls()`:

- `declare<Arguments>(name, options, handler)` on every machine before the session, then
  `call(name, object, arguments)`. Targets are `Host`, `Owner`, and `Everyone`; there is no `Others`,
  since a handler can compare `RemoteCall::caller` with the local peer.
- Calls carry a 32-bit hash of their name, so no table must be agreed; clashing names are refused at
  declaration.
- Clients reach one another only through the host, which checks in this order: declared, within the
  rate, object exists, caller permitted, arguments well formed. It states the caller itself.
- Violations remove the sender. Calls above the rate are dropped, and flooding removes. An exception
  in a handler or decoder, when a client caused it, removes that client and leaves the host running.
- `call()` applies the same rules first, with a smaller burst than the host accepts, so that an
  unmodified game never offends.
- Reliable calls keep their order with the spawn and despawn of their object.

### Phase 5: Script surface and documentation

1. `Net.h` facade; extend `DartApiGenerator` with a `std::vector<uint8_t>` category; handwritten
   `dart/bird_engine/lib/src/net.dart` providing `Net.host/join/leave`, `replicated<T>`, `rpc<T>`,
   `netProcess`.
2. `docs/architecture/networking.md`, `docs/tutorials/multiplayer.md`, and a networked sample in the
   showcase scene.

Departures from this outline:

- The bridge is handwritten (`src/dart/DartNetBridge.h`) instead of generated from a `Net.h` facade,
  since callbacks, typed values, and the wiping of passwords exceed what the generator expresses. No
  `std::vector<uint8_t>` category was needed.
- `NetVar` objects listed in `netVars` replace `replicated<T>()`: a `late` field that no code touched
  would never have registered itself. `Net.declareCall` replaces `rpc<T>()`, and `simulate` replaces
  `netProcess`.
- Types are described at run time by `NetValueType`; C++ alone decodes and validates.
- The sample is a separate `test/multiplayer.dart`, not a part of the showcase scene.

[networking.md](networking.md) describes the result.

### Phase 6: Scale, fairness, tooling

Interest grid and relevancy; `LagCompensator`; network thread with SPSC rings; statistics overlay;
runtime simulator controls; editor "host plus N clients" launcher (separate processes); packet
capture and replay.

Departures from this outline:

- A recording holds decrypted messages, not packets, and is encrypted anew under its own key; see
  "Recording and Replaying a Session" in `networking.md`.
- `ReplicationSystem::rewind()` replaces a `LagCompensator`. The history consists of the same
  `SnapshotInterpolator` that clients display from, so both compute the same past.
- The network thread only receives. Sending never blocks, and encryption stays on the main thread:
  a full server spends 0.35 ms per tick there, too little to justify sharing keys between threads.
- Dart games no longer open the VM's debugging port (127.0.0.1:5858).

Phases 7 to 12 followed a later plan; [networking.md](networking.md) describes their result.

Deferred beyond this roadmap: NAT traversal and relay, host migration, voice, matchmaking by skill.

## Verification

- Build and unit tests per the stored local procedure (`cmake --build`, `ctest`, filtering output to
  failures); new suites: `NetBitBuffer`, `NetCrypto`, `NetHandshake`, `NetConnection`, `NetClock`,
  `NetReplication`, `NetPrediction`, each driven through `MemoryHub` plus `NetSimulator` with fixed
  seeds, hence deterministic.
- Fuzz targets (libFuzzer where available) for every packet decoder; sanitizer build (ASan, UBSan) in CI.
- End-to-end: a ctest launching `Bird --server` and two headless clients with scripted input; asserts
  convergence of replicated positions within quantisation tolerance and zero unhandled exceptions.
- Performance gates recorded in tests: bytes per entity per snapshot, snapshot build time for 32
  connections x 500 entities, zero heap allocations per steady-state tick (allocator counter).
- Visual confirmation through `BIRD_CAPTURE` frame dumps of two clients.
