#include "DartScriptComponent.h"

#include <dart_api.h>

#include <algorithm>
#include <exception>
#include <map>
#include <stdexcept>

#include "../diagnostics/Logger.h"
#include "../events/EventPayload.h"
#include "../network/replication/Limits.h"
#include "../network/replication/NetworkIdentityComponent.h"
#include "../serialization/BuiltinComponents.h"
#include "../serialization/ComponentRegistry.h"
#include "../serialization/DartScriptRecord.h"
#include "DartIsolateScope.h"
#include "DartNetBridge.h"

namespace bird {

namespace {

BirdDartCreateScriptFn createScript = nullptr;
Dart_Isolate createScriptIsolate = nullptr;

/** Builds a live script for a deserialized one, or returns null. */
_own<Component> buildScript(const std::string& scriptClass, const std::string&,
							const std::map<std::string, SerializedValue>& properties) {
	EventPayload values;
	for (const auto& [name, value] : properties) {
		if (value.isBool()) {
			values.set(name, value.asBool());
		} else if (value.isInt()) {
			values.set(name, value.asInt());
		} else if (value.isDouble()) {
			values.set(name, value.asDouble());
		} else if (value.isString()) {
			values.set(name, value.asString());
		}
	}
	const DartIsolateScope scope(createScriptIsolate);
	void* component = createScript(scriptClass.c_str(), &values);
	if (component == nullptr) {
		BIRD_LOG_ERROR("DartScript", "Cannot create script '" + scriptClass +
										 "'. Was registerScript() called for it?");
	}
	return _own<Component>(static_cast<DartScriptComponent*>(component));
}

}  // namespace

DartScriptComponent::DartScriptComponent(
	BirdDartInitFn onInit, BirdDartProcessFn onProcess,
	BirdDartPhysicsProcessFn onPhysicsProcess, BirdDartDeinitFn onDeinit)
	: m_onInit(onInit),
	  m_onProcess(onProcess),
	  m_onPhysicsProcess(onPhysicsProcess),
	  m_onDeinit(onDeinit),
	  m_isolate(Dart_CurrentIsolate()) {}

void DartScriptComponent::disable(const std::string& reason) {
	if (m_disabled) return;
	m_disabled = true;
	m_disableReason = reason;
	BIRD_LOG_ERROR("DartScript",
				   "Disabling faulted DartScriptComponent: " +
					   (reason.empty() ? "unhandled script error" : reason));
}

void DartScriptComponent::init() {
	if (m_disabled || !m_onInit) return;
	try {
		DartIsolateScope guard(m_isolate);
		m_onInit(static_cast<void*>(world_object()));
	} catch (const std::exception& e) {
		disable(std::string("Exception in init(): ") + e.what());
	} catch (...) {
		disable("Unknown exception in init()");
	}
}

void DartScriptComponent::process(float delta) {
	if (m_disabled || !m_onProcess) return;
	try {
		DartIsolateScope guard(m_isolate);
		m_onProcess(static_cast<void*>(world_object()), delta);
	} catch (const std::exception& e) {
		disable(std::string("Exception in process(): ") + e.what());
	} catch (...) {
		disable("Unknown exception in process()");
	}
}

void DartScriptComponent::physicsProcess(float fixedDelta) {
	if (m_disabled || !m_onPhysicsProcess) return;
	try {
		DartIsolateScope guard(m_isolate);
		m_onPhysicsProcess(static_cast<void*>(world_object()), fixedDelta);
	} catch (const std::exception& e) {
		disable(std::string("Exception in physicsProcess(): ") + e.what());
	} catch (...) {
		disable("Unknown exception in physicsProcess()");
	}
}

void DartScriptComponent::deinit() {
	if (!m_onDeinit) return;
	// Always invoke m_onDeinit even if disabled so Dart closes its
	// NativeCallables cleanly; Dart's error boundary skips user deinit() if
	// already disabled and still releases native callback handles.
	try {
		DartIsolateScope guard(m_isolate);
		m_onDeinit(static_cast<void*>(world_object()));
	} catch (const std::exception& e) {
		disable(std::string("Exception in deinit(): ") + e.what());
	} catch (...) {
		disable("Unknown exception in deinit()");
	}
}

void DartScriptComponent::addNetField(const std::string& name, NetValueType type,
									  const NetValue& initial) {
	if (world_object() != nullptr) {
		throw std::logic_error("NetVar: declared after the script was attached");
	}
	if (type.wordBits().empty()) {
		throw std::invalid_argument("NetVar: text cannot be replicated; send a remote call");
	}
	std::vector<uint32_t> words(type.wordBits().size());
	type.encode(initial, words.data());
	const size_t index = m_netFields.size();
	auto codec = std::make_shared<NetFieldCodec>();
	codec->bits = type.wordBits();
	codec->capture = [index](const Component& component, uint32_t* out) {
		const auto& field = static_cast<const DartScriptComponent&>(component).m_netValues[index];
		std::copy(field.words.begin(), field.words.end(), out);
		return true;
	};
	codec->apply = [index](Component& component, const uint32_t* in) {
		return static_cast<DartScriptComponent&>(component).receiveNetField(index, in);
	};
	m_netFields.push_back({name, std::move(codec)});
	m_netValues.push_back({std::move(type), std::move(words)});
}

void DartScriptComponent::setNetField(size_t index, const NetValue& value) {
	if (WorldObject* host = world_object()) {
		const auto* identity = NetworkIdentityComponent::find(*host);
		if (identity != nullptr && !identity->hasAuthority()) {
			throw std::logic_error("NetVar: only the host may change '" +
								   m_netFields.at(index).name + "'");
		}
	}
	ScriptNetValue& field = m_netValues.at(index);
	field.type.encode(value, field.words.data());
}

bool DartScriptComponent::receiveNetField(size_t index, const uint32_t* words) {
	ScriptNetValue& field = m_netValues[index];
	NetValue value;
	if (!field.type.decode(words, value)) return false;
	std::copy(words, words + field.words.size(), field.words.begin());
	const DartNetCallbacks& dart = dartNetCallbacks();
	if (dart.field != nullptr && !m_disabled) {
		const DartIsolateScope scope(dart.isolate);
		const BirdNetValue received = toDartValue(value);
		dart.field(this, static_cast<int32_t>(index), &received);
	}
	return true;
}

void DartScriptComponent::setInputSchema(NetSchema schema) {
	for (const NetValueType& type : schema) {
		if (type.kind() == NetValueType::Kind::Text) {
			throw std::invalid_argument("NetworkScript: input cannot hold text");
		}
	}
	if (maxBits(schema) > NetInput::kMaxBytes * 8) {
		throw std::length_error("NetworkScript: input exceeds 32 bytes");
	}
	m_inputSchema = std::move(schema);
}

bool DartScriptComponent::_sample(BitWriter& writer) {
	const DartNetCallbacks& dart = dartNetCallbacks();
	if (dart.sample == nullptr) return false;
	std::vector<BirdNetValue> sampled(m_inputSchema.size());
	{
		const DartIsolateScope scope(dart.isolate);
		if (!dart.sample(this, sampled.data())) return false;
	}
	NetValues values;
	for (const BirdNetValue& value : sampled) values.push_back(fromDartValue(value));
	try {
		writeValues(writer, m_inputSchema, values);
	} catch (const std::invalid_argument& error) {
		disable(std::string("sampleInput() returned an invalid value: ") + error.what());
		return false;
	}
	return true;
}

bool DartScriptComponent::_apply(BitReader& reader, float fixedDelta) {
	const DartNetCallbacks& dart = dartNetCallbacks();
	NetValues values;
	if (!readValues(reader, m_inputSchema, values) || dart.simulate == nullptr) return false;
	for (const NetValue& value : values) {
		for (const double part : value.parts) {
			if (!limits::within(part, limits::kInput)) return false;
		}
	}
	std::vector<BirdNetValue> input;
	for (const NetValue& value : values) input.push_back(toDartValue(value));
	const DartIsolateScope scope(dart.isolate);
	return dart.simulate(this, input.data(), fixedDelta);
}

DartAppScript::DartAppScript(DartRuntime* runtime) : m_runtime(runtime) {}

void DartAppScript::init() {
	if (!m_runtime) return;
	m_runtime->invokeTopLevelPtr("appEntry", static_cast<void*>(object()),
								 /*optional=*/false);
}

void DartAppScript::process(float) {
	if (m_runtime) m_runtime->pumpMessages();
}

void DartAppScript::deinit() {
	if (!m_runtime) return;
	m_runtime->invokeTopLevelVoid("appDeinit", /*optional=*/true);
}

}  // namespace bird

