import 'dart:async';
import 'dart:ffi' as ffi;
import 'package:ffi/ffi.dart' as pkg_ffi;

import 'bird_diagnostics.dart';
import 'events.dart';
import 'generated/bindings.dart' as b;
import 'generated/component.dart';
import 'generated/globals.dart';
import 'generated/input.dart';
import 'generated/prefab_manager.dart';
import 'generated/resource_manager.dart';
import 'generated/scene.dart';
import 'generated/ui_object.dart';
import 'generated/world_object.dart';
import 'net.dart';
import 'net_types.dart';

part 'network_script.dart';

typedef _NativeInitSig = ffi.Void Function(ffi.Pointer<ffi.Void>);
typedef _NativeProcessSig = ffi.Void Function(
    ffi.Pointer<ffi.Void>, ffi.Float);
typedef _NativeDeinitSig = ffi.Void Function(ffi.Pointer<ffi.Void>);

typedef _CreateDartScriptNative = ffi.Pointer<ffi.Void> Function(
  ffi.Pointer<ffi.NativeFunction<_NativeInitSig>>,
  ffi.Pointer<ffi.NativeFunction<_NativeProcessSig>>,
  ffi.Pointer<ffi.NativeFunction<_NativeProcessSig>>,
  ffi.Pointer<ffi.NativeFunction<_NativeDeinitSig>>,
);
typedef _CreateDartScriptDart = ffi.Pointer<ffi.Void> Function(
  ffi.Pointer<ffi.NativeFunction<_NativeInitSig>>,
  ffi.Pointer<ffi.NativeFunction<_NativeProcessSig>>,
  ffi.Pointer<ffi.NativeFunction<_NativeProcessSig>>,
  ffi.Pointer<ffi.NativeFunction<_NativeDeinitSig>>,
);

late final _CreateDartScriptDart _createDartScriptComponent = b.nativeLib
    .lookupFunction<_CreateDartScriptNative, _CreateDartScriptDart>(
        'bird_DartScriptComponent_new');

typedef _SetScriptMetadataNative = ffi.Void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, ffi.Pointer<pkg_ffi.Utf8>);
typedef _SetScriptMetadataDart = void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, ffi.Pointer<pkg_ffi.Utf8>);

typedef _SetPropBoolNative = ffi.Void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, ffi.Bool);
typedef _SetPropBoolDart = void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, bool);

typedef _SetPropIntNative = ffi.Void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, ffi.Int64);
typedef _SetPropIntDart = void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, int);

typedef _SetPropDoubleNative = ffi.Void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, ffi.Double);
typedef _SetPropDoubleDart = void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, double);

typedef _SetPropStringNative = ffi.Void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, ffi.Pointer<pkg_ffi.Utf8>);
typedef _SetPropStringDart = void Function(
    ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>, ffi.Pointer<pkg_ffi.Utf8>);

late final _SetScriptMetadataDart _setScriptMetadata = b.nativeLib
    .lookupFunction<_SetScriptMetadataNative, _SetScriptMetadataDart>(
        'bird_DartScriptComponent_setMetadata');
late final _SetPropBoolDart _setPropBool = b.nativeLib
    .lookupFunction<_SetPropBoolNative, _SetPropBoolDart>(
        'bird_DartScriptComponent_setPropertyBool');
late final _SetPropIntDart _setPropInt = b.nativeLib
    .lookupFunction<_SetPropIntNative, _SetPropIntDart>(
        'bird_DartScriptComponent_setPropertyInt');
late final _SetPropDoubleDart _setPropDouble = b.nativeLib
    .lookupFunction<_SetPropDoubleNative, _SetPropDoubleDart>(
        'bird_DartScriptComponent_setPropertyDouble');
late final _SetPropStringDart _setPropString = b.nativeLib
    .lookupFunction<_SetPropStringNative, _SetPropStringDart>(
        'bird_DartScriptComponent_setPropertyString');

typedef _DisableDartScriptNative = ffi.Void Function(
  ffi.Pointer<ffi.Void> componentPtr,
  ffi.Pointer<pkg_ffi.Utf8> reason,
);
typedef _DisableDartScriptDart = void Function(
  ffi.Pointer<ffi.Void> componentPtr,
  ffi.Pointer<pkg_ffi.Utf8> reason,
);

late final _DisableDartScriptDart _disableDartScriptComponent = b.nativeLib
    .lookupFunction<_DisableDartScriptNative, _DisableDartScriptDart>(
        'bird_DartScriptComponent_disable');
