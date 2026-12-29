# Dart Scripting & Automatic FFI Binding Generator

Bird Engine embeds the **Dart VM** directly inside the single `Bird` executable and automatically generates a complete, documented Dart API from the engine's C++ headers at build time.

---

## Architecture Overview

```mermaid
flowchart TD
    HDR["Curated C++ Headers<br/>(BIRD_SCRIPT_HEADERS)"] --> GEN["DartApiGenerator<br/>(libclang AST + Doxygen parser)"]
    GEN --> T1["Tier 1: extern 'C' Wrapper<br/>build/generated/dart_c/c_wrapper.{h,cpp}"]
    GEN --> T2["Tier 2: Low-Level dart:ffi<br/>dart/bird_engine/lib/src/generated/bindings.dart"]
    GEN --> T3["Tier 3: High-Level Dart API + Dartdoc<br/>dart/bird_engine/lib/src/generated/*.dart"]

    T1 --> CORE["Bird_core / Bird Executable<br/>(-Wl,--export-dynamic)"]
    DLL["libdart_dll (Dart 3.8.2 VM)<br/>fuzzybinary/dart_shared_library"] --> CORE
    RT["DartRuntime + DartScriptComponent<br/>(src/dart/)"] --> CORE

    GAME["User Dart Script<br/>(e.g. test/main.dart)"] --> T3
    T3 --> T2
    T2 -- "In-process FFI<br/>DynamicLibrary.process()" --> CORE
    CORE -- "init / process / physicsProcess / deinit" --> GAME
```

### Three-Tier Code Generation
1. **Tier 1 (`c_wrapper.h`, `c_wrapper.cpp`)**: Flat `extern "C"` functions with `BIRD_C_API` export visibility and POD mirrors (`BVec2`, `BVec3`, `BVec4`, `BQuat`, `BMat3`, `BMat4`, `BInt32List`, `BPtrList`, `BStrList`). Compiled directly into `Bird_core` — no separate wrapper shared library is created.
2. **Tier 2 (`bindings.dart`)**: Low-level `dart:ffi` struct definitions and lazy `lookupFunction` bindings. Resolves symbols in-process via `ffi.DynamicLibrary.process()` when running inside the `Bird` executable, with automatic fallback to `DynamicLibrary.open('libBird_core.{so,dylib,dll}')` for standalone Dart hosts.
3. **Tier 3 (`<class>.dart`, `math.dart`, `enums.dart`, `functions.dart`, `globals.dart`, `input_constants.dart`, `shared_refs.dart`, `native_object.dart`)**: Idiomatic Dart classes mirroring the C++ class hierarchy (`extends`, `@override`), operators, static constants, singletons, and full Dartdoc comments converted from C++ Doxygen comments.

---

## Supported C++ Constructs & Type Mapping

