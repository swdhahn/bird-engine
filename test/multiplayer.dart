/// A small multiplayer game: coloured cubes that run and jump on a platform.
///
/// Host and play:       Bird test/multiplayer.dart ""     (then press Host)
/// Join:                Bird test/multiplayer.dart "" --connect 127.0.0.1 --name Ada
/// Dedicated server:    Bird test/multiplayer.dart "" --server server.json
///
/// Controls: WASD to move, Space to jump, E to change colour, F3 for network
/// statistics.
library;

import 'dart:ffi' as ffi;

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

/// One player's cube. Runs on every machine: the host decides, clients display.
class Player extends NetworkScript<WorldObject> {
  static const double _walkSpeed = 6.0;
  static const double _jumpSpeed = 6.0;

  late final colour = NetVar('colour', NetInt(0, _colours.length - 1), 0,
      onChanged: (_) => _paint());

  @override
  List<NetVar<Object>> get netVars => [colour];

  // One step of input: sideways, forwards, and jump, in 17 bits.
  @override
  List<NetType<Object>> get inputTypes => const [
        NetFloat.range(-1, 1, 0.01),
        NetFloat.range(-1, 1, 0.01),
        NetBool(),
      ];

  late final CharacterControllerComponent _character =
      object.findComponent(CharacterControllerComponent.fromHandle)!;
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
  List<Object> sampleInput() {
    final controls = inputManager!;
    double axis(String positive, String negative) =>
        controls.getActionValue(positive) - controls.getActionValue(negative);
    return [
      axis('right', 'left'),
      axis('back', 'forward'),
      controls.getActionValue('jump') > 0.5,
    ];
  }

  @override
  void simulate(List<Object> input, double fixedDelta) {
    final x = input[0] as double;
    final z = input[1] as double;
    final jump = input[2] as bool;
    var move = Vector3(x, 0, z);
    if (move.length > 1) move = move.normalized();
    _character.setMoveVelocity(move * _walkSpeed);
    if (jump) _character.jump(_jumpSpeed);
  }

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
}

/// Host: the cube of every player, by peer id.
final Map<int, Player> _players = {};

void _addPlayer(int peerId) {
  final cube = Net.spawn('player', Vector3((peerId % 8) * 2.0 - 7.0, 1.0, 0.0),
      owner: peerId);
  final player = _players[peerId] = scriptOf<Player>(cube)!;
  player.takeNextColour();
}

/// Follows the local player, keeps the menu current, and reads the E key.
class Game extends BirdScript<Camera> {
  Game(this._menu, this._status);

  final UIObject _menu;
  final UILabel _status;
  String _message = '';
  bool _colourHeld = false;
  bool _statisticsHeld = false;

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
    for (final event in ['net.failed', 'net.disconnected']) {
      Events.subscribe(event, (payload) => show('${payload['reason']}'));
    }
  }

  void show(String message) => _message = message;

  WorldObject? _localCube() {
    for (final child in scene!.getChildren()) {
      if (Net.identityOf(child) != null &&
          scriptOf<Player>(child)!.isLocallyOwned) {
        return child;
      }
    }
    return null;
  }

  @override
  void process(double delta) {
    final offline = Net.role == NetRole.offline;
    _menu.setVisible(offline);
    _status.setText(offline ? _message : Net.players.values.join('   '));

    final statisticsKey = inputManager!.getActionValue('statistics') > 0.5;
    if (statisticsKey && !_statisticsHeld) {
      application!.setNetworkStatsVisible(!application!.isNetworkStatsVisible());
    }
    _statisticsHeld = statisticsKey;

    final cube = _localCube();
    if (cube == null) return;
    final seen = cube
        .findComponent(CharacterControllerComponent.fromHandle)!
        .getInterpolatedPosition();
    object.setWorldPosition(seen + Vector3(0, 9, 13));

    final colourKey = inputManager!.getActionValue('colour') > 0.5;
    if (colourKey && !_colourHeld) _changeColour(cube);
    _colourHeld = colourKey;
  }
}

void _addPlatform(Scene scene) {
  final slate = Material.create()!;
  slate.object.setBaseColor(Vector4(0.16, 0.19, 0.24, 1.0));
  final floor = MeshComponent('assets/models/cube.obj')
    ..setAllMaterials(slate);
  scene.addChild(WorldObject()
    ..addComponent(floor)
    ..setScale(Vector3(15, 0.5, 15))
    ..setWorldPosition(Vector3(0, -0.5, 0)));
  // Half a cube above what is seen: a character stands on its position, while
  // the cube mesh is centred on it.
  final solid = RigidBodySettings()..motionType = MotionType.Static;
  scene.addChild(WorldObject()
    ..addComponent(
        RigidBodyComponent(CollisionShape.box(Vector3(15, 0.5, 15)), solid))
    ..setWorldPosition(Vector3.zero()));
  final sun = LightComponent(LightType.Directional)
    ..setIntensity(3.0)
    ..setCastsShadows(true);
  scene.addChild(WorldObject()
    ..addComponent(sun)
    ..setWorldRotation(fromAngleAxis(0.6, Vector3(0, 1, 0)) *
        fromAngleAxis(-0.9, Vector3(1, 0, 0))));
}

/// What every machine must agree on: scripts, prefabs, and calls.
void _defineWorld() {
  registerScript('Player', Player.new);
  definePrefab(
      'player',
      WorldObject()
        ..setScale(Vector3(0.5, 0.5, 0.5))
        ..addComponent(MeshComponent('assets/models/cube.obj'))
        ..addComponent(CharacterControllerComponent(CharacterSettings()
          ..height = 1.0
          ..radius = 0.4))
        ..addComponent(Player().createComponent()));

  // Only the owner of a cube may make this call, five times per second. The
  // host then decides which colour is free.
  _changeColour = Net.declareCall('changeColour',
      callsPerSecond: 5,
      handler: (call, _) => scriptOf<Player>(call.object!)!.takeNextColour());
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
    ..addAction(Action('statistics')..addKey(KEY_F3));

  final scene = sceneFromAddress(sceneAddr);
  _defineWorld();
  _addPlatform(scene);

  // These two events occur on every machine; only the host creates cubes.
  Events.subscribe('net.peer_joined', (payload) {
    if (Net.hasAuthority) _addPlayer(payload['peerId'] as int);
  });
  Events.subscribe('net.peer_left', (payload) {
    if (Net.hasAuthority) _players.remove(payload['peerId']);
  });

  final ui = application!.getUIManager();
  if (ui == null) return; // a dedicated server has no window
  _addMenuAndCamera(scene, ui);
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
        Net.host(playerName: name.getText());
        _addPlayer(Net.localPeerId);
      }));
  // Two more windows join by themselves; closing this one closes them.
  menu.add(UIButton('Try with 2 test players')).setOnClick(() => attempt(() {
        application!.startPlaytest(2);
        _addPlayer(Net.localPeerId);
      }));
  menu.add(UIButton('Join')).setOnClick(() => attempt(
      () => Net.join(address.getText(), playerName: name.getText())));

  final camera = Camera(1280, 720)..addComponent(game.createComponent());
  camera.enable();
  scene.addChild(camera);
}

@pragma('vm:entry-point')
void appDeinit() => clearNativeCallbacks();
