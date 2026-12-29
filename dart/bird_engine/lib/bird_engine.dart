/// Bird Engine Dart scripting API.
///
/// Auto-generated FFI bindings and high-level proxy classes mirroring the C++
/// Bird Engine API, plus base script classes for gameplay logic.
library bird_engine;

export 'src/generated/generated.dart';
export 'src/bird_diagnostics.dart';
export 'src/bird_script.dart';
export 'src/compiled_game.dart' hide MicrotaskQueue;
export 'src/events.dart';
export 'src/identity_provider.dart';
export 'src/net.dart'
    hide NetScriptPort, netScriptPorts, registerNetCallbacks;
export 'src/net_types.dart'
    hide
        NativeNetType,
        NativeNetValue,
        describeNetTypes,
        loadNetValues,
        storeNetValues;
export 'src/server_listing.dart';
