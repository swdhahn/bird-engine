import 'dart:ffi' as ffi;

import 'package:ffi/ffi.dart';

import 'bird_diagnostics.dart';
import 'generated/bindings.dart' as b;
import 'generated/math.dart';
import 'generated/scene.dart';
import 'generated/world_object.dart';
import 'net_types.dart';

typedef _Handle = ffi.Pointer<ffi.Void>;
typedef _Text = ffi.Pointer<Utf8>;
typedef _Values = ffi.Pointer<NativeNetValue>;

late final _host = b.nativeLib.lookupFunction<
    ffi.Void Function(_Text, _Text, _Text, ffi.Int32, ffi.Int32, ffi.Float,
        _Text, _Text, _Text, _Text, ffi.Float, ffi.Float),
    void Function(_Text, _Text, _Text, int, int, double, _Text, _Text, _Text,
        _Text, double, double)>('bird_net_host');
late final _join = b.nativeLib.lookupFunction<
    ffi.Void Function(_Text, ffi.Int32, _Text, _Text, _Text, _Text, _Text),
    void Function(
        _Text, int, _Text, _Text, _Text, _Text, _Text)>('bird_net_join');
late final _leave = b.nativeLib
    .lookupFunction<ffi.Void Function(), void Function()>('bird_net_leave');
late final _role = b.nativeLib
    .lookupFunction<ffi.Int32 Function(), int Function()>('bird_net_role');
late final _active = b.nativeLib
    .lookupFunction<ffi.Bool Function(), bool Function()>('bird_net_active');
late final _localPeer = b.nativeLib
    .lookupFunction<ffi.Uint32 Function(), int Function()>('bird_net_local_peer');
late final _serverSeconds = b.nativeLib
    .lookupFunction<ffi.Double Function(), double Function()>(
        'bird_net_server_seconds');
late final _kick = b.nativeLib.lookupFunction<
    ffi.Void Function(ffi.Uint32, _Text),
    void Function(int, _Text)>('bird_net_kick');
late final _fingerprint = b.nativeLib
    .lookupFunction<_Text Function(), _Text Function()>('bird_net_fingerprint');
late final _nextPlayer = b.nativeLib
    .lookupFunction<ffi.Int64 Function(ffi.Uint32), int Function(int)>(
        'bird_net_next_player');
late final _playerName = b.nativeLib
    .lookupFunction<_Text Function(ffi.Uint32), _Text Function(int)>(
        'bird_net_player_name');
late final _stats = b.nativeLib.lookupFunction<
    ffi.Bool Function(ffi.Uint32, ffi.Pointer<ffi.Double>),
    bool Function(int, ffi.Pointer<ffi.Double>)>('bird_net_stats');
late final _corrections = b.nativeLib
    .lookupFunction<ffi.Uint64 Function(), int Function()>(
        'bird_net_corrections');
late final _spawn = b.nativeLib.lookupFunction<
    _Handle Function(_Text, ffi.Pointer<ffi.Double>, ffi.Uint32),
    _Handle Function(_Text, ffi.Pointer<ffi.Double>, int)>('bird_net_spawn');
late final _despawn = b.nativeLib
    .lookupFunction<ffi.Void Function(_Handle), void Function(_Handle)>(
        'bird_net_despawn');
late final _find = b.nativeLib
    .lookupFunction<_Handle Function(ffi.Uint32), _Handle Function(int)>(
        'bird_net_find');
late final _identity = b.nativeLib.lookupFunction<
    ffi.Bool Function(_Handle, ffi.Pointer<ffi.Uint32>),
    bool Function(_Handle, ffi.Pointer<ffi.Uint32>)>('bird_net_identity');
late final _setViewDistance = b.nativeLib.lookupFunction<
    ffi.Void Function(_Handle, ffi.Float),
    void Function(_Handle, double)>('bird_net_set_view_distance');
late final _setViewpoint = b.nativeLib.lookupFunction<
    ffi.Void Function(ffi.Uint32, ffi.Pointer<ffi.Double>),
    void Function(int, ffi.Pointer<ffi.Double>)>('bird_net_set_viewpoint');
