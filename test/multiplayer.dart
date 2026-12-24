/// A small multiplayer game: figures that run, jump, and drive cars.
///
/// Host and play:       Bird test/multiplayer.dart ""     (then press Host)
/// Join:                Bird test/multiplayer.dart "" --connect 127.0.0.1 --name Ada
/// Dedicated server:    Bird test/multiplayer.dart "" --server server.json
///
/// Controls: WASD to move, Space to jump or brake, E to change colour, V to
/// enter or leave a car, N for the next level (host only), F3 for network
/// statistics.
library;

import 'dart:ffi' as ffi;
import 'dart:math' as math;

import 'package:bird_engine/bird_engine.dart';

/// Required by the Dart VM loader; the engine calls [appEntry].
void main() {}

final List<Vector4> _colours = [
  Vector4(0.90, 0.25, 0.20, 1.0),
  Vector4(0.20, 0.55, 0.95, 1.0),
  Vector4(0.25, 0.80, 0.35, 1.0),
  Vector4(0.95, 0.75, 0.15, 1.0),
];

late final NetCall _changeColour;
late final NetCall _enterOrLeaveCar;

/// The position of two opposite keys, from -1 to 1.
double _axis(String positive, String negative) =>
    input!.getActionValue(positive) -
    input!.getActionValue(negative);

bool _pressed(String action) => input!.getActionValue(action) > 0.5;

/// What a player steers. Runs on every machine: the host decides, clients
/// display.
abstract class Player extends NetworkScript<WorldObject> {
  late final colour = NetVar('colour', NetInt(0, _colours.length - 1), 0,
      onChanged: (_) => _paint());

  @override
  List<NetVar<Object>> get netVars => [colour];

  // One step of input: sideways, forwards, and jump or brake, in 17 bits.
  @override
  List<NetType<Object>> get inputTypes => const [
        NetFloat.range(-1, 1, 0.01),
        NetFloat.range(-1, 1, 0.01),
        NetBool(),
      ];

  /// Where the object is drawn in this frame.
  Vector3 get shownPosition;

  final MaterialRef _material = Material.create()!;

  @override
  void init() {
    object
        .findComponent(MeshComponent.fromHandle)!
        .setAllMaterials(_material);
    _paint();
  }

  void _paint() => _material.object.setBaseColor(_colours[colour.value]);

  @override
  List<Object> sampleInput() =>
      [_axis('right', 'left'), _axis('forward', 'back'), _pressed('jump')];

  /// Host: takes the next colour that no other player wears.
  void takeNextColour() {
    final worn = {
      for (final other in _players.values)
        if (other != this) other.colour.value
    };
    for (var step = 1; step <= _colours.length; step++) {
      final next = (colour.value + step) % _colours.length;
      if (worn.contains(next)) continue;
      colour.value = next;
      break;
    }
    _paint(); // onChanged runs on clients only
  }

  /// Host: wears a colour chosen earlier.
  void keepColour(int previous) {
    colour.value = previous;
    _paint();
  }
}

/// Cubes that accompany an object. Each machine draws them for itself.
mixin Attachments on Player {
  final List<WorldObject> _attached = [];

  void attach(Vector3 halfExtents, Vector4 colour) {
    final material = Material.create()!;
    material.object.setBaseColor(colour);
    final part = WorldObject()
      ..addComponent(MeshComponent('assets/models/cube.obj')
        ..setAllMaterials(material))
      ..setScale(halfExtents);
    scene!.addChild(part);
    _attached.add(part);
  }

  void place(int index, Vector3 position, Quaternion rotation) =>
      _attached[index]
        ..setWorldPosition(position)
        ..setWorldRotation(rotation);

  @override
  void deinit() {
    for (final part in _attached) {
      scene?.removeChild(part);
    }
    _attached.clear();
  }
}

/// A figure that runs and jumps. Its speed travels as an animation parameter,
/// so its limbs swing alike on every machine.
class Walker extends Player with Attachments {
  static const double _walkSpeed = 6.0;
  static const double _jumpSpeed = 6.0;
  static const double _strideRate = 2.0;
  static const double _limbLength = 0.4;
  static const List<String> _limbs = ['legL', 'legR', 'armR', 'armL'];

  late final CharacterControllerComponent _character =
      object.findComponent(CharacterControllerComponent.fromHandle)!;
  late final SkeletalAnimationComponent _animation;
  double _stride = 0;

  @override
  void init() {
    super.init();
    // One joint per limb, in units of the torso's half extents.
    object.addComponent(SkeletalAnimationComponent
        .fromStrList_UInt32List_FloatList_FloatList(
            _limbs,
            [-1, -1, -1, -1],
            [-0.5, -1, 0, 0.5, -1, 0, 1.3, 0.9, 0, -1.3, 0.9, 0],
            [for (final _ in _limbs) ...[0, 0, 0, 1]]));
    _animation = object.findComponent(SkeletalAnimationComponent.fromHandle)!;
  }