| C++ Type / Feature | `extern "C"` ABI | Dart API Type | Notes |
|---|---|---|---|
| `bool`, `int32_t`, `uint32_t`, `int64_t`, `uint64_t`, `size_t`, `float`, `double` (and `const T&`) | Primitive C type | `bool`, `int`, `double` | `const T&` primitives (e.g. `const float&`) are passed by value. |
| `std::string`, `const std::string&`, `const char*` | `const char*` (param), `char*` (return) | `String` | Returned `std::string` values are duplicated and freed immediately via `bird_string_free`. |
| `Vector2/3/4`, `Quaternion` | `BVec2/3/4`, `BQuat` by value | `Vector2/3/4`, `Quaternion` | Full math operators (`+`, `-`, `*`, `/`, `dot`, `cross`, `conjugate`, `rotate`). |
| `Matrix3`, `Matrix4` | `const BMat*` (param), `BMat* out_result` (return) | `Matrix3`, `Matrix4` | Large matrices use out-pointers to avoid ABI struct-return issues. |
| `enum` / `enum class` | `int32_t` | Dart `enum` with `.value` & `fromValue()` | Preserves explicit enumerator values and docs. |
| `T*`, `T&`, `const T&`, `T` (exported class) | `void*` | `T?` (for `T*`), `T` (for `T&`/`T`) | Raw pointer params and returns are nullable (`T?`). |
| `_own<T>` (`std::unique_ptr<T>`) param | `void*` | `T` | Dart calls `releaseOwnership()` before transferring pointer to C++. |
| `_ref<T>` (`std::shared_ptr<T>`) | `void*` (`std::shared_ptr<T>*`) | `<T>Ref` (`BirdNativeObject`) | Heap-allocated shared pointer handle freed by `NativeFinalizer`. |
| `std::optional<T>` return | `void*` (`nullptr` when empty) | `T?` (`owned: true`) | Used for queries like `PhysicsWorld.raycast()` and `shapeCast()`. |
| `std::vector<int>` / `std::vector<std::string>` | `BInt32List` / `BStrList` | `List<int>` / `List<String>` | Freed immediately after copying to Dart `List`. |
| `std::vector<float>` / `std::vector<uint32_t>` (params only) | `(const float*, int32_t)` / `(const uint32_t*, int32_t)` | `List<double>` / `List<int>` | Bulk-copied into an arena buffer per call; `Float32List` / `Uint32List` arguments copy as one block. A `= {}` default becomes an optional `const []`. |
| `std::vector<T*>` / `std::vector<_own<T>>` / `std::vector<T>` / `std::vector<_ref<T>>` | `BPtrList` (return), `(void* const*, int32_t)` (param) | `List<T>` / `List<TRef>` | Preserves ownership semantics per element kind. |
| `std::function<void(Args...)>` | `void*` (function pointer) | `void Function(Args...)` | Backed by `NativeCallable.isolateLocal` + `BirdScopedDartIsolate` in C++. |
| Public fields & `static constexpr` | `*_get_<field>` / `*_set_<field>` | `get` / `set` properties | `const` / `constexpr` fields emit read-only getters (e.g. `UIAlignment.TopLeft`). |
| Global `extern BIRD_API` singletons | `bird_global_<NAME>()` | Top-level getters (`input`, `resourceManager`, `application`) | Borrowed handles (`owned: false`). |
| `#define KEY_*` / `MOUSE_BUTTON_*` / `CURSOR_*` / `ACTION_*` | — | `const int` in `input_constants.dart` | Extracted directly from `Input.h`. |

---

## Documentation Extraction (Doxygen → Dartdoc)

`DartApiGenerator` reads raw comments via `clang_Cursor_getRawCommentText` on every exported class, struct, enum, enumerator, method, constructor, field, free function, and singleton:
- Strips `/** ... */`, `*`, and `///` comment framing while preserving paragraphs.
- Converts `@param name desc` → `/// - [name]: desc`.
- Converts `@return desc` → `/// Returns desc`.
- Converts `@throws Type desc` → `/// Throws \`Type\` desc`.
- Emits comments into both `c_wrapper.h` and every generated `.dart` file so Dart IDEs show full inline API docs.

---

## Exposing New C++ Headers or Excluding Internals

### Adding a Header to the Dart API
Add the header path to `BIRD_SCRIPT_HEADERS` in [`src/dart/CMakeLists.txt`](../../src/dart/CMakeLists.txt):
```cmake
set(BIRD_SCRIPT_HEADERS
    ...
    ${CMAKE_SOURCE_DIR}/src/path/to/MyNewSystem.h
)
```
On the next `cmake --build build`, CMake automatically re-runs `DartApiGenerator`, recompiles `c_wrapper.cpp` into `Bird_core`, and regenerates `dart/bird_engine/lib/src/generated/`.