extern "C" {

BIRD_DART_C_API void bird_DartScript_setFactory(BirdDartCreateScriptFn create) {
	bird::createScript = create;
	bird::createScriptIsolate = create == nullptr ? nullptr : Dart_CurrentIsolate();
	bird::DartScriptRecord::setScriptFactory(create == nullptr ? nullptr : &bird::buildScript);
}

BIRD_DART_C_API void* bird_WorldObject_findComponent(void* object, const char* typeName) {
	if (object == nullptr || typeName == nullptr) return nullptr;
	bird::registerBuiltinComponents();
	const auto& registry = bird::ComponentRegistry::instance();
	for (const auto& component : static_cast<bird::WorldObject*>(object)->getComponents()) {
		const auto* descriptor = registry.findForComponent(*component);
		if (descriptor != nullptr && descriptor->typeName == typeName) return component.get();
	}
	return nullptr;
}

BIRD_DART_C_API void* bird_DartScriptComponent_new(
	BirdDartInitFn onInit, BirdDartProcessFn onProcess,
	BirdDartPhysicsProcessFn onPhysicsProcess, BirdDartDeinitFn onDeinit) {
	return new bird::DartScriptComponent(onInit, onProcess, onPhysicsProcess,
										 onDeinit);
}

BIRD_DART_C_API void bird_DartScriptComponent_setMetadata(
	void* component, const char* scriptClass, const char* scriptPath) {
	if (!component) return;
	auto* comp = static_cast<bird::DartScriptComponent*>(component);
	if (scriptClass) comp->setScriptClass(scriptClass);
	if (scriptPath) comp->setScriptPath(scriptPath);
}

BIRD_DART_C_API void bird_DartScriptComponent_setPropertyBool(
	void* component, const char* name, bool value) {
	if (!component || !name) return;
	static_cast<bird::DartScriptComponent*>(component)->setProperty(
		name, bird::SerializedValue(value));
}

BIRD_DART_C_API void bird_DartScriptComponent_setPropertyInt(
	void* component, const char* name, int64_t value) {
	if (!component || !name) return;
	static_cast<bird::DartScriptComponent*>(component)->setProperty(
		name, bird::SerializedValue(value));
}

BIRD_DART_C_API void bird_DartScriptComponent_setPropertyDouble(
	void* component, const char* name, double value) {
	if (!component || !name) return;
	static_cast<bird::DartScriptComponent*>(component)->setProperty(
		name, bird::SerializedValue(value));
}

BIRD_DART_C_API void bird_DartScriptComponent_setPropertyString(
	void* component, const char* name, const char* value) {
	if (!component || !name) return;
	static_cast<bird::DartScriptComponent*>(component)->setProperty(
		name, bird::SerializedValue(value ? std::string(value) : std::string()));
}

BIRD_DART_C_API void bird_DartScriptComponent_disable(void* componentPtr,
													  const char* reason) {
	if (!componentPtr) return;
	auto* comp = static_cast<bird::DartScriptComponent*>(componentPtr);
	comp->disable(reason ? std::string(reason) : std::string());
}

}  // extern "C"