  @override
  Vector3 get shownPosition => _character.getInterpolatedPosition();

  @override
  void simulate(List<Object> input, double fixedDelta) {
    var move = Vector3(input[0] as double, 0, -(input[1] as double));
    if (move.length > 1) move = move.normalized();
    _character.setMoveVelocity(move * _walkSpeed);
    _animation.setFloat('speed', move.length * _walkSpeed);
    if (move.length > 0.1) {
      object.setWorldRotation(
          fromAngleAxis(math.atan2(-move.x, -move.z), Vector3(0, 1, 0)));
    }
    if (input[2] as bool) _character.jump(_jumpSpeed);
  }

  @override
  void process(double delta) {
    if (_attached.isEmpty) {
      for (final _ in _limbs) {
        attach(Vector3(0.08, _limbLength / 2, 0.08), Vector4(0.85, 0.8, 0.7, 1));
      }
    }
    final speed = _animation.getFloat('speed');
    _stride += speed * _strideRate * delta;
    final swing = math.sin(_stride) * 0.9 * speed / _walkSpeed;
    for (var i = 0; i < _limbs.length; i++) {
      // Opposite limbs swing together.
      _animation.setJointLocalRotation(
          i, fromAngleAxis(i.isEven ? swing : -swing, Vector3(1, 0, 0)));
      final rotation = _animation.getJointWorldRotation(i);
      final middle =
          rotation.rotate(Vector3(0, -_limbLength / 2, 0));
      place(i, _animation.getJointWorldPosition(i) + middle, rotation);
    }
  }
}

/// A car.
class Driver extends Player with Attachments {
  late final VehicleComponent _vehicle =
      object.findComponent(VehicleComponent.fromHandle)!;

  @override
  Vector3 get shownPosition => object
      .findComponent(RigidBodyComponent.fromHandle)!
      .getInterpolatedPosition();

  @override
  void simulate(List<Object> input, double fixedDelta) => _vehicle.setControls(
      input[1] as double, input[0] as double, input[2] as bool ? 1 : 0);

  @override
  void process(double delta) {
    for (var i = 0; i < _vehicle.getWheelCount(); i++) {
      if (_attached.length == i) {
        attach(Vector3(0.1, 0.25, 0.25), Vector4(0.03, 0.03, 0.03, 1));
      }
      place(i, _vehicle.getWheelWorldPosition(i),
          _vehicle.getWheelWorldRotation(i));
    }
  }
}

/// Every level by name, with the colour of its ground.
final Map<String, Vector4> _levels = {
  'slate': Vector4(0.16, 0.19, 0.24, 1.0),
  'desert': Vector4(0.62, 0.48, 0.27, 1.0),
};

/// Host: the figure or car of every player, by peer id.
final Map<int, Player> _players = {};

void _addPlayer(int peerId) {
  _spawnPlayer('walker', Vector3((peerId % 8) * 2.0 - 7.0, 0.1, 0.0), peerId)
      .takeNextColour();
}

Player _spawnPlayer(String prefab, Vector3 position, int peerId) =>
    _players[peerId] =
        scriptOf<Player>(Net.spawn(prefab, position, owner: peerId))!;

/// Host: replaces a figure by a car, or a car by a figure.
void _exchange(Player player) {
  final position = player.object.getWorldPosition();
  final peerId = player.identity!.ownerPeerId;
  final next = player is Driver ? 'walker' : 'car';
  final colour = player.colour.value;
  Net.despawn(player.object);
  _spawnPlayer(next, position + Vector3(0, 1, 0), peerId).keepColour(colour);
}

/// Follows the local player, keeps the menu current, and reads the E key.
class Game extends BirdScript<Camera> {
  Game(this._menu, this._status);

  final UIObject _menu;
  final UILabel _status;
  String _message = '';
  String _notice = '';
  bool _colourHeld = false;
  bool _statisticsHeld = false;
  bool _levelHeld = false;
  bool _carHeld = false;

  @override
  Camera wrapHost(ffi.Pointer<ffi.Void> ptr) =>
      Camera.fromHandle(ptr, owned: false);

  @override
  void init() {
    object.getWorldEnvironment()
      ..clearColor = Vector3(0.05, 0.09, 0.16)
      ..ambientColor = Vector3(0.5, 0.6, 0.9)
      ..ambientIntensity = 0.3;
    object.setWorldRotation(fromAngleAxis(-0.6, Vector3(1, 0, 0)));
    object.setWorldPosition(Vector3(0, 10, 13));
    Events.subscribe('net.notice', (payload) => _notice = '${payload['text']}');
    for (final event in ['net.failed', 'net.disconnected']) {
      Events.subscribe(event, (payload) => show('${payload['reason']}'));
    }
  }

