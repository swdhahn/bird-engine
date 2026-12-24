#include "DartNetBridge.h"

#include <dart_api.h>

#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../Application.h"
#include "../network/NetworkSystem.h"
#include "../network/replication/NetworkIdentityComponent.h"
#include "../scene/Scene.h"
#include "../scene/WorldObject.h"
#include "DartIdentityProvider.h"
#include "DartIsolateScope.h"
#include "DartScriptComponent.h"
#include "c_wrapper.h"

namespace {

using namespace bird;

DartNetCallbacks callbacks;
NetworkSystem* chosenNetwork = nullptr;
/** Arguments of every call declared by Dart, by name. */
std::map<std::string, std::shared_ptr<const NetSchema>> callSchemas;

Application& application() {
	if (APPLICATION == nullptr) throw std::logic_error("Net: no application is running");
	return *APPLICATION;
}
NetSession& session() {
	return chosenNetwork != nullptr ? chosenNetwork->session() : application().getNetSession();
}
NetworkSystem& network() {
	return chosenNetwork != nullptr ? *chosenNetwork : application().getNetworkSystem();
}
const ServerBrowser& searched() {
	const ServerBrowser* browser = network().browser();
	if (browser == nullptr) throw std::logic_error("Net: no search has begun");
	return *browser;
}
ReplicationSystem& replication() {
	return chosenNetwork != nullptr ? chosenNetwork->replication() : application().getReplication();
}
RemoteCalls& remoteCalls() {
	return chosenNetwork != nullptr ? chosenNetwork->calls() : application().getRemoteCalls();
}

LevelSystem& levels() {
	return chosenNetwork != nullptr ? chosenNetwork->levels() : application().getLevels();
}

/** Runs `body`, and turns an exception into a recorded error: none may cross Dart. */
template <typename Body>
auto guarded(Body body) -> decltype(body()) {
	try {
		return body();
	} catch (...) {
		bird_record_current_error();
	}
	return decltype(body())();
}

std::string textOf(const char* text) {
	return text == nullptr ? std::string() : std::string(text);
}

std::vector<std::string> linesOf(const std::string& text) {
	std::vector<std::string> lines;
	std::istringstream stream(text);
	for (std::string line; std::getline(stream, line);) lines.push_back(line);
	return lines;
}

uint16_t checkedUint16(int32_t value, const char* what) {
	if (value < 1 || value > std::numeric_limits<uint16_t>::max()) {
		throw std::invalid_argument(std::string("Net: ") + what + " must lie within 1..65535");
	}
	return static_cast<uint16_t>(value);
}

WorldObject& objectOf(void* object) {
	if (object == nullptr) throw std::invalid_argument("Net: null object");
	return *static_cast<WorldObject*>(object);
}

DartScriptComponent& scriptOf(void* component) {
	if (component == nullptr) throw std::invalid_argument("Net: null script component");
	return *static_cast<DartScriptComponent*>(component);
}

NetValueType typeOf(const BirdNetType& type) {
	std::optional<NetQuant> quant;
	if (type.precision != 0.0f) quant = NetQuant{type.low, type.high, type.precision};
	switch (static_cast<NetValueType::Kind>(type.kind)) {
		case NetValueType::Kind::Bool:
			return NetValueType::boolean();
		case NetValueType::Kind::Int:
			return NetValueType::integer(type.minimum, type.maximum);
		case NetValueType::Kind::Float:
			return NetValueType::number(quant);
		case NetValueType::Kind::Vector3:
			return NetValueType::vector3(quant);
		case NetValueType::Kind::Rotation:
			return NetValueType::rotation();
		case NetValueType::Kind::Text:
			return NetValueType::text(type.maximum < 0 ? 0 : static_cast<size_t>(type.maximum));
	}
	throw std::invalid_argument("Net: unknown value type");
}

NetSchema schemaOf(const BirdNetType* types, int32_t count) {
	NetSchema schema;
	for (int32_t index = 0; index < count; index++) schema.push_back(typeOf(types[index]));
	return schema;
}

/** Arguments of a call whose types Dart declared. */
struct ScriptArguments {
	std::shared_ptr<const NetSchema> schema;
	NetValues values;

	void write(BitWriter& writer) const {
		writeValues(writer, *schema, values);
	}
	bool read(BitReader& reader) {
		return readValues(reader, *schema, values);
	}
};

void runCall(int32_t callIndex, const RemoteCall& call, const NetValues& values) {
	if (callbacks.call == nullptr) return;	// the isolate has ended
	std::vector<BirdNetValue> arguments;
	arguments.reserve(values.size());
	for (const NetValue& value : values) arguments.push_back(toDartValue(value));
	const DartIsolateScope scope(callbacks.isolate);
	const bool completed = callbacks.call(callIndex, call.caller, call.object, arguments.data());
	// Dart has logged the error. Only a call from a client has someone to hold to account.
	if (!completed && call.caller != kHostPeerId && session().role() == NetRole::Host) {
		throw std::runtime_error("the Dart handler threw");
	}
}

void buildLevel(int32_t levelIndex, Scene& scene) {
	if (callbacks.level == nullptr) return;	 // the isolate has ended
	const DartIsolateScope scope(callbacks.isolate);
	if (!callbacks.level(levelIndex, &scene)) throw std::runtime_error("the Dart builder threw");
}

}  // namespace

