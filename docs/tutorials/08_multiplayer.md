# Tutorial 8: Multiplayer Games in Dart

This tutorial builds the core of [`test/multiplayer.dart`](../../test/multiplayer.dart), a game in which players host, join, run about, drive cars, and change colour. Read [Tutorial 6](06_dart_scripting.md) first.

---

## Step 1: Try the Sample

Start the game and press **Try with 2 test players**: two more windows open and join by themselves. Alternatively, press **Host** in one window and **Join** in another:

```bash
./build/Bird test/multiplayer.dart ""
```

A dedicated server has no window. Describe one in a `server.json`:

```json
{ "name": "My server", "port": 7777, "scene": "slate", "password": "choose a long one" }
```

```bash
./build/Bird test/multiplayer.dart "" --server server.json
./build/Bird test/multiplayer.dart "" --connect 127.0.0.1 --name Ada --ask-password
```

The server recognizes a computer by its key, so a second player on the same computer needs `--temporary-identity`.

Players on other networks reach the host only when its router forwards the UDP port; see [Tutorial 9](09_dedicated_server.md).

---

## Step 2: Understand Who Decides

One machine, the **host**, simulates the world. The others, the **clients**, display what the host tells them and send their controls. Every machine runs the same script, hence each part of the code must know its place:

| Question | Ask |
|---|---|
| May I change the world here? | `Net.hasAuthority`, or `hasAuthority` in a script |
| Is this the local player's object? | `isLocallyOwned` |
| Who am I? | `Net.localPeerId`; the host is 0 |

A game without a session has authority over itself, so the same code also serves a single player.

---

## Step 3: Define What Everyone Shares

A client creates objects from its own prefabs; the host sends merely the name. Therefore every machine registers the same scripts, prefabs, and calls in `appEntry`, before the session begins:

```dart
registerScript('Player', Player.new);
definePrefab(
    'player',
    WorldObject()
      ..addComponent(MeshComponent('assets/models/cube.obj'))
      ..addComponent(CharacterControllerComponent(CharacterSettings()))
      ..addComponent(Player().createComponent()));
```

The host creates one object for each player who arrives. That object vanishes everywhere once its owner leaves:

```dart
Events.subscribe('net.peer_joined', (payload) {
  if (!Net.hasAuthority) return; // this event also reaches clients
  Net.spawn('player', Vector3.zero(), owner: payload['peerId'] as int);
});
```

Position, rotation, and scale follow the host without further work, and clients display them smoothly.

---

## Step 4: Share Values

Extend `NetworkScript` and list the values that clients must know:

```dart
class Player extends NetworkScript<WorldObject> {
  final health = NetVar('health', const NetInt(0, 100), 100,
      onChanged: (value) => print('Health is now $value'));

  @override
  List<NetVar<Object>> get netVars => [health];
}
```

- Assign `health.value` on the host. An assignment on a client throws, because a client that alters its own health is a cheat.
- `onChanged` runs on clients only, and not for the value the object starts with; read that in `init()`.
- A type states its limits. `NetInt(0, 100)` costs 7 bits, and `NetFloat.range(-1, 1, 0.01)` costs 8.

Types: `NetBool`, `NetInt`, `NetFloat`, `NetVector3`, `NetRotation`, and `NetText`. Text is accepted only in remote calls.

---

## Step 5: Let Players Steer

Describe one step of input, read the local controls, and act on them:

```dart
  @override
  List<NetType<Object>> get inputTypes =>
      const [NetFloat.range(-1, 1, 0.01), NetBool()];

  @override
  List<Object> sampleInput() => [
        inputManager!.getActionValue('right') - inputManager!.getActionValue('left'),
        inputManager!.getActionValue('jump') > 0.5,
      ];

  late final _character =
      object.findComponent(CharacterControllerComponent.fromHandle)!;

  @override
  void simulate(List<Object> input, double fixedDelta) {
    _character.setMoveVelocity(Vector3((input[0] as double) * 6, 0, 0));
    if (input[1] as bool) _character.jump(6);
  }
```

`sampleInput()` runs on the player's own machine. `simulate()` runs there at once, so that controls respond without delay, and again on the host, whose result prevails. For both to agree, let the outcome depend only on the input and the character, never on the clock, on random numbers, or on unshared variables. Movement through `simulate()` also prevents cheating with speed, because a client sends controls and never a position.

Start no sounds and remove no objects while `isReplaying` is true: the machine is then repeating steps after a correction.

