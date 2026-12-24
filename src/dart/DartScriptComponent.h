#ifndef BIRD_DART_SCRIPT_COMPONENT_H
#define BIRD_DART_SCRIPT_COMPONENT_H

#include <string>
#include <unordered_map>
#include <vector>

#include "../network/replication/NetField.h"
#include "../network/replication/NetworkInputComponent.h"
#include "../network/wire/NetValue.h"
#include "../scene/Scene.h"
#include "../scene/components/ProcessScript.h"
#include "../scene/components/Script.h"
#include "../serialization/SerializedValue.h"
#include "DartRuntime.h"

#if defined(_WIN32) || defined(_MSC_VER)
#define BIRD_DART_C_API __declspec(dllexport)
#else
#define BIRD_DART_C_API __attribute__((visibility("default")))
#endif

extern "C" {
typedef void (*BirdDartInitFn)(void* hostWorldObject);
typedef void (*BirdDartProcessFn)(void* hostWorldObject, float delta);
typedef void (*BirdDartPhysicsProcessFn)(void* hostWorldObject,
										 float fixedDelta);
typedef void (*BirdDartDeinitFn)(void* hostWorldObject);

/**
 * Creates a DartScriptComponent backed by Dart NativeCallable callbacks.
 * Ownership transfers to C++ when attached via WorldObject::addComponent.
 */
BIRD_DART_C_API void* bird_DartScriptComponent_new(
	BirdDartInitFn onInit, BirdDartProcessFn onProcess,
	BirdDartPhysicsProcessFn onPhysicsProcess, BirdDartDeinitFn onDeinit);

/**
 * Creates the script component of a registered class while a prefab or scene
 * loads. `properties` is a borrowed bird::EventPayload. Ownership of the result
 * passes to the caller; null when the class is unknown or its constructor threw.
 */
typedef void* (*BirdDartCreateScriptFn)(const char* scriptClass, const void* properties);

/** Lets saved scripts come alive when a prefab or scene loads. Null clears. */
BIRD_DART_C_API void bird_DartScript_setFactory(BirdDartCreateScriptFn create);

/**
 * Finds a component by the name it is serialized under, which for engine
 * components is the class name. Borrowed; null when absent.
 */
BIRD_DART_C_API void* bird_WorldObject_findComponent(void* object, const char* typeName);

/**
 * Sets the Dart script class name and source path on a DartScriptComponent
 * for scene/prefab serialization.
 */
BIRD_DART_C_API void bird_DartScriptComponent_setMetadata(
	void* component, const char* scriptClass, const char* scriptPath);

/** Sets a string/double/int/bool exposed property on a DartScriptComponent. */
BIRD_DART_C_API void bird_DartScriptComponent_setPropertyBool(
	void* component, const char* name, bool value);
BIRD_DART_C_API void bird_DartScriptComponent_setPropertyInt(
	void* component, const char* name, int64_t value);
BIRD_DART_C_API void bird_DartScriptComponent_setPropertyDouble(
	void* component, const char* name, double value);
BIRD_DART_C_API void bird_DartScriptComponent_setPropertyString(
	void* component, const char* name, const char* value);

/**
 * Disables a single DartScriptComponent after an unhandled Dart exception so
 * subsequent lifecycle callbacks are skipped without crashing the engine.
 *
 * @param componentPtr Pointer previously returned by `bird_DartScriptComponent_new`.
 * @param reason       Optional UTF-8 error summary (may be null).
 */
BIRD_DART_C_API void bird_DartScriptComponent_disable(void* componentPtr,
													  const char* reason);
}