late final _declareLevel = b.nativeLib.lookupFunction<
    ffi.Void Function(ffi.Int32, _Text),
    void Function(int, _Text)>('bird_net_declare_level');
late final _declareLevelFile = b.nativeLib.lookupFunction<
    ffi.Void Function(_Text, _Text),
    void Function(_Text, _Text)>('bird_net_declare_level_file');
late final _changeLevel = b.nativeLib
    .lookupFunction<ffi.Void Function(_Text), void Function(_Text)>(
        'bird_net_change_level');
late final _level = b.nativeLib
    .lookupFunction<_Text Function(), _Text Function()>('bird_net_level');
late final _levelLoading = b.nativeLib
    .lookupFunction<ffi.Bool Function(), bool Function()>(
        'bird_net_level_loading');
late final _setPersistent = b.nativeLib.lookupFunction<
    ffi.Void Function(_Handle, ffi.Bool),
    void Function(_Handle, bool)>('bird_net_set_persistent');
late final _beginRewind = b.nativeLib
    .lookupFunction<ffi.Void Function(ffi.Uint32), void Function(int)>(
        'bird_net_begin_rewind');
late final _endRewind = b.nativeLib
    .lookupFunction<ffi.Void Function(), void Function()>(
        'bird_net_end_rewind');
late final _simulate = b.nativeLib.lookupFunction<
    ffi.Void Function(ffi.Double, ffi.Double, ffi.Double, ffi.Double),
    void Function(double, double, double, double)>('bird_net_simulate');
late final _declareCall = b.nativeLib.lookupFunction<
    ffi.Void Function(ffi.Int32, _Text, ffi.Pointer<NativeNetType>, ffi.Int32,
        ffi.Int32, ffi.Bool, ffi.Bool, ffi.Float),
    void Function(int, _Text, ffi.Pointer<NativeNetType>, int, int, bool, bool,
        double)>('bird_net_declare_call');
late final _call = b.nativeLib.lookupFunction<
    ffi.Bool Function(_Text, _Handle, _Values, ffi.Int32),
    bool Function(_Text, _Handle, _Values, int)>('bird_net_call');

/// Runs a native function and throws the C++ exception that ended it, if any.
T _checked<T>(T Function() call) {
  final result = call();
  b.checkNativeError();
  return result;
}

/// Runs [body] with a native copy of a password, wiped afterwards.
void _withSecret(String secret, Arena arena, void Function(_Text) body) {
  final text = secret.toNativeUtf8(allocator: arena);
  final size = text.length;
  try {
    body(text);
  } finally {
    text.cast<ffi.Uint8>().asTypedList(size).fillRange(0, size, 0);
  }
}

/// What this machine is in the current session.
enum NetRole { offline, client, host }

/// Where a remote call runs.
enum NetTarget {
  /// On the host only.
  host,

  /// On the machine of the player who owns the object.
  owner,

  /// On the host and on every client, the caller included.
  everyone,
}

/// Identity of an object that exists on every machine of the session.
class NetIdentity {
  const NetIdentity._(
      this.netId, this.ownerPeerId, this.hasAuthority, this.isLocallyOwned);

  /// Same on every machine; never reused within a session.
  final int netId;

  /// The player this object belongs to; 0 for the host and the world itself.
  final int ownerPeerId;

  /// True where the object is simulated: on the host.
  final bool hasAuthority;

  /// True on the machine of the player this object belongs to.
  final bool isLocallyOwned;
}

/// Quality of the link to one peer.
class NetLinkStats {
  const NetLinkStats._(
      this.roundTripSeconds, this.variationSeconds, this.packetLoss);
  final double roundTripSeconds;
  final double variationSeconds;

  /// Smoothed fraction of packets lost, from 0 to 1.
  final double packetLoss;
}

/// Circumstances of a remote call that is running.
class NetCallInfo {
  const NetCallInfo._(this.caller, this.object);

  /// Player who made the call, as established by the host; 0 is the host.
  final int caller;