namespace bird {

const DartNetCallbacks& dartNetCallbacks() {
	return callbacks;
}

void resetDartNetCallbacks() {
	callbacks = {};
	callSchemas.clear();
	DartIdentityProvider::abandonAll();
}

BirdNetValue toDartValue(const NetValue& value) {
	return {value.integer, {value.parts[0], value.parts[1], value.parts[2], value.parts[3]},
			value.text.c_str()};
}

NetValue fromDartValue(const BirdNetValue& value) {
	return {value.integer, {value.parts[0], value.parts[1], value.parts[2], value.parts[3]},
			textOf(value.text)};
}

void _setDartNetwork(NetworkSystem* system) {
	chosenNetwork = system;
}

}  // namespace bird

extern "C" {

void bird_net_register_callbacks(BirdDartNetCallFn onCall, BirdDartNetFieldFn onField,
		BirdDartNetSampleFn onSample, BirdDartNetSimulateFn onSimulate,
		BirdDartNetLevelFn onLevel, BirdDartNetIdentityFn onIdentity) {
	callbacks = {Dart_CurrentIsolate(), onCall, onField, onSample, onSimulate, onLevel, onIdentity};
}

void bird_net_host(const char* name, const char* playerName, const char* bindAddress, int32_t port,
		int32_t maxPlayers, float tickRate, const char* scene, const char* password,
		const char* gameId, const char* identityFile, float viewDistance, float maxRewind,
		const char* identityProviders, bool allowGuests, const char* banFile, bool whitelist,
		const char* whitelistFile, float reconnectSeconds, bool publicListing,
		const char* directory) {
	guarded([&] {
		ServerSettings settings;
		settings.name = textOf(name);
		settings.bindAddress = textOf(bindAddress);
		settings.port = checkedUint16(port, "the port");
		settings.maxPlayers = checkedUint16(maxPlayers, "maxPlayers");
		settings.tickRate = tickRate;
		settings.scene = textOf(scene);
		settings.gameId = textOf(gameId);
		settings.identityFile = textOf(identityFile);
		settings.viewDistance = viewDistance;
		settings.maxRewind = maxRewind;
		settings.identityProviders = linesOf(textOf(identityProviders));
		settings.allowGuests = allowGuests;
		settings.banFile = textOf(banFile);
		settings.whitelist = whitelist;
		settings.whitelistFile = textOf(whitelistFile);
		settings.reconnectSeconds = reconnectSeconds;
		settings.publicListing = publicListing;
		settings.directory = textOf(directory);
		const SecretString secret(password);
		settings.setPassword(secret.text());
		session().host(settings, textOf(playerName));
	});
}

void bird_net_join(const char* host, int32_t port, const char* playerName, const char* password,
		const char* gameId, const char* fingerprint, const char* knownServersFile,
		const char* identityProvider) {
	guarded([&] {
		JoinSettings settings;
		settings.host = textOf(host);
		settings.port = checkedUint16(port, "the port");
		settings.playerName = textOf(playerName);
		settings.password = SecretString(password);
		settings.gameId = textOf(gameId);
		settings.fingerprint = textOf(fingerprint);
		settings.knownServersFile = textOf(knownServersFile);
		settings.identityProvider = textOf(identityProvider);
		session().join(settings);
	});
}

void bird_net_search(const char* gameId, bool nearby, int32_t nearbyPort, const char* directory,
		const char* directoryKey, const char* knownServersFile, double seconds) {
	guarded([&] {
		ServerSearch search;
		search.gameId = textOf(gameId);
		search.nearby = nearby;
		search.nearbyPort = checkedUint16(nearbyPort, "nearbyPort");
		search.directory = textOf(directory);
		search.directoryKey = textOf(directoryKey);
		search.knownServersFile = textOf(knownServersFile);
		search.seconds = seconds;
		network().search(search);
	});
}

int32_t bird_net_search_result() {
	return guarded([&]() -> int32_t {
		const ServerBrowser& browser = searched();
		return browser.finished() ? static_cast<int32_t>(browser.servers().size()) : -1;
	});
}

const char* bird_net_search_problem() {
	static std::string problem;
	return guarded([&]() -> const char* {
		problem = searched().problem();
		return problem.c_str();
	});
}

void bird_net_found_server(int32_t index, BirdNetServer* out) {
	static std::string address;
	static std::string fingerprint;
	static query::ServerInfo info;
	guarded([&] {
		const ServerListing& server = searched().servers().at(static_cast<size_t>(index));
		address = server.endpoint.toString();
		address.resize(address.rfind(':'));
		fingerprint = toFingerprint(server.key);
		info = server.info;
		*out = {info.name.c_str(), info.level.c_str(), address.c_str(), fingerprint.c_str(),
				server.delaySeconds, server.endpoint.port, info.players, info.maxPlayers,
				info.passwordRequired, server.nearby};
	});
}

void bird_net_announce(const char* text) {
	guarded([&] { session().announce(textOf(text)); });
}

void bird_net_rejoin(const char* password) {
	guarded([&] { session().rejoin(SecretString(password)); });
}

void bird_net_leave(void) {
	guarded([] { session().close(); });
}

int32_t bird_net_role(void) {
	return guarded([] { return static_cast<int32_t>(session().role()); });
}

bool bird_net_active(void) {
	return guarded([] { return session().active(); });
}

uint32_t bird_net_local_peer(void) {
	return guarded([] { return session().localPeerId(); });
}

double bird_net_server_seconds(void) {
	return guarded([] { return session().serverSeconds(); });
}

void bird_net_kick(uint32_t peerId, const char* reason) {
	guarded([&] { session().kick(peerId, textOf(reason)); });
}

void bird_net_ban(uint32_t peerId, const char* reason, int64_t seconds, bool address) {
	guarded([&] { session().ban(peerId, textOf(reason), seconds, address); });
}

bool bird_net_unban(const char* playerIdOrAddress) {
	return guarded([&] { return session().unban(textOf(playerIdOrAddress)); });
}

void bird_net_allow(const char* playerId, const char* name) {
	guarded([&] { session().allow(textOf(playerId), textOf(name)); });
}

bool bird_net_disallow(const char* playerId) {
	return guarded([&] { return session().disallow(textOf(playerId)); });
}

const char* bird_net_allowed(void) {
	static std::string lines;
	return guarded([&]() -> const char* {
		lines.clear();
		// Neither text can contain a control character; see Whitelist::add().
		for (const WhitelistEntry& entry : session().allowed()) {
			lines += entry.playerId + "\t" + entry.name + "\n";
		}
		return lines.c_str();
	});
}

const char* bird_net_player_id(uint32_t peerId) {
	static std::string id;
	return guarded([&]() -> const char* {
		id = session().playerId(peerId);
		return id.c_str();
	});
}

void bird_net_register_identity(int32_t providerIndex, const char* name) {
	guarded([&] {
		session().registerIdentityProvider(
				std::make_shared<DartIdentityProvider>(providerIndex, textOf(name)));
	});
}

void bird_net_answer_identity(
		int32_t ticket, const uint8_t* data, int32_t size, const char* error) {
	guarded([&] {
		if (error != nullptr) {
			DartIdentityProvider::fail(ticket, textOf(error));
		} else {
			DartIdentityProvider::answer(ticket, std::vector<uint8_t>(data, data + size));
		}
	});
}

const char* bird_net_fingerprint(void) {
	static std::string fingerprint;
	return guarded([]() -> const char* {
		fingerprint = session().serverFingerprint();
		return fingerprint.c_str();
	});
}

int64_t bird_net_next_player(uint32_t from) {
	return guarded([&]() -> int64_t {
		const auto& roster = session().roster();
		const auto player = roster.lower_bound(from);
		return player == roster.end() ? -1 : static_cast<int64_t>(player->first);
	});
}

const char* bird_net_player_name(uint32_t peerId) {
	static std::string name;
	return guarded([&]() -> const char* {
		const auto& roster = session().roster();
		const auto player = roster.find(peerId);
		name = player == roster.end() ? std::string() : player->second;
		return name.c_str();
	});
}

bool bird_net_stats(uint32_t peerId, double* out) {
	return guarded([&] {
		const std::optional<NetStats> stats = session().stats(peerId);
		if (!stats) return false;
		out[0] = stats->rttSeconds;
		out[1] = stats->rttVariationSeconds;
		out[2] = stats->packetLoss;
		return true;
	});
}

uint64_t bird_net_corrections(void) {
	return guarded([] { return replication().correctionCount(); });
}

void* bird_net_spawn(const char* prefab, const double* pose, uint32_t owner) {
	return guarded([&]() -> void* {
		return replication().spawn(textOf(prefab), WorldVector3(pose[0], pose[1], pose[2]),
				Quaternion(static_cast<float>(pose[6]), static_cast<float>(pose[3]),
						static_cast<float>(pose[4]), static_cast<float>(pose[5])),
				owner);
	});
}

void bird_net_despawn(void* object) {
	guarded([&] { replication().despawn(&objectOf(object)); });
}

void* bird_net_find(uint32_t netId) {
	return guarded([&]() -> void* { return replication().find(netId); });
}

bool bird_net_identity(void* object, uint32_t* out) {
	return guarded([&] {
		const auto* identity = NetworkIdentityComponent::find(objectOf(object));
		if (identity == nullptr) return false;
		out[0] = identity->getNetId();
		out[1] = identity->getOwnerPeerId();
		out[2] = identity->hasAuthority() ? 1u : 0u;
		out[3] = identity->isLocallyOwned() ? 1u : 0u;
		return true;
	});
}

void bird_net_set_view_distance(void* object, float metres) {
	guarded([&] { replication().setViewDistance(&objectOf(object), metres); });
}

void bird_net_set_viewpoint(uint32_t peerId, const double* position) {
	guarded([&] {
		std::optional<WorldVector3> viewpoint;
		if (position != nullptr) viewpoint.emplace(position[0], position[1], position[2]);
		replication().setViewpoint(peerId, viewpoint);
	});
}

void bird_net_begin_rewind(uint32_t peerId) {
	guarded([&] { replication().beginRewind(peerId); });
}

void bird_net_end_rewind(void) {
	guarded([&] { replication().endRewind(); });
}

void bird_net_simulate(double latency, double jitter, double loss, double duplicates) {
	guarded([&] { session().setSimulatedConditions({latency, jitter, loss, duplicates}); });
}

void bird_net_declare_level(int32_t levelIndex, const char* name) {
	guarded([&] {
		levels().registerLevel(
				textOf(name), [levelIndex](Scene& scene) { buildLevel(levelIndex, scene); });
	});
}

void bird_net_declare_level_file(const char* name, const char* path) {
	guarded([&] { levels().registerLevelFile(textOf(name), textOf(path)); });
}

void bird_net_change_level(const char* name) {
	guarded([&] { levels().change(textOf(name)); });
}

const char* bird_net_level(void) {
	return guarded([]() -> const char* {
		static std::string current;
		current = levels().current();
		return current.c_str();
	});
}

bool bird_net_level_loading(void) {
	return guarded([] { return levels().loading(); });
}

void bird_net_set_persistent(void* object, bool persistent) {
	guarded([&] { replication().setPersistent(&objectOf(object), persistent); });
}

void bird_net_declare_call(int32_t callIndex, const char* name, const BirdNetType* types,
		int32_t count, int32_t target, bool unreliable, bool openToEveryone, float callsPerSecond) {
	guarded([&] {
		auto schema = std::make_shared<const NetSchema>(schemaOf(types, count));
		if (maxBits(*schema) > RemoteCalls::kMaxArgumentBytes * 8) {
			throw std::length_error("Net: the arguments may exceed 1024 bytes");
		}
		CallOptions options;
		options.target = static_cast<CallTarget>(target);
		options.channel = unreliable ? NetChannel::Unreliable : NetChannel::Reliable;
		options.openToEveryone = openToEveryone;
		options.callsPerSecond = callsPerSecond;
		remoteCalls().declare<ScriptArguments>(
				textOf(name), options,
				[callIndex](const RemoteCall& call, const ScriptArguments& arguments) {
					runCall(callIndex, call, arguments.values);
				},
				ScriptArguments{schema, {}});
		callSchemas[textOf(name)] = std::move(schema);
	});
}

bool bird_net_call(const char* name, void* object, const BirdNetValue* arguments, int32_t count) {
	return guarded([&] {
		const auto schema = callSchemas.find(textOf(name));
		if (schema == callSchemas.end()) {
			throw std::invalid_argument("Net: '" + textOf(name) + "' is not declared");
		}
		ScriptArguments sent{schema->second, {}};
		for (int32_t index = 0; index < count; index++) {
			sent.values.push_back(fromDartValue(arguments[index]));
		}
		return remoteCalls().call(schema->first, static_cast<WorldObject*>(object), sent);
	});
}

void bird_net_script_add_field(
		void* component, const char* name, const BirdNetType* type, const BirdNetValue* initial) {
	guarded([&] {
		scriptOf(component).addNetField(textOf(name), typeOf(*type), fromDartValue(*initial));
	});
}

void bird_net_script_set_field(void* component, int32_t index, const BirdNetValue* value) {
	guarded([&] {
		scriptOf(component).setNetField(static_cast<size_t>(index), fromDartValue(*value));
	});
}

void bird_net_script_set_input(void* component, const BirdNetType* types, int32_t count) {
	guarded([&] { scriptOf(component).setInputSchema(schemaOf(types, count)); });
}

bool bird_net_script_replaying(void* component) {
	return guarded([&] { return scriptOf(component).isReplaying(); });
}

}  // extern "C"