typedef _EntityGetIdNative = ffi.Uint64 Function(ffi.Pointer<ffi.Void>);
typedef _EntityGetIdDart = int Function(ffi.Pointer<ffi.Void>);
typedef _EntityResolveNative = ffi.Pointer<ffi.Void> Function(ffi.Uint64);
typedef _EntityResolveDart = ffi.Pointer<ffi.Void> Function(int);
typedef _EntityIsValidNative = ffi.Bool Function(ffi.Uint64);
typedef _EntityIsValidDart = bool Function(int);

late final _EntityGetIdDart _entityRegistryGetId = b.nativeLib
    .lookupFunction<_EntityGetIdNative, _EntityGetIdDart>(
        'bird_EntityRegistry_getID');
late final _EntityResolveDart _entityRegistryResolve = b.nativeLib
    .lookupFunction<_EntityResolveNative, _EntityResolveDart>(
        'bird_EntityRegistry_resolve');
late final _EntityIsValidDart _entityRegistryIsValid = b.nativeLib
    .lookupFunction<_EntityIsValidNative, _EntityIsValidDart>(
        'bird_EntityRegistry_isValid');

/// Hot-reload-safe entity handle backed by a stable native `EntityID`
/// (`WorldObject::getID()`).
///
/// Prefer storing [EntityHandle] instead of raw [WorldObject] proxies in
/// long-lived Dart script state so Dart hot-reloads and native entity
/// destruction never leave dangling pointers.
class EntityHandle {
  /// Stable, monotonically increasing native entity ID (0 is invalid).
  final int id;

  const EntityHandle(this.id);

  /// Creates an [EntityHandle] from a live native [WorldObject] pointer.
  factory EntityHandle.fromPointer(ffi.Pointer<ffi.Void> ptr) =>
      EntityHandle(_entityRegistryGetId(ptr));

  /// Returns true if the native entity is still alive in the engine.
  bool get isValid => id != 0 && _entityRegistryIsValid(id);

  /// Resolves this handle to a borrowed [WorldObject] proxy, or `null` if the
  /// native entity has been destroyed.
  WorldObject? resolve() {
    if (id == 0) return null;
    final ptr = _entityRegistryResolve(id);
    if (ptr == ffi.nullptr) return null;
    return WorldObject.fromHandle(ptr, owned: false);
  }
}

/// Base class for Dart scripts attached to a [WorldObject] (or [Scene]),
/// mirroring C++ `bird::ProcessScript<T>`.
///
/// Subclass [BirdScript], override [init], [process], [physicsProcess], and/or
/// [deinit], and attach it to an entity via `entity.addComponent(myScript.createComponent())`.
abstract class BirdScript<T extends WorldObject> {
  WorldObject? _host;
  ffi.Pointer<ffi.Void>? _nativeComponentPtr;
  bool _disabled = false;
  ffi.NativeCallable<_NativeInitSig>? _initCb;
  ffi.NativeCallable<_NativeProcessSig>? _processCb;
  ffi.NativeCallable<_NativeProcessSig>? _physicsProcessCb;
  ffi.NativeCallable<_NativeDeinitSig>? _deinitCb;

  /// True if this script component was disabled after throwing an unhandled
  /// exception in [init], [process], [physicsProcess], or [deinit].
  bool get isDisabled => _disabled;

  void _handleScriptError(String phase, Object error, StackTrace stackTrace) {
    final summary = '$runtimeType.$phase() threw: $error';
    BirdLog.error('DartScript', '$summary\n$stackTrace');
    _disabled = true;
    final ptr = _nativeComponentPtr;
    if (ptr != null && ptr != ffi.nullptr) {
      final reasonPtr = summary.toNativeUtf8();
      try {
        _disableDartScriptComponent(ptr, reasonPtr);
      } finally {
        pkg_ffi.calloc.free(reasonPtr);
      }
    }
  }

  /// Runs one lifecycle [body] inside the host entity's event-ownership zone,
  /// disabling this script instead of crashing the engine when it throws.
  void _runGuarded(String phase, void Function() body) {
    try {
      runZoned(
        body,
        zoneValues: <Object?, Object?>{
          birdActiveEntityIdZoneKey: _host!.getID(),
        },
      );
    } catch (error, stackTrace) {
      _handleScriptError(phase, error, stackTrace);
    }
  }

  /// Wraps the raw native host pointer into the typed entity [T].
  /// Override if using a subclass of [WorldObject] (e.g. `Camera.fromHandle`).
  T wrapHost(ffi.Pointer<ffi.Void> ptr) =>
      WorldObject.fromHandle(ptr, owned: false) as T;