namespace bird {

/**
 * ProcessScriptComponent bridge that dispatches init(), process(delta),
 * physicsProcess(fixedDelta), and deinit() directly into Dart NativeCallable
 * callbacks on the main isolate. Also carries the replicated values and the
 * player input that a Dart NetworkScript declares.
 */
class DartScriptComponent : public ProcessScriptComponent,
							public ReplicatedFieldSource,
							public NetworkInputSource {
   public:
	DartScriptComponent(BirdDartInitFn onInit, BirdDartProcessFn onProcess,
						BirdDartPhysicsProcessFn onPhysicsProcess,
						BirdDartDeinitFn onDeinit);
	~DartScriptComponent() override = default;

	void init() override;
	void process(float delta) override;
	void physicsProcess(float fixedDelta) override;
	void deinit() override;

	/** Returns the Dart class name associated with this script component. */
	const std::string& getScriptClass() const { return m_scriptClass; }

	/** Sets the Dart class name for scene/prefab serialization. */
	void setScriptClass(std::string scriptClass) {
		m_scriptClass = std::move(scriptClass);
	}

	/** Returns the optional Dart source/package path for this script. */
	const std::string& getScriptPath() const { return m_scriptPath; }

	/** Sets the optional Dart source/package path for serialization. */
	void setScriptPath(std::string scriptPath) {
		m_scriptPath = std::move(scriptPath);
	}

	/** Sets or updates an exposed serializable property on this script. */
	void setProperty(const std::string& name, SerializedValue value) {
		m_properties[name] = std::move(value);
	}

	/** Returns the map of exposed serializable properties. */
	const std::unordered_map<std::string, SerializedValue>& getProperties() const {
		return m_properties;
	}

	std::unordered_map<std::string, SerializedValue>& getProperties() {
		return m_properties;
	}

	/**
	 * Marks this script component as faulted/disabled so no further `init`,
	 * `process`, or `physicsProcess` callbacks are dispatched to Dart.
	 *
	 * @param reason Human-readable explanation of the fault.
	 */
	void disable(const std::string& reason);

	/** Returns true if this script component was disabled after an error. */
	bool isDisabled() const { return m_disabled; }

	/** Returns the fault reason recorded when `disable()` was called. */
	const std::string& disableReason() const { return m_disableReason; }

	/**
	 * Declares a value that clients receive from the host.
	 * @throws std::logic_error once the script is attached.
	 * @throws std::invalid_argument for text, or an initial value outside its type.
	 */
	void addNetField(const std::string& name, NetValueType type, const NetValue& initial);
	/**
	 * Changes a declared value.
	 * @throws std::logic_error on a machine without authority over the object.
	 * @throws std::invalid_argument for a value outside its type.
	 * @throws std::out_of_range for an unknown index.
	 */
	void setNetField(size_t index, const NetValue& value);
	/**
	 * Declares the player input that steers the object.
	 * @throws std::invalid_argument when it holds text.
	 * @throws std::length_error when it may exceed NetInput::kMaxBytes.
	 */
	void setInputSchema(NetSchema schema);

	const std::vector<ReplicatedField>& _replicatedFields() const override {
		return m_netFields;
	}
	bool _takesInput() const override { return !m_disabled && !m_inputSchema.empty(); }
	bool _sample(BitWriter& writer) override;
	bool _apply(BitReader& reader, float fixedDelta) override;

   private:
	struct ScriptNetValue {
		NetValueType type;
		std::vector<uint32_t> words;
	};

	/** Takes a value from the host. @return False when it is malformed. */
	bool receiveNetField(size_t index, const uint32_t* words);

	BirdDartInitFn m_onInit;
	BirdDartProcessFn m_onProcess;
	BirdDartPhysicsProcessFn m_onPhysicsProcess;
	BirdDartDeinitFn m_onDeinit;
	Dart_Isolate m_isolate;
	std::string m_scriptClass;
	std::string m_scriptPath;
	std::unordered_map<std::string, SerializedValue> m_properties;
	bool m_disabled = false;
	std::string m_disableReason;
	std::vector<ReplicatedField> m_netFields;
	std::vector<ScriptNetValue> m_netValues;  // parallel to m_netFields
	NetSchema m_inputSchema;
};

/**
 * Entrypoint Script<Scene> used by `Bird <script.dart>` to boot a Dart
 * application inside Application::init().
 */
class DartAppScript : public ProcessScript<Scene> {
   public:
	explicit DartAppScript(DartRuntime* runtime);
	~DartAppScript() override = default;

	void init() override;
	void deinit() override;
	void process(float delta) override;

   private:
	DartRuntime* m_runtime;
};

}  // namespace bird

#endif	// BIRD_DART_SCRIPT_COMPONENT_H