Vehicles work alike. Give the prefab a dynamic `RigidBodyComponent` and a `VehicleComponent`, and call `setControls()` in `simulate()`:

```dart
  @override
  void simulate(List<Object> input, double fixedDelta) => _vehicle.setControls(
      input[1] as double, input[0] as double, input[2] as bool ? 1 : 0);
```

The driver's machine responds at once; everyone else sees the car where the host says. When two moving cars collide, the outcome is the host's, and the driver sees a brief, smoothed correction. The sample's `Driver` shows a complete car, wheels included.

---

## Step 6: Call Functions on Other Machines

Values suit lasting state; remote calls suit events and requests:

```dart
late final NetCall open;
late final NetCall opened;

void declareCalls() {
  opened = Net.declareCall('opened',
      target: NetTarget.everyone,
      handler: (call, _) => print('Player ${call.caller} hears a creak'));

  open = Net.declareCall('open',
      types: const [NetInt(0, 9)],
      openToEveryone: true, // a chest belongs to no player
      callsPerSecond: 2,
      handler: (call, arguments) {
        final chest = call.object;
        if (chest == null || !isNear(call.caller, chest)) return; // judge first
        fillInventory(call.caller, arguments[0] as int);
        opened(chest);
      });
}

// Later, on any machine:
open(chest, [3]);
```

The engine has already verified that the call is declared, within its rate, permitted, and well formed. **Whether the call makes sense remains your judgement.** Assume that a stranger wrote the request: verify distance, ammunition, cost, and cooldown in the host's handler. If a client's call makes that handler throw, the client is removed and the server continues.

---

## Step 7: Host and Join from a Menu

```dart
try {
  Net.host(port: 7777, password: password.getText());
} on BirdNativeException catch (error) {
  status.setText(error.message); // for example, the port is taken
}

Net.join('203.0.113.5', playerName: 'Ada', password: password.getText());
Events.subscribe('net.connected', (_) => status.setText('Welcome'));
Events.subscribe('net.failed', (event) => status.setText('${event['reason']}'));
Events.subscribe('net.disconnected', (event) => status.setText('${event['reason']}'));
```

- `Net.host` keeps the server's identity in `server.key`. Never share or publish that file.
- `Net.join` remembers each server's identity in `known_servers.txt` and refuses an impostor on later visits. Several copies of a game may share that file. For certainty on the first visit, include `Net.serverFingerprint` in the invitation and pass that text as `fingerprint`. A remembered identity prevails over a different `fingerprint`; after the owner of a server has replaced its key deliberately, delete the line of that server from the file.
- Set `gameId` to a name and version, such as `'chess-2'`, so that mismatched games refuse one another.
- Dart cannot erase a string from memory. For the strictest handling of a password, use `--ask-password`.

---

## Step 8: Judge Shots Fairly

A player aims at what the screen shows, which lies a moment in the past. Without help, a shot at a running opponent therefore misses. Let the host look back:

```dart
shoot = Net.declareCall('shoot',
    types: const [NetVector3.range(-1, 1, 0.001)],
    callsPerSecond: 5,
    handler: (call, arguments) {
      final shooter = call.object!;
      final direction = arguments[0] as Vector3;
      if (direction.length < 0.5) return; // never trust an argument
      final eye = shooter.getWorldPosition() + Vector3(0, 1.6, 0);
      final hit = Net.rewind(call.caller,
          () => world.raycast(eye, direction, 100, 0x7f, ownCharacter(shooter)));
      final victim = hit?.object;
      if (victim != null) scriptOf<Player>(victim)?.health.value -= 10;
    });
```

Take the origin of the shot from the host's own knowledge, as above, and never from the client.

---

## Step 9: Hide What Is Far Away

```dart
Net.host(viewDistance: 80); // metres from any object the player owns
Net.setViewDistance(scoreboard, 0); // visible everywhere
Net.setViewpoint(spectator, cameraPosition); // for players without an object
```

Objects out of range do not exist on that client. This saves traffic and defeats cheats that look through walls at a distance. Consequently, `Net.find` may return null at any time, and `init()` runs anew whenever an object returns.

---

## Step 10: Rehearse Poor Connections

A game that runs well on one computer may fail across an ocean. Simulate the distance on every machine, and watch the figures:

```dart
Net.simulateConditions(latency: 0.05, jitter: 0.02, loss: 0.02);
application!.setNetworkStatsVisible(true);
```

---

## Step 11: Capture a Fault

