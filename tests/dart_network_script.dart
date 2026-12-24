import 'dart:convert';
import 'dart:typed_data';

import 'package:bird_engine/bird_engine.dart';

void main() {}

final List<String> _log = [];
bool _hostThrows = false;
bool _simulateThrows = false;
double _throttle = 0.5;

class Player extends NetworkScript<WorldObject> {
  Player() {
    health = NetVar('health', const NetInt(0, 100), 100,
        onChanged: (value) => _log.add('health $value'));
  }

  late final NetVar<int> health;
  final aim = NetVar('aim', const NetVector3.range(-1, 1, 0.01), Vector3(0, 1, 0));
  final alive = NetVar('alive', const NetBool(), true);
  int team = 1;
  int healthAtInit = -1;
  int samples = 0;
  double moved = 0;

  @override
  List<NetVar<Object>> get netVars => [health, aim, alive];
  @override
  Map<String, Object?> get exposedProperties => {'team': team};
  @override
  void restoreProperties(Map<String, Object?> properties) =>
      team = properties['team'] as int;
  @override
  void init() => healthAtInit = health.value;

  @override
  List<NetType<Object>> get inputTypes =>
      const [NetFloat.range(-1, 1, 0.01), NetBool()];
  @override
  List<Object> sampleInput() {
    samples++;
    return [_throttle, true];
  }

  @override
  void simulate(List<Object> input, double fixedDelta) {
    if (_simulateThrows) throw StateError('game bug');
    final [double throttle, bool firing] = input as List<dynamic>;
    if (!firing) throw StateError('input lost a value');
    moved += throttle * fixedDelta;
    object.setWorldPosition(Vector3(moved, 0, 0));
  }
}

late NetCall _strike;
late NetCall _say;

void _expect(bool condition, String what) {
  if (!condition) throw StateError('Failed: $what; log $_log');
}

void _expectThrows(String type, void Function() body) {
  try {
    body();
  } on BirdNativeException catch (error) {
    _expect(error.type == type, 'expected $type, got $error');
    return;
  }
  throw StateError('Expected $type');
}

void _expectLog(List<String> expected) {
  _expect(_log.toString() == expected.toString(), 'expected log $expected');
  _log.clear();
}

/// Gives the player a skeleton, as a script does in init().
SkeletalAnimationComponent _rig() {
  final rig =
      SkeletalAnimationComponent.fromStrList_UInt32List_FloatList_FloatList(
          ['root'],
          [SkeletalAnimationComponent.kRootParent],
          [0, 0, 0],
          [0, 0, 0, 1]);
  _player().object.addComponent(rig);
  return rig;
}

Player _player() => scriptOf<Player>(Net.find(1)!)!;

/// Once for the whole isolate.
@pragma('vm:entry-point')
void defineWorld() {
  registerScript('Player', Player.new);
  final template = WorldObject();
  template.addComponent(LightComponent(LightType.Point)..setRange(7));
  template.addComponent((Player()..team = 3).createComponent());
  template.addComponent(NetworkAnimationComponent()
    ..shareFloat('speed')
    ..shareTrigger('jump'));
  definePrefab('player', template);
}

/// Once on each machine.
@pragma('vm:entry-point')
void declareCalls() {
  _strike = Net.declareCall('strike',
      types: const [NetInt(1, 50)],
      target: NetTarget.host, handler: (call, arguments) {
    if (_hostThrows) throw StateError('game bug');
    final player = scriptOf<Player>(call.object!)!;
    player.health.value -= arguments[0] as int;
    _log.add('struck by ${call.caller}');
  });
  _say = Net.declareCall('say',
      types: const [NetText(40), NetRotation()],
      target: NetTarget.everyone,
      openToEveryone: true,
      callsPerSecond: 5, handler: (call, arguments) {
    final [String text, Quaternion turn] = arguments as List<dynamic>;
    _log.add('${call.caller} says $text ${turn.w.toStringAsFixed(1)}');
  });
}

@pragma('vm:entry-point')
void checkOffline() {
  _expect(Net.role == NetRole.offline && !Net.isActive, 'offline');
  _expect(Net.hasAuthority && Net.players.isEmpty, 'offline authority');
  _expect(_say.call(null, ['alone', Quaternion.identity()]), 'offline call');
  _expectLog(['0 says alone 1.0']);
  _expectThrows('std::invalid_argument', () => Net.host(port: 0));
  _expectThrows('std::invalid_argument', () => Net.host(port: 70000));
  _expectThrows('std::invalid_argument',
      () => Net.join('localhost', playerName: ''));
  _expectThrows('std::invalid_argument',
      () => Net.spawn('missing', Vector3.zero()));
  _expectThrows('std::invalid_argument', () => Net.declareCall('say', handler: (_, _) {}));
  _expectThrows('std::invalid_argument',
      () => Net.declareCall('text', types: const [NetText(2000)], handler: (_, _) {}));
  _expectThrows(
      'std::length_error',
      () => Net.declareCall('huge',
          types: const [NetText(1000), NetText(1000)], handler: (_, _) {}));
  _expect(Net.role == NetRole.offline, 'refused settings leave no session');
}