### Excluding Internal C++ Symbols (`BIRD_NO_EXPORT`)
Include `util/Constants.h` and annotate any internal class, method, or field with `BIRD_NO_EXPORT`:
```cpp
#include "util/Constants.h"

class MySystem {
   public:
    void publicScriptMethod();
    BIRD_NO_EXPORT void internalOnlyMethod();
};
```
During normal C++ compilation, `BIRD_NO_EXPORT` expands to nothing. When `DartApiGenerator` parses headers, it defines `-DBIRD_CODEGEN`, which expands `BIRD_NO_EXPORT` to `__attribute__((annotate("bird_no_export")))` so the generator skips it cleanly.

> [!NOTE]
> C++ methods starting with `_` (such as internal framework hooks `Component::_init()` and `_deinit()`) and C++ operators (`operator==`, etc.) are automatically skipped.

---

## C++ Exceptions Across the FFI Boundary

An exception must never unwind through an `extern "C"` frame into the Dart VM, because doing so terminates the process. Every generated method, constructor and free-function wrapper therefore runs its body inside `try { ... } catch (...)`:

1. **C++ side:** the catch records the demangled exception type and `what()` text, sets a pending-error flag, and returns a zero value (`nullptr`, `0`, `{}`).
2. **Dart side:** each binding in `bindings.dart` reads the flag right after the native call. The read is a single memory load through a pointer cached from `bird_error_pending_flag()`, so the success path adds no extra FFI call. When the flag is set, the binding reads the error, clears it and throws `BirdNativeException(type, message)`.

```dart
try {
  createMeshFromArrays(positions, Uint32List.fromList([0, 1, 99]), material);
} on BirdNativeException catch (e) {
  print(e.type);     // std::invalid_argument
  print(e.message);  // createMeshFromArrays: indices[2] = 99 exceeds vertex count 4
}
```

An uncaught `BirdNativeException` inside a `BirdScript` lifecycle method is handled like any other script error: it is logged, and that script is disabled while the engine keeps running.

> [!NOTE]
> Field getters and setters, shared-ref helpers and destructors are not wrapped; they do not throw. The flag is reached through its address rather than an exported variable, because with `-Bsymbolic` copy relocation an executable would read its own duplicate. Error state is process-global, which assumes engine calls come from one isolate thread, as they do today.

Handwritten wrappers share this mechanism: call `bird_record_current_error()` in the `catch (...)` block and `checkNativeError()` after the call in Dart.

---

## Memory & Ownership Across C++ and Dart

