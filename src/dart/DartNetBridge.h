#ifndef BIRD_DART_NET_BRIDGE_H
#define BIRD_DART_NET_BRIDGE_H

#include <cstdint>

#include "../network/wire/NetValue.h"
#include "DartRuntime.h"

#if defined(_WIN32) || defined(_MSC_VER)
#define BIRD_DART_NET_API __declspec(dllexport)
#else
#define BIRD_DART_NET_API __attribute__((visibility("default")))
#endif

/*
 * Multiplayer for Dart scripts, wrapped by `net.dart` and `network_script.dart`.
 *
 * A function that fails records the C++ exception like a generated wrapper
 * (see bird_error_pending_flag()) and returns zero. All data from other
 * machines is decoded and validated here, before Dart sees any value.
 */
extern "C" {

/** Mirrors bird::NetValue. `text` is borrowed for the duration of a call. */
typedef struct BirdNetValue {
	int64_t integer;
	double parts[4];
	const char* text;
} BirdNetValue;

/** Mirrors bird::NetValueType: `kind` is its Kind. */
typedef struct BirdNetType {
	int32_t kind;
	/** Int: the range. Text: `maximum` is the most bytes. */
	int64_t minimum;
	int64_t maximum;
	/** Float and Vector3: quantized when `precision` is not zero. */
	float low;
	float high;
	float precision;
} BirdNetType;

/** Runs a declared call. @return False when the Dart handler threw. */
typedef bool (*BirdDartNetCallFn)(
		int32_t callIndex, uint32_t caller, void* object, const BirdNetValue* arguments);
/** Reports a value that arrived from the host. */
typedef void (*BirdDartNetFieldFn)(void* component, int32_t index, const BirdNetValue* value);
/** Fills in the local player's input. @return False when Dart threw. */
typedef bool (*BirdDartNetSampleFn)(void* component, BirdNetValue* out);
/** Simulates one step of input. @return False when Dart threw. */
typedef bool (*BirdDartNetSimulateFn)(void* component, const BirdNetValue* input, float fixedDelta);
/** Fills the scene of a declared level. @return False when Dart threw. */
typedef bool (*BirdDartNetLevelFn)(int32_t levelIndex, void* scene);
/**
 * Asks a provider for a proof, or to verify one. The answer follows through
 * bird_net_answer_identity(). Keys and challenge hold 32 bytes; every pointer
 * is borrowed for the duration of the call.
 */
typedef void (*BirdDartNetIdentityFn)(int32_t providerIndex, int32_t ticket, bool proving,
		const uint8_t* challenge, const uint8_t* serverKey, const uint8_t* proof, int32_t size);

/** Call once per isolate, before any other function that calls back. */
BIRD_DART_NET_API void bird_net_register_callbacks(BirdDartNetCallFn onCall,
		BirdDartNetFieldFn onField, BirdDartNetSampleFn onSample, BirdDartNetSimulateFn onSimulate,
		BirdDartNetLevelFn onLevel, BirdDartNetIdentityFn onIdentity);

// Session
/** One server that a search found. */
struct BirdNetServer {
	const char* name;
	const char* level;
	const char* address;
	const char* fingerprint;
	double delaySeconds;
	int32_t port;
	int32_t players;
	int32_t maxPlayers;
	bool passwordRequired;
	bool nearby;
};

/** `identityProviders` holds one name per line. */
BIRD_DART_NET_API void bird_net_host(const char* name, const char* playerName,
		const char* bindAddress, int32_t port, int32_t maxPlayers, float tickRate,
		const char* scene, const char* password, const char* gameId, const char* identityFile,
		float viewDistance, float maxRewind, const char* identityProviders, bool allowGuests,
		const char* banFile, bool whitelist, const char* whitelistFile, float reconnectSeconds,
		bool publicListing, const char* directory);
/** Begins a search for servers, in place of an earlier one. */
BIRD_DART_NET_API void bird_net_search(const char* gameId, bool nearby, int32_t nearbyPort,
		const char* directory, const char* directoryKey, const char* knownServersFile,
		double seconds);
/** @return Number of servers found once the search is over, and -1 before. */
BIRD_DART_NET_API int32_t bird_net_search_result();
/** Why the list service could not be used, or empty. Valid until the next call. */
BIRD_DART_NET_API const char* bird_net_search_problem();
/** Copies one server that was found. Its texts are valid until the next call. */
BIRD_DART_NET_API void bird_net_found_server(int32_t index, BirdNetServer* out);
/** Shows a notice to every player. */
BIRD_DART_NET_API void bird_net_announce(const char* text);
BIRD_DART_NET_API void bird_net_join(const char* host, int32_t port, const char* playerName,
		const char* password, const char* gameId, const char* fingerprint,
		const char* knownServersFile, const char* identityProvider);
BIRD_DART_NET_API void bird_net_rejoin(const char* password);
BIRD_DART_NET_API void bird_net_leave(void);
/** 0 offline, 1 client, 2 host. */
BIRD_DART_NET_API int32_t bird_net_role(void);
BIRD_DART_NET_API bool bird_net_active(void);
BIRD_DART_NET_API uint32_t bird_net_local_peer(void);
BIRD_DART_NET_API double bird_net_server_seconds(void);
BIRD_DART_NET_API void bird_net_kick(uint32_t peerId, const char* reason);
BIRD_DART_NET_API void bird_net_ban(
		uint32_t peerId, const char* reason, int64_t seconds, bool address);
/** @return False when nobody was banned under that id or address. */
BIRD_DART_NET_API bool bird_net_unban(const char* playerIdOrAddress);
BIRD_DART_NET_API void bird_net_allow(const char* playerId, const char* name);
/** @return False when nobody was allowed under that id. */
BIRD_DART_NET_API bool bird_net_disallow(const char* playerId);
/** Everyone on the whitelist: `id<tab>name` per line. Valid until the next call. */
BIRD_DART_NET_API const char* bird_net_allowed(void);
/** Valid until the next call. */
BIRD_DART_NET_API const char* bird_net_player_id(uint32_t peerId);
BIRD_DART_NET_API void bird_net_register_identity(int32_t providerIndex, const char* name);
/** @param error Null on success; `data` is then the proof, or the player's id as UTF-8. */
BIRD_DART_NET_API void bird_net_answer_identity(
		int32_t ticket, const uint8_t* data, int32_t size, const char* error);
/** Key fingerprint for invitations. Valid until the next call. */
BIRD_DART_NET_API const char* bird_net_fingerprint(void);
/** Smallest id of a present player that is at least `from`, or -1. */
BIRD_DART_NET_API int64_t bird_net_next_player(uint32_t from);
/** Valid until the next call. */
BIRD_DART_NET_API const char* bird_net_player_name(uint32_t peerId);
/** Writes round trip, its variation, and packet loss. @return False without a link. */
BIRD_DART_NET_API bool bird_net_stats(uint32_t peerId, double* out);
BIRD_DART_NET_API uint64_t bird_net_corrections(void);

// Objects
/** @param pose Position x, y, z, then rotation x, y, z, w. */
BIRD_DART_NET_API void* bird_net_spawn(const char* prefab, const double* pose, uint32_t owner);
BIRD_DART_NET_API void bird_net_despawn(void* object);
BIRD_DART_NET_API void* bird_net_find(uint32_t netId);
/** Writes net id, owner, authority, and local ownership. @return False when not replicated. */
BIRD_DART_NET_API bool bird_net_identity(void* object, uint32_t* out);

/** @param metres 0 shows the object to everyone. */
BIRD_DART_NET_API void bird_net_set_view_distance(void* object, float metres);
/** @param position x, y, z, or null to look from the player's objects again. */
BIRD_DART_NET_API void bird_net_set_viewpoint(uint32_t peerId, const double* position);
/** Every begin that records no error needs one end. */
BIRD_DART_NET_API void bird_net_begin_rewind(uint32_t peerId);
BIRD_DART_NET_API void bird_net_end_rewind(void);
BIRD_DART_NET_API void bird_net_simulate(
		double latency, double jitter, double loss, double duplicates);

// Levels
BIRD_DART_NET_API void bird_net_declare_level(int32_t levelIndex, const char* name);
BIRD_DART_NET_API void bird_net_declare_level_file(const char* name, const char* path);
BIRD_DART_NET_API void bird_net_change_level(const char* name);
/** The loaded level, or empty. Valid until the next call. */
BIRD_DART_NET_API const char* bird_net_level(void);
BIRD_DART_NET_API bool bird_net_level_loading(void);
BIRD_DART_NET_API void bird_net_set_persistent(void* object, bool persistent);

// Remote calls
BIRD_DART_NET_API void bird_net_declare_call(int32_t callIndex, const char* name,
		const BirdNetType* types, int32_t count, int32_t target, bool unreliable,
		bool openToEveryone, float callsPerSecond);
BIRD_DART_NET_API bool bird_net_call(
		const char* name, void* object, const BirdNetValue* arguments, int32_t count);

// Scripts, by the pointer from bird_DartScriptComponent_new()
BIRD_DART_NET_API void bird_net_script_add_field(
		void* component, const char* name, const BirdNetType* type, const BirdNetValue* initial);
BIRD_DART_NET_API void bird_net_script_set_field(
		void* component, int32_t index, const BirdNetValue* value);
BIRD_DART_NET_API void bird_net_script_set_input(
		void* component, const BirdNetType* types, int32_t count);
BIRD_DART_NET_API bool bird_net_script_replaying(void* component);
}

namespace bird {

class NetworkSystem;

/** The Dart functions that serve multiplayer. Null until Dart registers them. */
struct DartNetCallbacks {
	Dart_Isolate isolate = nullptr;
	BirdDartNetCallFn call = nullptr;
	BirdDartNetFieldFn field = nullptr;
	BirdDartNetSampleFn sample = nullptr;
	BirdDartNetSimulateFn simulate = nullptr;
	BirdDartNetLevelFn level = nullptr;
	BirdDartNetIdentityFn identity = nullptr;
};

const DartNetCallbacks& dartNetCallbacks();
/** Forgets the callbacks of an isolate that is about to end. */
void resetDartNetCallbacks();

/** Borrows the text of `value`. */
BirdNetValue toDartValue(const NetValue& value);
NetValue fromDartValue(const BirdNetValue& value);

/**
 * Directs scripts to this system instead of the running Application's. For
 * tests with several machines in one process. Null restores the default.
 */
void _setDartNetwork(NetworkSystem* system);

}  // namespace bird

#endif	// BIRD_DART_NET_BRIDGE_H