  void show(String message) => _message = message;

  Player? _localPlayer() {
    for (final child in scene!.getChildren()) {
      final player = scriptOf<Player>(child);
      if (player != null && player.isLocallyOwned) return player;
    }
    return null;
  }

  @override
  void process(double delta) {
    final offline = Net.role == NetRole.offline;
    _menu.setVisible(offline);
    _status.setText(Net.isLoadingLevel
        ? 'Loading...'
        : offline
            ? _message
            : '${Net.level}:   ${Net.players.values.join('   ')}   $_notice');

    final levelKey = _pressed('level');
    if (levelKey && !_levelHeld && !offline && Net.hasAuthority) {
      Net.changeLevel(_levels.keys.firstWhere((name) => name != Net.level));
    }
    _levelHeld = levelKey;

    final statisticsKey = _pressed('statistics');
    if (statisticsKey && !_statisticsHeld) {
      application!.setNetworkStatsVisible(!application!.isNetworkStatsVisible());
    }
    _statisticsHeld = statisticsKey;

    final player = _localPlayer();
    if (player == null) return;
    object.setWorldPosition(player.shownPosition + Vector3(0, 9, 13));

    final colourKey = _pressed('colour');
    if (colourKey && !_colourHeld) _changeColour(player.object);
    _colourHeld = colourKey;

    final carKey = _pressed('car');
    if (carKey && !_carHeld) _enterOrLeaveCar(player.object);
    _carHeld = carKey;
  }
}

void _buildLevel(Scene level, Vector4 colour) {
  final ground = Material.create()!;
  ground.object.setBaseColor(colour);
  final floor = MeshComponent('assets/models/cube.obj')
    ..setAllMaterials(ground);
  final solid = RigidBodySettings()
    ..motionType = MotionType.Static
    ..friction = 1.0;
  level.addChild(WorldObject()
    ..addComponent(floor)
    ..addComponent(RigidBodyComponent(CollisionShape.box(Vector3(1, 1, 1)), solid))
    ..setScale(Vector3(40, 0.5, 40))
    ..setWorldPosition(Vector3(0, -0.5, 0)));
  final sun = LightComponent(LightType.Directional)
    ..setIntensity(3.0)
    ..setCastsShadows(true);
  level.addChild(WorldObject()
    ..addComponent(sun)
    ..setWorldRotation(fromAngleAxis(0.6, Vector3(0, 1, 0)) *
        fromAngleAxis(-0.9, Vector3(1, 0, 0))));
}

/// What every machine must agree on: levels, scripts, prefabs, and calls.
void _defineWorld() {
  _levels.forEach((name, colour) =>
      Net.declareLevel(name, (level) => _buildLevel(level, colour)));
  registerScript('Walker', Walker.new);
  registerScript('Driver', Driver.new);
  definePrefab(
      'walker',
      WorldObject()
        ..setScale(Vector3(0.25, 0.3, 0.16))
        // A character stands on its position; the torso floats above the legs.
        ..setLocalPosition(Vector3(0, 0.7, 0))
        ..addComponent(MeshComponent('assets/models/cube.obj'))
        ..addComponent(CharacterControllerComponent(CharacterSettings()
          ..height = 1.0
          ..radius = 0.4))
        ..addComponent(NetworkAnimationComponent()
          ..shareFloat('speed')
          ..setOwnerDrives(true))
        ..addComponent(Walker().createComponent()));
  definePrefab(
      'car',
      WorldObject()
        ..setScale(Vector3(0.7, 0.25, 1.4))
        ..addComponent(MeshComponent('assets/models/cube.obj'))
        ..addComponent(RigidBodyComponent(CollisionShape.box(Vector3(1, 1, 1)),
            RigidBodySettings()..mass = 800.0))
        ..addComponent(_buildDrivetrain())
        ..addComponent(Driver().createComponent()));

  // Only the owner of an object may make this call, five times per second. The
  // host then decides which colour is free.
  _changeColour = Net.declareCall('changeColour',
      callsPerSecond: 5,
      handler: (call, _) => scriptOf<Player>(call.object!)!.takeNextColour());
  _enterOrLeaveCar = Net.declareCall('enterOrLeaveCar',
      callsPerSecond: 2,
      handler: (call, _) => _exchange(scriptOf<Player>(call.object!)!));
}