All generated proxy classes inherit from `BirdNativeObject`:
- **Dart-owned (`owned: true`)**: Returned by Dart constructors (`Scene()`, `WorldObject()`, `UIButton('Save')`) and by-value C++ returns. Attaches a `ffi.NativeFinalizer` so Dart GC frees the C++ object if `dispose()` isn't called manually. The collector finalizes on threads of its own, which have no graphics context, so the generated deleters hand such objects to the script thread (`src/dart/ScriptThread.h`); `DartHost::pumpMessages()` destroys them at the next frame.
- **Borrowed (`owned: false`)**: Returned by C++ raw pointers/references (`getParent()`, `getUIManager()`, `getWorldEnvironment()`, `sceneFromAddress()`). Never attaches a finalizer, preventing double-frees of engine-owned memory.
- **Ownership transfer (`_own<T>`)**: Calling `scene.addChild(entity)`, `entity.addComponent(comp)`, or `parent.addChild(widget)` automatically calls `releaseOwnership()` (detaching Dart's `NativeFinalizer`) before handing the raw pointer to C++'s `std::unique_ptr`.
- **Callbacks**: `std::function` Dart closures are retained via `registerNativeCallback(...)` and should be released on shutdown via `clearNativeCallbacks()` in `appDeinit()`.

---

## Embedded Dart VM Runtime (`src/dart/`)

- **`libdart_dll`**: Provided by [`fuzzybinary/dart_shared_library`](https://github.com/fuzzybinary/dart_shared_library) (v0.2.0, Dart **3.8.2**), fetched automatically by `libs/CMakeLists.txt` (`DART_SHARED_LIB`).
- **`DartRuntime`**: Initializes the embedded VM (`DartDll_Initialize`), auto-discovers `.dart_tool/package_config.json` by walking upward from the script path, loads `.dart` source files or `.dill` kernel snapshots (`DartDll_LoadScript`), and invokes `@pragma('vm:entry-point')` functions.
- **`DartScriptComponent`**: Subclasses `ProcessScriptComponent` and bridges `init()`, `process(delta)`, `physicsProcess(fixedDelta)`, and `deinit()` directly into Dart `NativeCallable.isolateLocal` callbacks, automatically entering/exiting the Dart isolate when called from C++'s main loop.
- **`registerScript` / `definePrefab`**: Let prefabs and saved scenes create live Dart scripts by class name. `scriptOf<T>(object)` and `object.findComponent(X.fromHandle)` find the scripts and components of such objects.
- **`DartNetBridge`**: Multiplayer for scripts (`Net`, `NetworkScript`, `NetVar`); see [Networking](networking.md).
- **`DartAppScript`**: Lets the game build its scene during `Application::init()`, pumps its messages every frame, and lets it clean up during teardown. It reaches the game through a `DartHost`.
- **`DartHost`**: Where the game's code runs. `DartRuntime` serves `./build/Bird game.dart` (or `.dill`) and calls `appEntry(int sceneAddr)` and `appDeinit()` by name; `DartCompiledHost` serves compiled games.

### Compiled games

`Bird` runs scripts in a virtual machine that compiles them while the game runs, which hot reload needs. `libdart_dll` cannot load code compiled ahead of time, so a released game turns the arrangement around: `dart compile exe` makes a program that contains Dart's runtime, and that program loads `libBird_core` and starts the engine.

```mermaid
sequenceDiagram
    participant P as Compiled program
    participant E as libBird_core
    P->>E: bird_runCompiledGame(arguments, functions)
    E->>P: enter(scene)
    loop Every frame
        E->>P: messages, microtasks, scripts
    end
    E->>P: leave()
    E-->>P: exit code
```

- The program exports the same `Dart_*` functions as `libdart_dll`, and the dynamic linker prefers the program's. The library must still be present, because `libBird_core` names it.
- The isolate stays current for the whole call, so `DartIsolateScope` has nothing to enter. The engine handles the isolate's messages itself; Dart's own loop is blocked meanwhile.
- The engine runs on a thread of Dart's with a stack of 1 MB. Keep large arrays off the stack. On macOS it runs on the main thread instead.
- macOS allows windows on the main thread only, where Dart merely waits for the program to end. `runOnMainThread()` (`src/dart/MainThread.h`) takes the thread out of that wait for good and moves the isolate to it. It refuses to start when the thread is not waiting as expected, which a new version of Dart could bring about.
- The linker of macOS binds each function to one library. `src/dart/libdart_dll.tbd` therefore names only the functions that `libdart_dll` adds to Dart's; the others are looked up when the program starts. `src/dart/ExceptionTypes.cpp` keeps that library's copy of the C++ runtime from replacing the types of exceptions.
- Tested on Linux and on macOS with Apple silicon.

---

## Troubleshooting

- **`dart_shared_library (dart_dll.h) was not found`**:
  Run the dependency build first:
  ```bash
  cmake -S libs -B libs && cmake --build libs --target DART_SHARED_LIB
  ```
- **`libclang` / `LLVM` not found during CMake configure**:
  Install LLVM/Clang development headers on your host (e.g. `sudo apt-get install libclang-dev llvm-dev` on Ubuntu/Debian, `sudo pacman -S clang llvm` on Arch, or `brew install llvm` on macOS).
- **`To invoke '...::appEntry' from native code, it must be annotated`**:
  Every top-level Dart function invoked from C++ (`appEntry`, `appDeinit`) must have `@pragma('vm:entry-point')` directly above it.
- **`Couldn't initialize GLEW!` under Sway / Wayland**:
  Run with `env -u WAYLAND_DISPLAY ./build/Bird test/main.dart` so GLFW uses XWayland/GLX.