  /// Object called upon, or null for a call without one.
  final WorldObject? object;
}

/// Runs a remote call. [arguments] match the declared types, in order.
typedef NetCallHandler = void Function(
    NetCallInfo call, List<Object> arguments);

/// A function that machines of the session run on one another. Create it with
/// [Net.declareCall].
class NetCall {
  NetCall._(this.name, this._types, this._handler);

  final String name;
  final List<NetType<Object>> _types;
  final NetCallHandler _handler;

  /// Makes the call upon [object], or upon none.
  ///
  /// Runs at once when this machine is the host and a target; otherwise the
  /// call leaves with the next network tick. Offline, this machine acts as the
  /// host.
  ///
  /// Returns false when the call was dropped: above its rate, or while still
  /// joining. Throws a [b.BirdNativeException] when this player may not call
  /// upon [object], or an argument lies outside its type.
  bool call(WorldObject? object, [List<Object> arguments = const []]) =>
      using((arena) {
        final values = arena<NativeNetValue>(_types.length + 1);
        storeNetValues(_types, arguments, values, arena);
        return _checked(() => _call(name.toNativeUtf8(allocator: arena),
            object?.handle ?? ffi.nullptr, values, _types.length));
      });
}

/// Multiplayer sessions: hosting, joining, and the objects and calls they share.
///
/// Progress arrives through `Events`: `net.connected` (`peerId`, `scene`),
/// `net.disconnected` (`reason`), `net.failed` (`reason`), `net.peer_joined`
/// (`peerId`, `name`), and `net.peer_left` (`peerId`, `reason`).
abstract final class Net {
  static final List<NetCall> _calls = [];
  static final List<void Function(Scene level)> _levels = [];

  /// Accepts players on UDP [port]. This machine becomes peer 0.
  ///
  /// The server's key is kept in [identityFile], created on first use. Players
  /// who return recognize the server by that key, so keep the file private; an
  /// empty path makes a throwaway key.
  ///
  /// With a [viewDistance], in metres, players receive only objects that near
  /// to one they own; see [setViewDistance]. [maxRewind] bounds [rewind], in
  /// seconds. Throws a [b.BirdNativeException] when a
  /// session is already active, a setting is invalid, or the port is taken.
  static void host({
    String name = 'Bird Server',
    String playerName = 'Host',
    String bindAddress = '',
    int port = 7777,
    int maxPlayers = 16,
    double tickRate = 30.0,
    String scene = '',
    String password = '',
    String gameId = '',
    String identityFile = 'server.key',
    double viewDistance = 0.0,
    double maxRewind = 0.3,
  }) {
    using((arena) => _withSecret(password, arena, (secret) {
          _Text text(String value) => value.toNativeUtf8(allocator: arena);
          _checked(() => _host(
              text(name),
              text(playerName),
              text(bindAddress),
              port,
              maxPlayers,
              tickRate,
              text(scene),
              secret,
              text(gameId),
              text(identityFile),
              viewDistance,
              maxRewind));
        }));
  }

  /// Begins joining a server. The outcome arrives as `net.connected` or
  /// `net.failed`.
  ///
  /// [fingerprint] comes with an invitation and proves the server's identity.
  /// Without one, the key seen on the first visit is remembered in
  /// [knownServersFile] and required from then on.
  static void join(
    String address, {
    int port = 7777,
    String playerName = 'Player',
    String password = '',
    String gameId = '',
    String fingerprint = '',
    String knownServersFile = 'known_servers.txt',
  }) {
    using((arena) => _withSecret(password, arena, (secret) {
          _Text text(String value) => value.toNativeUtf8(allocator: arena);
          _checked(() => _join(text(address), port, text(playerName), secret,
              text(gameId), text(fingerprint), text(knownServersFile)));
        }));
  }

  /// Ends the session, telling every peer. Emits no event.
  static void leave() => _checked(_leave);

  static NetRole get role => NetRole.values[_checked(_role)];

  /// True where the shared world is simulated: on the host, and offline.
  static bool get hasAuthority => role != NetRole.client;

