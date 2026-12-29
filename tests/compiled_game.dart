import 'dart:async';
import 'dart:io';

import 'package:bird_engine/bird_engine.dart';

/// Run by DartCompiledGameTest: a game without a window that prints what
/// happens and then quits by itself.
void main(List<String> arguments) =>
    runCompiledGame(arguments, onEntry: _enter, onDeinit: _leave);

/// Left running on purpose: it must not keep the process alive.
Timer? _forever;

void _enter(int sceneAddress) {
  print('enter ${sceneFromAddress(sceneAddress).getChildren().length}');
  _forever = Timer.periodic(const Duration(hours: 1), (_) {});
  scheduleMicrotask(() {
    print('first microtask');
    scheduleMicrotask(() => print('nested microtask'));
  });
  scheduleMicrotask(() => print('second microtask'));
  scheduleMicrotask(() => throw StateError('failed microtask'));
  unawaited(_work());
  throw StateError('failed entry');
}

Future<void> _work() async {
  await Future<void>.delayed(const Duration(milliseconds: 20));
  print('timer');
  final int bytes = await File(Platform.resolvedExecutable).length();
  print('file ${bytes > 0}');
  application!.requestQuit();
  throw StateError('failed future');
}

void _leave() => print('leave ${_forever!.isActive}');