  /// The host entity this script is attached to.
  T get object => _host! as T;

  /// The parent [Scene] of the host entity, if attached.
  Scene? get scene => _host?.getParent();

  /// The global [Input] singleton.
  Input? get inputManager => input;

  /// The global [ResourceManager] singleton.
  ResourceManager? get resources => resourceManager;

  /// Called once when attached to an initialized entity or when the scene initializes.
  void init() {}

  /// Called every frame before rendering with elapsed frame time [delta] in seconds.
  void process(double delta) {}

  /// Called at a fixed timestep before each physics world step.
  void physicsProcess(double fixedDelta) {}

  /// Called when the component is removed or its host entity is deinitialized.
  void deinit() {}

  /// Serialized class name for scene/prefab persistence. Defaults to
  /// [runtimeType.toString()].
  String get scriptClassName => runtimeType.toString();

  /// Optional Dart source or package path recorded during scene serialization.
  String get scriptPath => '';

  /// Exposed serializable properties (`bool`, `int`, `double`, `String`)
  /// synchronized onto the native `DartScriptComponent` when attached.
  Map<String, Object?> get exposedProperties => const {};

  /// Receives the properties saved with a prefab or scene, before the script is
  /// attached. Override together with [exposedProperties].
  void restoreProperties(Map<String, Object?> properties) {}

  /// Lets go of everything native once the component is gone.
  void _release() {
    final entityId = _host!.getID();
    Events.unsubscribeByOwner(ownerEntityId: entityId);
    final scripts = _scriptsByEntity[entityId];
    scripts?.remove(this);
    if (scripts != null && scripts.isEmpty) _scriptsByEntity.remove(entityId);
    _nativeComponentPtr = null;
    _initCb?.close();
    _processCb?.close();
    _physicsProcessCb?.close();
    _deinitCb?.close();
    _initCb = null;
    _processCb = null;
    _physicsProcessCb = null;
    _deinitCb = null;
  }

  /// Creates the native `Component` bridge backed by this Dart script instance.
  ///
  /// Pass the returned [Component] directly to `worldObject.addComponent(...)`.
  Component createComponent() {
    _disabled = false;
    _initCb = ffi.NativeCallable<_NativeInitSig>.isolateLocal(
      (ffi.Pointer<ffi.Void> hostPtr) {
        if (_disabled) return;
        final host = _host = wrapHost(hostPtr);
        (_scriptsByEntity[host.getID()] ??= []).add(this);
        _runGuarded('init', init);
      },
    );
    _processCb = ffi.NativeCallable<_NativeProcessSig>.isolateLocal(
      (ffi.Pointer<ffi.Void> hostPtr, double delta) {
        if (_disabled) return;
        _host ??= wrapHost(hostPtr);
        _runGuarded('process', () => process(delta));
      },
    );
    _physicsProcessCb = ffi.NativeCallable<_NativeProcessSig>.isolateLocal(
      (ffi.Pointer<ffi.Void> hostPtr, double fixedDelta) {
        if (_disabled) return;
        _host ??= wrapHost(hostPtr);
        _runGuarded('physicsProcess', () => physicsProcess(fixedDelta));
      },
    );
    _deinitCb = ffi.NativeCallable<_NativeDeinitSig>.isolateLocal(
      (ffi.Pointer<ffi.Void> hostPtr) {
        _host ??= wrapHost(hostPtr);
        try {
          if (!_disabled) {
            _runGuarded('deinit', deinit);
          }
        } finally {
          _release();
        }
      },
    );

    final ptr = _createDartScriptComponent(
      _initCb!.nativeFunction,
      _processCb!.nativeFunction,
      _physicsProcessCb!.nativeFunction,
      _deinitCb!.nativeFunction,
    );
    _nativeComponentPtr = ptr;

    final classPtr = scriptClassName.toNativeUtf8();
    final pathPtr = scriptPath.toNativeUtf8();
    try {
      _setScriptMetadata(ptr, classPtr, pathPtr);
    } finally {
      pkg_ffi.calloc.free(classPtr);
      pkg_ffi.calloc.free(pathPtr);
    }

    for (final entry in exposedProperties.entries) {
      final namePtr = entry.key.toNativeUtf8();
      try {
        final val = entry.value;
        if (val is bool) {
          _setPropBool(ptr, namePtr, val);
        } else if (val is int) {
          _setPropInt(ptr, namePtr, val);
        } else if (val is double) {
          _setPropDouble(ptr, namePtr, val);
        } else if (val is String) {
          final valPtr = val.toNativeUtf8();
          try {
            _setPropString(ptr, namePtr, valPtr);
          } finally {
            pkg_ffi.calloc.free(valPtr);
          }
        }
      } finally {
        pkg_ffi.calloc.free(namePtr);
      }
    }

    return Component.fromHandle(ptr, owned: true);
  }
}

