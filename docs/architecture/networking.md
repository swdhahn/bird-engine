# Networking

Bird Engine hosts sessions in which one machine, the host, simulates the world and up to `maxPlayers` clients take part. This document describes the finished system; [multiplayer_plan.md](multiplayer_plan.md) records its design history and what remains. For a guided introduction, see [Tutorial 8](../tutorials/08_multiplayer.md).

## Layers

| Layer | Class | Duty |
|---|---|---|
| Socket | `NetSocket` | UDP datagrams, received on a thread of their own; `MemoryHub` replaces them in tests |
| Connection | `NetConnection` | Encryption, acknowledgement, reliable stream, congestion |
| Session | `NetSession` | Hosting, joining, passwords, players, clock |
| Identity | `IdentityProvider`, `BanList`, `Whitelist` | Who a player is, and who may not enter |
| Replication | `ReplicationSystem` | Spawned objects, their fields, player input, prediction |
| Calls | `RemoteCalls` | Named functions run on other machines |
| Discovery | `ServerBrowser`, `ServerDirectory` | Finding servers, near and far |
| Levels | `LevelSystem` | Moves all players to another level |
| Frame loop | `NetworkSystem` | Receives before physics, transmits after scripts, publishes `net.*` events |
| Scripts | `DartNetBridge` | Offers the above to Dart |

In C++, `Application` provides `getNetSession()`, `getReplication()`, `getRemoteCalls()`, and `getLevels()`.

## Security

