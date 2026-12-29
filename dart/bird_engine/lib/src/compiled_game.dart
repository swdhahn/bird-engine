import 'dart:async';
import 'dart:ffi' as ffi;
import 'dart:io';

import 'package:ffi/ffi.dart';

import 'bird_diagnostics.dart';
import 'generated/bindings.dart' as b;

/// Mirrors `BirdCompiledGame`.
final class _NativeGame extends ffi.Struct {
  external ffi.Pointer<ffi.NativeFunction<ffi.Void Function(ffi.Int64)>> enter;
  external ffi.Pointer<ffi.NativeFunction<ffi.Void Function()>> leave;
  external ffi.Pointer<ffi.NativeFunction<ffi.Void Function()>> drainMicrotasks;
}

typedef _RunNative = ffi.Int32 Function(
    ffi.Int32, ffi.Pointer<ffi.Pointer<Utf8>>, ffi.Pointer<_NativeGame>);
typedef _RunDart = int Function(
    int, ffi.Pointer<ffi.Pointer<Utf8>>, ffi.Pointer<_NativeGame>);

/// Microtasks that wait for the engine to let them run. The virtual machine
/// runs its own queue only after a message, and callbacks from the engine are
/// not messages.
class MicrotaskQueue {
  final List<void Function()> _waiting = <void Function()>[];

  /// A zone specification that sends microtasks here.
  ZoneSpecification get zone => ZoneSpecification(
        scheduleMicrotask: (_, __, ___, void Function() task) =>
            _waiting.add(task),
      );

  /// Runs every microtask in order, and those that they schedule in turn.
  ///
  /// - [onError]: receives what a microtask throws; the others still run.
  void drain(void Function(Object error, StackTrace trace) onError) {
    for (int next = 0; next < _waiting.length; next++) {
      try {
        _waiting[next]();
      } catch (error, trace) {
        onError(error, trace);
      }
    }
    _waiting.clear();
  }
}

/// Runs a game that was compiled with `dart compile exe`, then ends the
/// process. Call this from a `main` that is not `async`.
///
/// `Bird` runs scripts in a virtual machine and calls their `appEntry` and
/// `appDeinit` by name. A compiled program starts the engine itself instead:
///
/// ```dart
/// void main(List<String> arguments) => runCompiledGame(
///   arguments, onEntry: appEntry, onDeinit: appDeinit);
/// ```
///
/// The engine's library must lie beside the program. If the working directory
/// has no `assets` but the program's folder does, the game runs in that folder.
///
/// - [arguments]: the command line, as for `Bird` but without the application.
/// - [onEntry]: builds the scene at the given address.
/// - [onDeinit]: cleans up after the last frame.
///
/// Throws [ArgumentError] when the engine's library cannot be loaded.
Never runCompiledGame(
  List<String> arguments, {
  required void Function(int sceneAddress) onEntry,
  void Function()? onDeinit,
}) {
  final Directory home = File(Platform.resolvedExecutable).parent;
  b.setNativeLibrary(ffi.DynamicLibrary.open('${home.path}/$_libraryName'));
  if (!Directory('assets').existsSync() &&
      Directory('${home.path}/assets').existsSync()) {
    Directory.current = home;
  }
  final MicrotaskQueue microtasks = MicrotaskQueue();
  final int exitCode = runZonedGuarded(
    () => _run(arguments, microtasks, onEntry, onDeinit ?? () {}),
    _report,
    zoneSpecification: microtasks.zone,
  )!;
  // Not a return: timers that the game left behind would keep the process.
  exit(exitCode);
}

String get _libraryName {
  if (Platform.isWindows) return 'Bird_core.dll';
  return Platform.isMacOS ? 'libBird_core.dylib' : 'libBird_core.so';
}

void _report(Object error, StackTrace trace) =>
    BirdLog.error('Dart', '$error\n$trace');

/// Runs [body], and logs what it throws: errors must not reach the engine.
void _guard(void Function() body) {
  try {
    body();
  } catch (error, trace) {
    _report(error, trace);
  }
}

int _run(List<String> arguments, MicrotaskQueue microtasks,
    void Function(int) onEntry, void Function() onDeinit) {
  final _RunDart run =
      b.nativeLib.lookupFunction<_RunNative, _RunDart>('bird_runCompiledGame');
  final enter = ffi.NativeCallable<ffi.Void Function(ffi.Int64)>.isolateLocal(
      (int scene) => _guard(() => onEntry(scene)));
  final leave = ffi.NativeCallable<ffi.Void Function()>.isolateLocal(
      () => _guard(onDeinit));
  final drain = ffi.NativeCallable<ffi.Void Function()>.isolateLocal(
      () => microtasks.drain(_report));
  try {
    return using((Arena arena) {
      final argv = arena<ffi.Pointer<Utf8>>(arguments.length + 1);
      for (int i = 0; i < arguments.length; i++) {
        argv[i] = arguments[i].toNativeUtf8(allocator: arena);
      }
      final game = arena<_NativeGame>();
      game.ref
        ..enter = enter.nativeFunction
        ..leave = leave.nativeFunction
        ..drainMicrotasks = drain.nativeFunction;
      return run(arguments.length, argv, game);
    });
  } finally {
    enter.close();
    leave.close();
    drain.close();
  }
}