  /// True on a host, and on a client once admitted.
  static bool get isActive => _checked(_active);

  /// This machine's player; the host is 0.
  static int get localPeerId => _checked(_localPeer);

  /// Names of every player present, including the local one, by peer id.
  static Map<int, String> get players {
    final players = <int, String>{};
    for (var id = _checked(() => _nextPlayer(0));
        id >= 0;
        id = _nextPlayer(id + 1)) {
      players[id] = _playerName(id).toDartString();
    }
    return players;
  }

  /// Simulation time on the host, and the synchronized estimate on a client.
  static double get serverSeconds => _checked(_serverSeconds);

  /// Fingerprint of the server's key, for invitations.
  static String get serverFingerprint => _checked(_fingerprint).toDartString();

  /// Host only: removes a player, who is shown the [reason].
  static void kick(int peerId, String reason) => using((arena) =>
      _checked(() => _kick(peerId, reason.toNativeUtf8(allocator: arena))));

  /// Measurements of the link to [peerId], or null when there is none. A
  /// client has one link: to the host, 0.
  static NetLinkStats? stats(int peerId) => using((arena) {
        final out = arena<ffi.Double>(3);
        if (!_checked(() => _stats(peerId, out))) return null;
        return NetLinkStats._(out[0], out[1], out[2]);
      });

  /// Predictions this machine has had to correct so far.
  static int get correctionCount => _checked(_corrections);

  /// Creates a prefab here and on every client, present and future.
  ///
  /// Every machine must have registered [prefab] under the same name. The
  /// object despawns when its [owner] leaves. Throws on a client: only the
  /// host decides what exists.
  static WorldObject spawn(String prefab, Vector3 position,
          {Quaternion? rotation, int owner = 0}) =>
      using((arena) {
        final turn = rotation ?? Quaternion.identity();
        final pose = arena<ffi.Double>(7);
        pose[0] = position.x;
        pose[1] = position.y;
        pose[2] = position.z;
        pose[3] = turn.x;
        pose[4] = turn.y;
        pose[5] = turn.z;
        pose[6] = turn.w;
        return WorldObject.fromHandle(
            _checked(() =>
                _spawn(prefab.toNativeUtf8(allocator: arena), pose, owner)),
            owned: false);
      });

  /// Removes a spawned object everywhere. Throws on a client.
  static void despawn(WorldObject object) =>
      _checked(() => _despawn(object.handle));

  /// Declares a level that code builds. Declare the same levels on every
  /// machine, in `appEntry`: the host sends only the name.
  ///
  /// [build] fills a new, empty scene, which the next change of level removes.
  static void declareLevel(String name, void Function(Scene level) build) {
    using((arena) => _checked(() =>
        _declareLevel(_levels.length, name.toNativeUtf8(allocator: arena))));
    _levels.add(build);
  }

  /// Declares a level saved in a scene file.
  static void declareLevelFile(String name, String path) =>
      using((arena) => _checked(() => _declareLevelFile(
          name.toNativeUtf8(allocator: arena),
          path.toNativeUtf8(allocator: arena))));

  /// Moves every player to another level. Throws on a client.
  ///
  /// The previous level disappears, and so does every spawned object that is
  /// not persistent. `net.level_loading` (`level`) occurs first, on every
  /// machine, and leaves two frames in which to show a notice. Then follow
  /// `net.level_ready` (`level`) on each machine that has loaded, and
  /// `net.player_ready` (`peerId`, `level`) on the host once for each player:
  /// the moment to spawn that player's object.
  ///
  /// Also works offline. A session begins in the level named by `scene` in
  /// [host] or in the server's settings, when such a level is declared.
  static void changeLevel(String name) => using((arena) =>
      _checked(() => _changeLevel(name.toNativeUtf8(allocator: arena))));

  /// The loaded level, or an empty text.
  static String get level => _checked(_level).toDartString();

  /// True from the announcement of a level until this machine has loaded.
  static bool get isLoadingLevel => _checked(_levelLoading);