/// Four driven wheels, of which the front pair steers. The front is -Z.
VehicleComponent _buildDrivetrain() {
  final vehicle = VehicleComponent(VehicleSettings()..engineTorque = 150.0);
  for (final z in [-1.0, 1.0]) {
    for (final x in [-0.75, 0.75]) {
      vehicle.addWheel(VehicleWheel()
        ..position = Vector3(x, -0.25, z)
        ..radius = 0.3
        ..driven = true
        ..maxSteerDegrees = z < 0 ? 30.0 : 0.0);
    }
  }
  return vehicle;
}

@pragma('vm:entry-point')
void appEntry(int sceneAddr) {
  input!
    ..addAction(Action('forward')..addKey(KEY_W))
    ..addAction(Action('back')..addKey(KEY_S))
    ..addAction(Action('left')..addKey(KEY_A))
    ..addAction(Action('right')..addKey(KEY_D))
    ..addAction(Action('jump')..addKey(KEY_SPACE))
    ..addAction(Action('colour')..addKey(KEY_E))
    ..addAction(Action('car')..addKey(KEY_V))
    ..addAction(Action('level')..addKey(KEY_N))
    ..addAction(Action('statistics')..addKey(KEY_F3));

  final scene = sceneFromAddress(sceneAddr);
  _defineWorld();

  // The figures of the previous level are gone, whichever machine this is.
  Events.subscribe('net.level_ready', (_) => _players.clear());
  // Occurs on the host, once for each player in every level.
  Events.subscribe('net.player_ready',
      (payload) => _addPlayer(payload['peerId'] as int));
  Events.subscribe('net.peer_left', (payload) {
    if (Net.hasAuthority) _players.remove(payload['peerId']);
  });

  final ui = application!.getUIManager();
  if (ui == null) {
    // A dedicated server whose settings name no level.
    Events.subscribe('net.peer_joined', (_) {
      if (Net.level.isEmpty && !Net.isLoadingLevel) Net.changeLevel('slate');
    });
    return;
  }
  if (Net.role == NetRole.offline) Net.changeLevel('slate');
  _addMenuAndCamera(scene, ui);
}

/// Replaces the buttons in [list] by one for each server on the local network.
Future<void> _showServers(
    UIStack list, Game game, String Function() playerName) async {
  game.show('Searching...');
  try {
    final found = await Net.findServers();
    for (final button in list.getChildren()) {
      list.removeChild(button);
    }
    for (final server in found) {
      list
          .add(UIButton('${server.name}   ${server.level}   '
              '${server.players}/${server.maxPlayers}   '
              '${server.delay.inMilliseconds} ms'))
          .setOnClick(() {
        try {
          // The fingerprint protects even the first visit.
          Net.join(server.address,
              port: server.port,
              fingerprint: server.fingerprint,
              playerName: playerName());
        } on BirdNativeException catch (error) {
          game.show(error.message);
        }
      });
    }
    game.show(found.isEmpty ? 'No servers found' : '');
  } on Object catch (error) {
    game.show('$error');
  }
}

void _addMenuAndCamera(Scene scene, UIManager ui) {
  final column = ui.getRoot()!.add(UIStack(UIAxis.Vertical))
    ..setOffset(Vector2(20, 20))
    ..setGap(8);
  final status = column.add(UILabel(''));
  final menu = column.add(UIStack(UIAxis.Vertical))..setGap(8);
  final name = menu.add(UITextBox('Player'))
    ..setSize(Vector2(240, 32));
  final address = menu.add(UITextBox('127.0.0.1'))
    ..setSize(Vector2(240, 32));

  final game = Game(menu, status);
  void attempt(void Function() start) {
    try {
      start();
    } on BirdNativeException catch (error) {
      game.show(error.message);
    }
  }

  menu.add(UIButton('Host')).setOnClick(() => attempt(() {
        Net.host(playerName: name.getText(), publicListing: true);
      }));
  // Two more windows join by themselves; closing this one closes them.
  menu.add(UIButton('Try with 2 test players')).setOnClick(() => attempt(() {
        application!.startPlaytest(2);
      }));
  menu.add(UIButton('Join')).setOnClick(() => attempt(
      () => Net.join(address.getText(), playerName: name.getText())));
  // After a broken connection, the host still holds this player's figure.
  final servers = UIStack(UIAxis.Vertical)..setGap(4);
  menu.add(UIButton('Find servers')).setOnClick(
      () => _showServers(servers, game, () => name.getText()));
  menu.add(servers);
  menu.add(UIButton('Rejoin')).setOnClick(() => attempt(Net.rejoin));

  final camera = Camera(1280, 720)..addComponent(game.createComponent());
  camera.enable();
  scene.addChild(camera);
}

@pragma('vm:entry-point')
void appDeinit() => clearNativeCallbacks();