late final _findComponent = b.nativeLib.lookupFunction<
    ffi.Pointer<ffi.Void> Function(
        ffi.Pointer<ffi.Void>, ffi.Pointer<pkg_ffi.Utf8>),
    ffi.Pointer<ffi.Void> Function(ffi.Pointer<ffi.Void>,
        ffi.Pointer<pkg_ffi.Utf8>)>('bird_WorldObject_findComponent');

/// Typed access to the components of an entity.
extension ComponentLookup on WorldObject {
  /// The first engine component of type [C], or null:
  /// `object.findComponent(CharacterControllerComponent.fromHandle)`.
  ///
  /// Finds components that prefabs can hold. For Dart scripts, use [scriptOf].
  C? findComponent<C extends Component>(
      C Function(ffi.Pointer<ffi.Void>, {bool owned}) wrap) {
    final found = pkg_ffi.using((arena) =>
        _findComponent(handle, '$C'.toNativeUtf8(allocator: arena)));
    return found == ffi.nullptr ? null : wrap(found, owned: false);
  }
}

final Map<int, List<BirdScript>> _scriptsByEntity = {};

/// The attached and initialized script of type [S] on [object], or null.
S? scriptOf<S extends BirdScript>(WorldObject object) =>
    _scriptsByEntity[object.getID()]?.whereType<S>().firstOrNull;

typedef _CreateScriptNative = ffi.Pointer<ffi.Void> Function(
    ffi.Pointer<pkg_ffi.Utf8>, ffi.Pointer<ffi.Void>);

final Map<String, BirdScript Function()> _scriptConstructors = {};
ffi.NativeCallable<_CreateScriptNative>? _createScriptCb;

/// Lets prefabs and saved scenes bring scripts of one class to life:
/// `registerScript('Player', Player.new)`.
///
/// [className] must equal the script's [BirdScript.scriptClassName]. Call this
/// before any such prefab or scene is loaded or spawned.
void registerScript(String className, BirdScript Function() create) {
  _scriptConstructors[className] = create;
  if (_createScriptCb != null) return;
  final callback = _createScriptCb =
      ffi.NativeCallable<_CreateScriptNative>.isolateLocal(_createScript);
  b.nativeLib.lookupFunction<
          ffi.Void Function(
              ffi.Pointer<ffi.NativeFunction<_CreateScriptNative>>),
          void Function(ffi.Pointer<ffi.NativeFunction<_CreateScriptNative>>)>(
      'bird_DartScript_setFactory')(callback.nativeFunction);
}

/// Returns null, which native code reports, when no script can be made.
ffi.Pointer<ffi.Void> _createScript(
    ffi.Pointer<pkg_ffi.Utf8> className, ffi.Pointer<ffi.Void> properties) {
  final name = className.toDartString();
  try {
    final script = _scriptConstructors[name]?.call();
    if (script == null) return ffi.nullptr;
    script.restoreProperties(Events.decodeNativePayload(properties));
    final component = script.createComponent();
    component.releaseOwnership();
    return component.handle;
  } catch (error, stackTrace) {
    BirdLog.error('DartScript', 'Creating $name threw: $error\n$stackTrace');
    return ffi.nullptr;
  }
}

/// Registers [template] as the prefab [name], then disposes of the template.
/// Classes of its scripts need [registerScript].
void definePrefab(String name, WorldObject template) {
  final defined =
      PrefabManager.get_()!.registerPrefabFromEntity(name, template);
  template.dispose();
  if (!defined) throw ArgumentError.value(name, 'name', 'cannot be a prefab');
}

/// Converts a raw scene pointer address passed to `appEntry(int sceneAddr)`
/// into a borrowed [Scene] proxy.
Scene sceneFromAddress(int sceneAddr) =>
    Scene.fromHandle(ffi.Pointer<ffi.Void>.fromAddress(sceneAddr), owned: false);

/// Fluent helper mirroring C++ `UIObject::add<T>(...)` for building UI trees.
extension UIObjectAddExtension on UIObject {
  /// Appends [child] to this node (transferring ownership to C++) and returns it.
  T add<T extends UIObject>(T child) {
    addChild(child);
    return child;
  }
}