  /// Host only: whether [object] accompanies the players into the next level.
  static void setPersistent(WorldObject object, bool persistent) =>
      _checked(() => _setPersistent(object.handle, persistent));

  /// Host only: how near a player must be to receive [object], instead of the
  /// session's view distance. 0 shows the object to everyone, wherever they
  /// are. The owner always receives it.
  static void setViewDistance(WorldObject object, double metres) =>
      _checked(() => _setViewDistance(object.handle, metres));

  /// Host only: where a player looks from, such as a spectator's camera. Null
  /// returns to the objects the player owns.
  static void setViewpoint(int peerId, Vector3? position) => using((arena) {
        var place = ffi.nullptr.cast<ffi.Double>();
        if (position != null) {
          place = arena<ffi.Double>(3);
          place[0] = position.x;
          place[1] = position.y;
          place[2] = position.z;
        }
        _checked(() => _setViewpoint(peerId, place));
      });

  /// Host only: runs [query] while bodies and characters stand where the player
  /// [peerId] saw them, so that a shot hits what that player aimed at:
  ///
  /// ```dart
  /// final hit = Net.rewind(call.caller, () => world.raycast(from, along, 100, 0x7f));
  /// ```
  ///
  /// Affects raycasts, shape casts, and overlaps only; transforms keep their
  /// present values. The player's own objects do not move.
  static T rewind<T>(int peerId, T Function() query) {
    _checked(() => _beginRewind(peerId));
    try {
      return query();
    } finally {
      _checked(_endRewind);
    }
  }

  /// Degrades what this machine sends, to rehearse a poor connection. Times are
  /// in seconds, [loss] and [duplicates] in fractions from 0 to 1. Call without
  /// arguments to end the rehearsal.
  static void simulateConditions({
    double latency = 0.0,
    double jitter = 0.0,
    double loss = 0.0,
    double duplicates = 0.0,
  }) =>
      _checked(() => _simulate(latency, jitter, loss, duplicates));

  /// The live object with this [netId], or null.
  static WorldObject? find(int netId) {
    final object = _checked(() => _find(netId));
    return object == ffi.nullptr
        ? null
        : WorldObject.fromHandle(object, owned: false);
  }

  /// The identity of [object], or null when no session shares that object.
  static NetIdentity? identityOf(WorldObject object) => using((arena) {
        final out = arena<ffi.Uint32>(4);
        if (!_checked(() => _identity(object.handle, out))) return null;
        return NetIdentity._(out[0], out[1], out[2] != 0, out[3] != 0);
      });

  /// Declares a function that machines run on one another. Declare the same
  /// calls on every machine, in `appEntry`, before the session begins.
  ///
  /// A player may call only upon objects that player owns, unless
  /// [openToEveryone]. The host always may. Each player may make
  /// [callsPerSecond]; more are dropped, and a flood removes the player. Every
  /// argument is checked against [types] before [handler] runs.
  ///
  /// What remains for [handler] is whether the call makes sense: is the target
  /// in range, is the weapon loaded? Judge on the host first, by targeting
  /// [NetTarget.host], and let that handler make a second call to everyone.
  /// When a client's call makes [handler] throw on the host, the client is
  /// removed and the server continues.
  ///
  /// Set [reliable] to false for frequent cosmetic calls that may be lost.
  static NetCall declareCall(
    String name, {
    List<NetType<Object>> types = const [],
    NetTarget target = NetTarget.host,
    bool reliable = true,
    bool openToEveryone = false,
    double callsPerSecond = 10.0,
    required NetCallHandler handler,
  }) {
    registerNetCallbacks();
    final call = NetCall._(name, List.unmodifiable(types), handler);
    using((arena) => _checked(() => _declareCall(
        _calls.length,
        name.toNativeUtf8(allocator: arena),
        describeNetTypes(types, arena),
        types.length,
        target.index,
        !reliable,
        openToEveryone,
        callsPerSecond)));
    _calls.add(call);
    return call;
  }