A fault that appears once an hour is hard to study. Record the session in which it may appear, then repeat that session at will:

```
Bird test/multiplayer.dart "" --connect play.example --record fault.birdrec
Bird test/multiplayer.dart "" --replay fault.birdrec
```

The recording contains what players wrote to each other. Ask them beforehand, and delete both files, `fault.birdrec` and `fault.birdrec.key`, afterwards. The [networking reference](../architecture/networking.md) lists what a replay can and cannot repeat.

## Step 12: Change Levels

Declare every level on every machine, then let the host move everybody at once:

```dart
Net.declareLevel('arena', (level) => level.addChild(buildArena()));
Net.declareLevelFile('harbour', 'levels/harbour.scene');

Events.subscribe('net.player_ready', (event) => addPlayer(event['peerId'] as int));

Net.host(scene: 'arena'); // begins there
Net.changeLevel('harbour'); // later, on the host
```

- Spawn each player's object on `net.player_ready`, not on `net.peer_joined`: that event follows for every player in every level, once both machines have loaded.
- Spawned objects disappear with their level. `Net.setPersistent(object, true)` lets one accompany the players.
- `net.level_loading` leaves two frames in which to show a notice before the machine stops to load; `Net.isLoadingLevel` is true meanwhile.
- `Net.changeLevel` also works offline, so a game needs no second mechanism for a single player.

## Step 13: Share Animations

Place a `NetworkAnimationComponent` beside the skeleton in the prefab, and declare the names to share:

```dart
definePrefab('knight', WorldObject()
  ..addComponent(MeshComponent('assets/models/knight.gltf'))
  ..addComponent(SkeletalAnimationComponent('assets/models/knight.gltf'))
  ..addComponent(NetworkAnimationComponent()
    ..shareFloat('speed')
    ..shareTrigger('jump')
    ..setOwnerDrives(true))
  ..addComponent(Knight().createComponent()));
```

- On the host, call `play`, `crossFade`, `setFloat`, and `setTrigger` as usual. Every machine follows, and a late arrival joins the clip midway.
- The clip is always shared; parameters, triggers, and layer weights only after their declaration.
- `setOwnerDrives(true)` makes the owning player's machine ignore the host's animation. Animate from `simulate()`, which runs on both machines, and that player sees no delay.

## Step 14: Recognize Players

```dart
Events.subscribe('net.peer_joined', (event) {
  final progress = loadProgress(event['playerId']); // the same text on every visit
});
Events.subscribe('net.peer_lost', (event) => showWaiting(event['peerId']));
Events.subscribe('net.peer_returned', (event) => hideWaiting(event['peerId']));

Net.ban(peerId, 'cheating', duration: const Duration(days: 7));
Net.unban(playerId);

Net.host(whitelist: true); // only players approved beforehand
Events.subscribe('net.peer_refused',
    (event) => askWhetherToAdmit(event['name'], event['playerId']));
Net.allow(playerId, name: 'Ada'); // admitted from the next attempt on
```

- `playerId` is known to the host alone. Names prove nothing; anybody may choose any.
- A player whose link fails keeps their objects for `reconnectSeconds`. Remove those objects on `net.peer_left`, not on `net.peer_lost`.
- After `net.disconnected`, `Net.rejoin()` returns to the same place, provided that time remains.
- For accounts elsewhere, implement `IdentityProvider`, register one instance on clients and servers alike through `Net.registerIdentityProvider`, and name the provider in `identityProviders` and `Net.join`. Read the warning about tokens in its documentation first.

## Step 15: Offer a Server Browser

```dart
final servers = await Net.findServers(
    gameId: 'chess-2', directory: 'list.example.com', directoryKey: '5f1c...');
for (final server in servers) {
  print('${server.name}: ${server.players}/${server.maxPlayers}, ${server.delay}');
}
Net.join(servers.first.address,
    port: servers.first.port, fingerprint: servers.first.fingerprint);
```

- Without `directory`, the search covers the local network alone. A host appears once it passes `publicListing: true`.
- Always pass the `fingerprint`: no impostor can then replace the chosen server.
- Names of servers are chosen by their owners. Display them, but never trust them.
- `Net.announce('...')` shows a line to every player through the event `net.notice`.

## Further Reading

- **[Tutorial 9](09_dedicated_server.md)**: how players and publishers run servers.

- **[Networking Architecture](../architecture/networking.md)**: security, replication, prediction, and the C++ interface.
- **[`test/multiplayer.dart`](../../test/multiplayer.dart)**: the complete sample.