@pragma('vm:entry-point')
void hostSpawns() {
  _expect(Net.role == NetRole.host && Net.localPeerId == 0, 'hosting');
  _expect(Net.players.toString() == '{0: Host, 1: Ada}', '${Net.players}');
  final object = Net.spawn('player', Vector3(0, 0, 0), owner: 1);
  final player = scriptOf<Player>(object)!;
  _expect(player.team == 3, 'properties restored');
  _expect(object.findComponent(LightComponent.fromHandle)!.getRange() == 7,
      'component lookup');
  _expect(object.findComponent(MeshComponent.fromHandle) == null, 'no mesh');
  _expect(player.hasAuthority && !player.isLocallyOwned, 'host identity');
  // Before the first transmission, so clients must see this at init().
  player.health.value = 90;
}

@pragma('vm:entry-point')
void clientSeesSpawn() {
  _expect(Net.role == NetRole.client && Net.localPeerId == 1, 'joined');
  _expect(Net.stats(0)!.packetLoss < 0.5 && Net.stats(7) == null, 'stats');
  final player = _player();
  _expect(player.healthAtInit == 90, 'initial value, got ${player.healthAtInit}');
  _expect(player.team == 3 && player.aim.value.y == 1.0, 'initial state');
  _expect(!player.hasAuthority && player.isLocallyOwned, 'client identity');
  _expect(player.identity!.netId == 1 && player.samples > 10, 'sampling');
  _expect(player.object.getWorldPosition().x > 0.1, 'the host simulated input');
  _expectLog([]);

  _expectThrows('std::logic_error', () => player.health.value = 5);
  _expect(player.health.value == 90, 'refused change');
  _expectThrows('std::logic_error', () => Net.spawn('player', Vector3.zero()));
  _expectThrows('std::logic_error', () => Net.despawn(player.object));
  _expectThrows('std::logic_error', () => _strike.call(null, [5]));
  _expectThrows('std::invalid_argument', () => _strike.call(player.object, [51]));
  try {
    _strike.call(player.object, ['text']);
    throw StateError('A wrong type should have thrown');
  } on TypeError catch (_) {}
  try {
    _strike.call(player.object);
    throw StateError('A missing argument should have thrown');
  } on ArgumentError catch (_) {}

  _expect(_strike.call(player.object, [15]), 'strike');
  _expect(_say.call(null, ['héllo', Quaternion(0, 0, 0, 1)]), 'say');
  var sent = 0;
  for (var i = 0; i < 20; i++) {
    if (_say.call(null, ['again', Quaternion.identity()])) sent++;
  }
  _expect(sent == 4, 'limited itself, sent $sent');
}

@pragma('vm:entry-point')
void callsArrived() {
  _expect(_player().health.value == 75, 'health ${_player().health.value}');
  _expect(_log.where((line) => line == 'struck by 1').length == 1, 'one strike');
  // Host and client share this isolate and hence the log.
  _expect(_log.where((line) => line == '1 says héllo 1.0').length == 2, 'relayed');
  _expect(_log.where((line) => line == 'health 75').length == 1, 'onChanged');
  _log.clear();
}

@pragma('vm:entry-point')
void hostChecksChanges() {
  final player = _player();
  _expectThrows('std::invalid_argument', () => player.health.value = 101);
  _expect(player.health.value == 75, 'refused value');
  player.aim.value = Vector3(0.5, -9, 0.123);

  _expect(Net.rewind(1, () => 7) == 7, 'rewind returns the result');
  try {
    Net.rewind(1, () => throw const FormatException());
  } on FormatException catch (_) {}
  _expectThrows('std::logic_error',
      () => Net.rewind(1, () => Net.rewind(1, () => 0)));
  Net.rewind(1, () => 0); // the failures above left nothing open
  Net.setViewDistance(player.object, 30);
  _expectThrows('std::invalid_argument',
      () => Net.setViewDistance(player.object, -1));
  Net.setViewpoint(1, Vector3(1000, 0, 0)); // owners see their objects regardless
  Net.setViewpoint(1, null);
  _expectThrows('std::invalid_argument',
      () => Net.simulateConditions(loss: 2));
  Net.simulateConditions();
  player.alive.value = false;
  _rig()
    ..setFloat('speed', 2.5)
    ..setTrigger('jump');
}

@pragma('vm:entry-point')
void clientSeesChanges() {
  final player = _player();
  final aim = player.aim.value;
  _expect(aim.y == -1 && (aim.z - 0.12).abs() < 0.001, 'quantized aim $aim');
  _expect(!player.alive.value, 'alive');
  final rig = _rig();
  final shared =
      player.object.findComponent(NetworkAnimationComponent.fromHandle)!;
  shared.process(0.01);
  _expect(rig.getFloat('speed') == 2.5 && rig.isTriggerSet('jump'), 'animation');
  _expectThrows('std::logic_error', () => shared.shareInt('late'));
}

