#ifndef BIRD_NETWORK_DISCOVERY_DIRECTORYPROTOCOL_H
#define BIRD_NETWORK_DISCOVERY_DIRECTORYPROTOCOL_H

#include <cstddef>
#include <cstdint>

namespace bird::directory {

/** NetSession game id of the list service. */
constexpr const char* kGameId = "bird-directory-1";
constexpr uint16_t kDefaultPort = 7778;
/** Most servers in one reply. */
constexpr size_t kMaxServers = 500;

/** First byte of every message between the list service and its visitors. */
enum class Message : uint8_t {
	/** Server: list me. Port u16, key 32 bytes, game id str16. */
	Announce = 1,
	/** Player: which servers of this game exist? Game id str16. */
	List = 2,
	/** To a server: whether it answers from outside, u8. */
	Reachable = 3,
	/** To a player: count u16, then address 16 bytes, port u16, key 32 bytes each. */
	Servers = 4,
};

}  // namespace bird::directory

#endif	// BIRD_NETWORK_DISCOVERY_DIRECTORYPROTOCOL_H
