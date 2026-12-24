part of 'bird_script.dart';

typedef _AddFieldNative = ffi.Void Function(
    ffi.Pointer<ffi.Void>,
    ffi.Pointer<pkg_ffi.Utf8>,
    ffi.Pointer<NativeNetType>,
    ffi.Pointer<NativeNetValue>);
typedef _AddFieldDart = void Function(
    ffi.Pointer<ffi.Void>,
    ffi.Pointer<pkg_ffi.Utf8>,
    ffi.Pointer<NativeNetType>,
    ffi.Pointer<NativeNetValue>);

late final _addNetField = b.nativeLib
    .lookupFunction<_AddFieldNative, _AddFieldDart>('bird_net_script_add_field');
late final _setNetField = b.nativeLib.lookupFunction<
    ffi.Void Function(
        ffi.Pointer<ffi.Void>, ffi.Int32, ffi.Pointer<NativeNetValue>),
    void Function(ffi.Pointer<ffi.Void>, int,
        ffi.Pointer<NativeNetValue>)>('bird_net_script_set_field');
late final _setNetInput = b.nativeLib.lookupFunction<
    ffi.Void Function(
        ffi.Pointer<ffi.Void>, ffi.Pointer<NativeNetType>, ffi.Int32),
    void Function(ffi.Pointer<ffi.Void>, ffi.Pointer<NativeNetType>,
        int)>('bird_net_script_set_input');
late final _netReplaying = b.nativeLib.lookupFunction<
    ffi.Bool Function(ffi.Pointer<ffi.Void>),
    bool Function(ffi.Pointer<ffi.Void>)>('bird_net_script_replaying');

/// A value of a [NetworkScript] that every client receives from the host.
///
/// Only the host may set [value]; a client that tries gets an exception. A
/// changed value reaches each client once, and only its newest state matters:
/// for momentary happenings, use a remote call.
class NetVar<T extends Object> {
  NetVar(this.name, this.type, T initial, {this.onChanged}) : _value = initial;

  /// Unique within the script.
  final String name;
  final NetType<T> type;

  /// Runs on a client after the host changed the value. Not for the value that
  /// the object starts with: read that in [BirdScript.init].
  final void Function(T value)? onChanged;

  T _value;
  ffi.Pointer<ffi.Void>? _component;
  int _index = 0;

  T get value => _value;

  /// Throws a [b.BirdNativeException] on a client, and for a value outside
  /// [type]. A float with a range is clamped and rounded for clients.
  set value(T next) {
    final component = _component;
    if (component != null) {
      pkg_ffi.using((arena) {
        final native = arena<NativeNetValue>();
        type.store(next, native.ref, arena);
        _setNetField(component, _index, native);
        b.checkNativeError();
      });
    }
    _value = next;
  }

  void _attach(ffi.Pointer<ffi.Void> component, int index) {
    pkg_ffi.using((arena) {
      final initial = arena<NativeNetValue>();
      type.store(_value, initial.ref, arena);
      _addNetField(component, name.toNativeUtf8(allocator: arena),
          describeNetTypes([type], arena), initial);
      b.checkNativeError();
    });
    _component = component;
    _index = index;
  }

  void _receive(NativeNetValue from, {required bool notify}) {
    _value = type.load(from);
    if (notify) onChanged?.call(_value);
  }
}

/// A script for objects that exist on every machine of a session.
///
/// Register the class with [registerScript], put an instance on a prefab with
/// [definePrefab], and let the host create the object through [Net.spawn].
/// Every machine then runs its own instance. The host simulates; clients
/// display. Guard whatever changes the world with [hasAuthority].
///
/// To let a player steer the object, describe the controls in [inputTypes],
/// read them in [sampleInput], and act on them in [simulate]. With a
/// `CharacterControllerComponent`, or a dynamic `RigidBodyComponent` such as
/// that of a vehicle, beside the script, the owner's machine predicts the
/// movement, so that controls respond at once.
abstract class NetworkScript<T extends WorldObject> extends BirdScript<T>
    implements NetScriptPort {
  /// The replicated values. Keep each in a final field and list it here.
  List<NetVar<Object>> get netVars => const [];

  /// The parts of one step of player input: at most 32 bytes, without text.
  List<NetType<Object>> get inputTypes => const [];

  /// Reads the local player's controls, one value for each of [inputTypes].
  /// Runs once per fixed step, only on the owner's machine.
  List<Object> sampleInput() => const [];

  /// Acts on one step of input, for example with
  /// `CharacterControllerComponent.setMoveVelocity` or
  /// `VehicleComponent.setControls`. Runs before physics, on
  /// the host and on the owner's machine.
  ///
  /// For a prediction to hold, the result may depend only on the input, the
  /// character or body, and the object's rotation. The owner's machine repeats steps
  /// after a correction; start no sounds or effects while [isReplaying], and remove
  /// no objects, which would fail.
  void simulate(List<Object> input, double fixedDelta) {}

  /// True while past steps are repeated to absorb a correction from the host.
  bool get isReplaying {
    final component = _nativeComponentPtr;
    return component != null && _netReplaying(component);
  }

  /// This object's identity, or null when it was not created by [Net.spawn].
  NetIdentity? get identity =>
      _host == null ? null : Net.identityOf(_host!);

  /// True where this object is simulated: on the host, and offline.
  bool get hasAuthority => identity?.hasAuthority ?? true;

  /// True on the machine of the player this object belongs to.
  bool get isLocallyOwned => identity?.isLocallyOwned ?? true;

  late final List<NetVar<Object>> _netVars = List.unmodifiable(netVars);
  late final List<NetType<Object>> _inputTypes = List.unmodifiable(inputTypes);

  @override
  Component createComponent() {
    registerNetCallbacks();
    final component = super.createComponent();
    for (var i = 0; i < _netVars.length; i++) {
      _netVars[i]._attach(component.handle, i);
    }
    if (_inputTypes.isNotEmpty) {
      pkg_ffi.using((arena) => _setNetInput(component.handle,
          describeNetTypes(_inputTypes, arena), _inputTypes.length));
      b.checkNativeError();
    }
    netScriptPorts[component.handle.address] = this;
    return component;
  }

  @override
  void _release() {
    netScriptPorts.remove(_nativeComponentPtr?.address);
    for (final netVar in _netVars) {
      netVar._component = null;
    }
    super._release();
  }

  @override
  void receiveNetVar(int index, NativeNetValue value) {
    // The first values arrive before init(), when no object is attached yet.
    final attached = _host != null;
    void receive() => _netVars[index]._receive(value, notify: attached);
    attached ? _runGuarded('onChanged', receive) : receive();
  }

  @override
  bool sampleNetInput(ffi.Pointer<NativeNetValue> out) {
    if (_disabled || _host == null) return false;
    _runGuarded('sampleInput', () {
      pkg_ffi.using((arena) =>
          storeNetValues(_inputTypes, sampleInput(), out, arena));
    });
    return !_disabled;
  }

  @override
  bool simulateNetInput(
      ffi.Pointer<NativeNetValue> input, double fixedDelta) {
    if (_disabled || _host == null) return true;
    final values = loadNetValues(_inputTypes, input);
    if (isLocallyOwned) {
      _runGuarded('simulate', () => simulate(values, fixedDelta));
      return true;
    }
    // A stranger's input must not disable the script; the host removes them.
    try {
      simulate(values, fixedDelta);
      return true;
    } catch (error, stackTrace) {
      BirdLog.error('DartScript',
          '$runtimeType.simulate() threw on remote input: $error\n$stackTrace');
      return false;
    }
  }
}