@pragma('vm:entry-point')
void breakHandler() => _hostThrows = true;
@pragma('vm:entry-point')
void breakSimulation() {
  _hostThrows = false;
  _simulateThrows = true;
}

@pragma('vm:entry-point')
void strike() => _strike.call(_player().object, [1]);

@pragma('vm:entry-point')
void hostIsAlone() {
  _expect(Net.role == NetRole.host && Net.players.length == 1, 'alone');
  _expect(Net.find(1) == null, 'the object left with its owner');
  _simulateThrows = false;
}

/// Input that cannot be encoded must stop the script, not the engine.
@pragma('vm:entry-point')
void hostOwnsBrokenPlayer() {
  _throttle = double.nan;
  Net.spawn('player', Vector3.zero());
}

/// On each machine.
@pragma('vm:entry-point')
void declareLevels() {
  Net.declareLevel('cave', (level) {
    level.addChild(WorldObject()..setName('stalactite'));
    _log.add('built');
  });
  _expectThrows('std::invalid_argument', () => Net.declareLevel('cave', (_) {}));
}

@pragma('vm:entry-point')
void changeLevel() {
  _log.clear();
  _expect(Net.level.isEmpty && !Net.isLoadingLevel, 'no level yet');
  _expectThrows('std::invalid_argument', () => Net.changeLevel('missing'));
  Net.setPersistent(Net.find(1)!, true);
  Net.changeLevel('cave');
  _expect(Net.isLoadingLevel, 'loading');
}

@pragma('vm:entry-point')
void levelChanged() {
  _expect(Net.level == 'cave' && !Net.isLoadingLevel, 'level ${Net.level}');
  _expect(Net.find(1) != null, 'the persistent player remains');
  if (Net.hasAuthority) _expectLog(['built', 'built']);
}

/// An account service that needs time and seals its token with the challenge.
class Accounts implements IdentityProvider {
  @override
  String get name => 'accounts';

  @override
  Future<Uint8List> prove(IdentityRequest request) async {
    await Future<void>.delayed(const Duration(milliseconds: 20));
    return Uint8List.fromList([...request.challenge, ...utf8.encode('ada')]);
  }

  @override
  Future<String> verify(IdentityRequest request, Uint8List proof) async {
    await Future<void>.delayed(const Duration(milliseconds: 20));
    if (_hostThrows) throw StateError('service unavailable');
    final expected = base64.encode(request.challenge);
    if (base64.encode(proof.sublist(0, 32)) != expected) {
      throw const FormatException('foreign token');
    }
    return utf8.decode(proof.sublist(32));
  }
}

/// On each machine.
@pragma('vm:entry-point')
void provideIdentity() => Net.registerIdentityProvider(Accounts());

@pragma('vm:entry-point')
void banAda() {
  _expect(Net.playerId(1) == 'accounts:ada', 'identity ${Net.playerId(1)}');
  _expectThrows('std::invalid_argument', () => Net.ban(9, 'absent'));
  Net.ban(1, 'rude', duration: const Duration(hours: 1));
}

@pragma('vm:entry-point')
void unbanAda() {
  _expect(Net.unban('accounts:ada'), 'was banned');
  _expect(!Net.unban('accounts:ada'), 'no longer banned');

  Net.allow('accounts:ada', name: 'Ada');
  _expect(Net.allowed['accounts:ada'] == 'Ada', 'allowed ${Net.allowed}');
  _expectThrows('std::invalid_argument', () => Net.allow('Ada'));
  _expect(Net.disallow('accounts:ada'), 'was allowed');
  _expect(Net.allowed.isEmpty && !Net.disallow('accounts:ada'), 'nobody');
}

@pragma('vm:entry-point')
void returnToHost() => Net.rejoin();
@pragma('vm:entry-point')
void breakIdentity() => _hostThrows = true;

List<ServerListing>? _found;

@pragma('vm:entry-point')
void findServers(int port) {
  Net.findServers(
          gameId: 'dart-search',
          nearbyPort: port,
          duration: const Duration(seconds: 1))
      .then((servers) => _found = servers);
}

@pragma('vm:entry-point')
void checkServers() {
  final server = _found!.single;
  _expect(server.name == 'Arena' && server.level == 'desert', server.name);
  _expect(server.address == '127.0.0.1', server.address);
  _expect(server.fingerprint.length == 64, server.fingerprint);
  _expect(server.passwordRequired && server.nearby, 'flags');
  _expect(server.players == 1 && server.maxPlayers == 16, 'players');
  _expect(server.delay < const Duration(milliseconds: 500), '${server.delay}');
}