  static bool _buildLevel(int index, _Handle scene) {
    try {
      _levels[index](Scene.fromHandle(scene));
      return true;
    } catch (error, stackTrace) {
      BirdLog.error('Net', 'A level threw while loading: $error\n$stackTrace');
      return false;
    }
  }

  static bool _runCall(int index, int caller, _Handle object, _Values from) {
    final call = _calls[index];
    try {
      call._handler(
          NetCallInfo._(
              caller,
              object == ffi.nullptr
                  ? null
                  : WorldObject.fromHandle(object, owned: false)),
          loadNetValues(call._types, from));
      return true;
    } catch (error, stackTrace) {
      BirdLog.error('Net', "Remote call '${call.name}' from peer $caller threw: "
          '$error\n$stackTrace');
      return false;
    }
  }
}

/// Engine-internal: what native code asks of a script on one component.
abstract interface class NetScriptPort {
  void receiveNetVar(int index, NativeNetValue value);
  bool sampleNetInput(ffi.Pointer<NativeNetValue> out);
  bool simulateNetInput(ffi.Pointer<NativeNetValue> input, double fixedDelta);
}

/// Engine-internal: scripts by the address of their native component.
final Map<int, NetScriptPort> netScriptPorts = {};

typedef _CallNative = ffi.Bool Function(
    ffi.Int32, ffi.Uint32, _Handle, _Values);
typedef _FieldNative = ffi.Void Function(_Handle, ffi.Int32, _Values);
typedef _SampleNative = ffi.Bool Function(_Handle, _Values);
typedef _SimulateNative = ffi.Bool Function(_Handle, _Values, ffi.Float);
typedef _LevelNative = ffi.Bool Function(ffi.Int32, _Handle);

ffi.NativeCallable<_CallNative>? _onCall;

/// Engine-internal: lets native code reach this isolate. Later calls do nothing.
void registerNetCallbacks() {
  if (_onCall != null) return;
  final onCall = _onCall = ffi.NativeCallable<_CallNative>.isolateLocal(
      Net._runCall,
      exceptionalReturn: false);
  // Open until the isolate ends, like the scripts they serve.
  final onField = ffi.NativeCallable<_FieldNative>.isolateLocal(
      (_Handle component, int index, _Values value) =>
          netScriptPorts[component.address]?.receiveNetVar(index, value.ref));
  final onSample = ffi.NativeCallable<_SampleNative>.isolateLocal(
      (_Handle component, _Values out) =>
          netScriptPorts[component.address]?.sampleNetInput(out) ?? false,
      exceptionalReturn: false);
  final onSimulate = ffi.NativeCallable<_SimulateNative>.isolateLocal(
      (_Handle component, _Values input, double fixedDelta) =>
          netScriptPorts[component.address]
              ?.simulateNetInput(input, fixedDelta) ??
          false,
      exceptionalReturn: false);
  final onLevel = ffi.NativeCallable<_LevelNative>.isolateLocal(
      Net._buildLevel,
      exceptionalReturn: false);
  b.nativeLib.lookupFunction<
          ffi.Void Function(
              ffi.Pointer<ffi.NativeFunction<_CallNative>>,
              ffi.Pointer<ffi.NativeFunction<_FieldNative>>,
              ffi.Pointer<ffi.NativeFunction<_SampleNative>>,
              ffi.Pointer<ffi.NativeFunction<_SimulateNative>>,
              ffi.Pointer<ffi.NativeFunction<_LevelNative>>),
          void Function(
              ffi.Pointer<ffi.NativeFunction<_CallNative>>,
              ffi.Pointer<ffi.NativeFunction<_FieldNative>>,
              ffi.Pointer<ffi.NativeFunction<_SampleNative>>,
              ffi.Pointer<ffi.NativeFunction<_SimulateNative>>,
              ffi.Pointer<ffi.NativeFunction<_LevelNative>>)>(
      'bird_net_register_callbacks')(onCall.nativeFunction,
      onField.nativeFunction, onSample.nativeFunction, onSimulate.nativeFunction,
      onLevel.nativeFunction);
}