- **Channel:** a post-quantum hybrid key exchange (X-Wing), then XChaCha20-Poly1305 for every packet, with protection against replay.
- **Server identity:** an Ed25519 key in a private file. Clients pin the key on their first visit, or verify a fingerprint from an invitation. A key that an earlier visit pinned prevails over the fingerprint in a search result; if they differ, joining fails.
- **Passwords:** sent only inside the encrypted channel and stored as Argon2id hashes. The command line accepts a prompt or a file, never the password itself.
- **Player identity:** each player proves who they are; see [Identity](#identity-bans-and-returning-players).
- **Authority:** clients send controls and requests, never results. The host stamps the origin of every call.
- **Hostile data:** each decoder rejects whatever its encoder cannot produce, and the offender is removed. This includes player names in malformed UTF-8, and text that could command a terminal.
- **Limits:** `Limits.h` bounds every position, speed, scale, and moment from another machine, in both directions. Finite but absurd numbers would otherwise overflow inside the physics library and end the program. A position may reach 4 × 10¹² m, a speed 100 km/s, and a session 30 years. A number that a player enters without a declared range may reach 10⁹; whoever exceeds that is removed.
- **Faults:** an exception that a message provokes ends the link on which that message arrived, never the program.
- **Removal within callbacks:** a script may remove its object from `onChanged`, `sampleInput`, or `simulate`. Only while `isReplaying` is true do `removeChild` and `removeComponent` throw, because prediction then holds references to the body.

No outside party has audited this design. The engine cannot judge the rules of a game: a handler must verify whether a permitted request makes sense.

## Identity, Bans, and Returning Players

A server admits a player after six checks, in this order: game version, password, identity, ban, whitelist, and capacity.

**Identity.** An `IdentityProvider` proves who a player is. Its client half answers a challenge that belongs to one connection alone; its host half verifies the answer and returns a stable id. Both halves answer through a future, because external services take time; the host waits at most ten seconds. `ServerSettings::identityProviders` lists the names a server accepts, and `allowGuests` admits players without any.

**The device key.** The engine supplies the provider `device`, which requires no account. A random secret rests in a private file of the current account (`%LOCALAPPDATA%\BirdEngine\device.key` on Windows). For each server, the engine derives a separate Ed25519 key from that secret and the server's public key, so two servers cannot recognize a common player by comparing ids. Servers that should share their players must therefore share one `identityFile`. A proof signs a value derived from the encrypted handshake, and is worthless on any other connection.

**Player id.** `NetSession::playerId(peerId)`, available on the host alone, returns `provider:id`. Store progress under that text, never under a name, which anybody may choose.

**Returning.** When a link fails, the host keeps the player's place, peer id, and objects for `reconnectSeconds`, 60 by default, while the controls rest. The same identity resumes that place, on the same or on another computer, and receives the world afresh. Leaving deliberately, or removal by the host, ends the place at once. A second arrival of one identity replaces the first.

**Bans.** `NetSession::ban()` names an identity and, on request, a network address, with a reason and a duration. The list is a private file, `server.bans.json` beside `server.json`, and applies from the next arrival. Edit that file only while the server is stopped. A player can delete a device key and return as a stranger; only a ban by address or an external provider hinders that. An IPv6 ban covers the whole `/64` network, since one household commands all of its addresses.

**The whitelist.** With `"whitelist": true`, a server admits only the identities in `server.whitelist.json`, a private file of the same kind, and checks them directly after the bans, before a stranger receives anything about the world. A password, when there is one, is required as well. Since ids differ from server to server, a newcomer's first attempt is refused; the event `net.peer_refused` then tells the host that player's name and id, and `NetSession::allow()` admits them from the next attempt on. Compare notes with that person before you approve: the name is merely a claim. Guests cannot be listed.

## Finding Servers

A server remains silent until its settings contain `"publicListing": true`. From then on, it describes itself to anybody who asks: name, level, players, capacity, and whether a password is required.

**Question and answer** (`ServerQuery`). One datagram asks and one answers, without a connection. The question measures 512 bytes, and no answer is larger; a forged sender address therefore gains nothing. The server signs its answer together with the random id of the question, and gives at most 100 answers per second.

**Nearby** (`ServerBrowser`). The search sends its question to the broadcast address of every IPv4 network of this computer, on eight consecutive ports. Networks that offer IPv6 alone are not covered.

**Everywhere** (`ServerDirectory`). A list service, started through `Bird --directory directory.json`, collects public servers. A server whose settings name that service keeps an encrypted link to it. The service accepts a port, a key, and a game id, but never an address: it uses the address of the connection, contacts that place from a separate socket, and lists the server only while signed answers arrive under the announced key. Nobody can thus list another's address, and a server behind a closed router receives an explanation in its log. The service permits 8 servers and 16 connections per address, and conceals its visitors from one another.

A search receives addresses and keys from the service, then asks every server itself. Each `ServerListing` contains a verified fingerprint; pass that to `join()`, and even the first visit is protected against impostors. The search reveals no identity.

**A limit to know:** whoever floods a server with questions can exhaust its 100 answers per second and so hide that server from searches. Players who are connected, or who join by address, remain unaffected.

## The Server Console

A dedicated server obeys commands typed into its own terminal: `help`, `players`, `kick`, `ban`, `banip`, `bans`, `unban`, `allow`, `disallow`, `allowed`, `level`, `say`, and `stop`. No command arrives over the network. For remote administration, use SSH, which authenticates and encrypts already.

## Replicated Fields

In C++, append `.replicated()` to a field in the component's registration, with a `NetQuant` to shrink floats. A component whose fields vary from one instance to another implements `ReplicatedFieldSource`; Dart scripts do so for their `NetVar`s.

A field travels as words of at most 32 bits. The host compares words with those each client has acknowledged and sends only the difference, so a lost packet requires no repetition. One object's state may occupy 8000 bits. A hash of the field names and sizes reveals a client whose prefab differs.

## Visibility

`ServerSettings::viewDistance` limits what each player receives to objects near those that player owns. `setViewDistance()` overrides the limit for one object, 0 meaning everywhere, and `setViewpoint()` serves spectators. An object leaves view 10 % farther away than it enters, lest one on the edge flicker.

An object out of view does not exist on that client, so no modified client can reveal what hides behind a wall far away. Likewise, calls upon an object reach only players who have that object. The host sorts objects into a grid once per tick, at O(n log n), and each client then costs only what stands nearby.

Datagrams of updates state how many spawns and despawns preceded them. A client sets aside a datagram that overtook one of those, which keeps objects correct even when they leave and return on a poor link.

## Fair Hits

Players see others with a delay: the round trip plus the interpolation delay. `rewind(peerId, query)` places bodies and characters where that player saw them, runs `query`, and restores them. Only raycasts, shape casts, and overlaps are affected.

Clients report the moment they display. The host accepts that report only within 0.15 s of the delay measured for the link, and never beyond `maxRewind`, so a false report gains little. A greater `maxRewind` favours players on slow links; the cost falls upon their targets, who may be hit just after reaching cover.

## Player Input

A component that implements `NetworkInputSource` steers its object. C++ derives from `PlayerInputComponent<Input>`; Dart overrides `inputTypes`, `sampleInput`, and `simulate` in a `NetworkScript`. An input occupies at most 32 bytes per fixed step. With a `CharacterControllerComponent` or a dynamic `RigidBodyComponent` on the object, the owner's machine predicts the movement and reconciles that prediction with the host's result.

### Prediction

`PredictedMotion` keeps up to two seconds of inputs, each with the state that followed. The host reports its own state after the newest input it consumed: position, velocities, and for a vehicle also the engine, the transmission, and the speed of each wheel. When the two differ, the owner's machine returns to the host's state, repeats the later inputs, and lets the visible pose glide to the corrected one.

`PredictedBody` hides what is predicted: a character, or a rigid body with an optional `VehicleComponent`. Results carry the whole state in full precision, for the owner alone; everyone else receives the usual quantized updates and sees a kinematic body.

- **Collisions with other moving objects** cannot be predicted exactly, because this machine shows them with a delay. The host's result then arrives as a correction. Larger than 2 m, a correction shows at once instead of gliding.
- **Repetition is capped:** on average, at most eight steps are repeated for each genuine one. An ordinary link stays far below. On a slow one, corrections become rarer, and the frame rate holds.
- **Silence:** after 15 steps without input, the host stops a character and brakes a vehicle.
- A body joined to others by joints cannot be predicted faithfully, since a replay holds its partners still.

## Remote Calls

The host examines every call in this order: declared, within its rate, object present, caller permitted, arguments well formed. Excess calls are dropped, and a flood removes the player. Calls keep their order relative to the spawn and despawn of their object.

`declare()` accepts a prototype of the arguments, copied before each decoding. Dart uses this to carry a `NetSchema`, a list of value types known only at run time.

## Levels

`LevelSystem::change()` moves everybody to another registered level. A level is a scene below the root scene; its removal takes everything it contains, bodies and streamed worlds included. The host sends only a name and the number of the change, so a client never loads a file because a server named one.

1. The host removes the level's objects from every client and announces the change, all within the reliable stream. Objects marked `setPersistent()` remain.
2. Half a second later the host loads. Clients load as soon as the announcement arrives, after two frames in which to show a notice.
3. Each client reports that it has loaded. Only then does that client receive objects, and `net.player_ready` occurs on the host.

While a machine loads, its peers tolerate `loadSeconds` of silence instead of `timeoutSeconds`. A client that takes longer, or lacks the level, leaves the session; the others continue. Simulated time stands still while the host loads, so clients measure the host's clock afresh afterwards.

A dedicated server that hosts a streamed world has no camera. Give every player's prefab a `StreamingSource`, or the ground around the players never loads.

## Animations

`NetworkAnimationComponent`, placed beside a `SkeletalAnimationComponent`, repeats the host's animation on every machine. The host sends the position of the clip at one moment of server time, together with the speed, and sends both again only when reality departs from that prediction by 50 ms. A steady loop therefore costs one bit for each word and update, and a late arrival computes the present position by itself.

- Clips begin on observers when the displayed moment reaches the start on the host, so that they agree with movement, which appears equally late. Small differences are corrected by running up to 10 percent faster or slower.
- Clips travel as a position in the sorted list of clip names. An unknown position ends the session, as does any value that is not finite.
- Triggers travel as counters: two within one transmission arrive as two, and past ones do not fire for a late arrival.
- Parameters and layer weights are sent only when declared, before the spawn. Pose graphs are not sent; each machine assigns its own, and a late arrival enters a state machine at its initial state.
- Automatic root motion is disabled on clients, because the host or prediction moves the object there.

Both animation components can be part of a prefab, except for a skeleton built in code.

## The Dart Bridge

Dart describes types (`NetInt`, `NetVector3`, and so forth), while `NetValueType` in C++ encodes, decodes, and validates the values. Dart therefore never parses data from another machine. Handwritten bindings record exceptions through `bird_record_current_error()` and throw them through `checkNativeError()`, exactly like generated ones.

`registerScript` installs a factory through which prefabs and scenes bring Dart scripts to life. Without that registration, the log names the missing class and the script does nothing; a client whose replicated fields consequently differ from the host's leaves the session.

| Failure in Dart | Consequence |
|---|---|
| `init`, `process`, `sampleInput`, `onChanged`, or one's own `simulate` throws | The script is logged and disabled |
| `simulate` throws on another player's input, on the host | That player is removed |
| A call handler throws on the host, for a client's call | That client is removed |
| A call handler throws otherwise | The error is logged |

## Threads

`ThreadedUdpSocket` receives on a thread of its own, so a slow frame does not overflow the system's buffer. That thread handles opaque bytes only and hands them over through a lock-free ring (`SpscRing`). Decryption, game logic, and sending remain on the main thread.

## Trying a Game

- **Test players:** `Application::startPlaytest(n)` starts copies of the running game that join by themselves, on this computer only. The level editor offers the same under *Simulation*, *Play With 2 Clients*. The copies know the server's key through `--fingerprint`, receive temporary identities, and end with their host.
- **Statistics:** `Application::setNetworkStatsVisible(true)` shows delays, losses, traffic, and how many objects each player sees.
- **Poor connections:** `NetSession::setSimulatedConditions()` adds delay, jitter, loss, and duplicates to whatever this machine sends. Set both ends to degrade both directions.

## Recording and Replaying a Session

`Bird game --server server.json --record fault.birdrec`, or `--connect` instead of `--server`, writes everything that machine receives into a new file. `Bird game --replay fault.birdrec` repeats the session without a network, frame by frame, as often as a fault requires. Attach a debugger, or add output, and replay again. A dedicated server replays as fast as the computer allows.

**A recording contains private data: player names, chat, and every other message.** Therefore:

- Only the command line starts one. Scripts have no access, and the log announces each recording.
- Logins, proofs of identity, passwords, password hashes, keys, bans, and network addresses are never stored. Player ids are.
- The file is encrypted (XChaCha20-Poly1305) under a key of its own, stored beside it as `fault.birdrec.key`. Only the account that made the recording can open either file; on Windows, administrators can still take possession of them. A drive that ignores access rules, such as a FAT memory stick, is refused. Whoever receives both files can read everything, so send them separately, and delete the key once the fault is solved.
- An existing file is never replaced, and a recording ends at 256 MiB, while the session continues. Every frame takes about 30 bytes, so a window without a frame limit may fill the file within an hour; vertical synchronization prevents that.

`SessionRecorder` stores each message before the engine acts upon it, so the message that caused a crash is the last one in the file. `SessionReplay` supplies the original frame times, messages, delays, and inputs of the local player.

A replay repeats the network and `PlayerInputComponent` (in Dart, `NetworkInput`), not the rest of the computer. A script that reads the keyboard elsewhere, the clock, or an unseeded random generator may take another course. Replay with the same game, assets, and engine version that made the recording. Sessions that a game opens from its own menu cannot be recorded; start them from the command line.

## Tests

`Net*` suites run against a simulated network with loss, delay, and reordering, always from fixed seeds. `DartNetwork` drives a host and a client whose scripts share one isolate; `_setDartNetwork()` selects the machine.

`NetReplication.ACrowdedServerKeepsItsTick` guards the cost of a server: 32 players among 500 moving objects, with a view distance of 60 m. An optimized build measured 0.35 ms per tick and 12 KB/s per player on the development computer.

`NetHostile` alters messages between an honest server and a client, after decryption, and requires that nobody else suffers. `NetEndurance` lets 32 players join, leave, crash, return, and change levels, then compares every machine with the host. Both are brief by default. Before a release, set `BIRD_LONG_TESTS=1` for runs of many minutes; `BIRD_TEST_SEED` gives the endurance run another course. [Tutorial 10](../tutorials/10_multiplayer_trial.md) lists what only people can test.
