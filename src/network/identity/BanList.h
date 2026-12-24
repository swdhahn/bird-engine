#ifndef BIRD_NETWORK_IDENTITY_BANLIST_H
#define BIRD_NETWORK_IDENTITY_BANLIST_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "../socket/NetEndpoint.h"

namespace bird {

/** Somebody who may not join. Names a player, an address, or both. */
struct Ban {
	/** Identity as in NetSession::playerId(); empty bans the address alone. */
	std::string playerId;
	/** As BanList::addressOf() writes it; empty bans the player alone. */
	std::string address;
	/** The player's name at that time, for whoever reads the list. */
	std::string name;
	std::string reason;
	/** Seconds since 1970 at which the ban ends; 0 never. */
	int64_t until = 0;
};

/**
 * Everyone barred from a server, kept in a JSON file.
 *
 * A player can become somebody else by deleting a device key. Only a ban by
 * address, or an external identity provider, hinders that; an address, in
 * turn, may be shared by a household and may change hands.
 */
class BanList {
   public:
	/**
	 * @param path File of the list; empty keeps the bans in memory.
	 * @throws NetError when an existing file cannot be read or is malformed:
	 *         a server must not silently admit those it banned.
	 */
	explicit BanList(std::string path = "");

	/** The ban that applies to a player, or empty. */
	std::optional<Ban> find(
			const std::string& playerId, const NetEndpoint& from, int64_t nowSeconds) const;

	/**
	 * Adds a ban, which replaces an earlier one of the same player and address,
	 * and drops those that have ended.
	 * @throws std::invalid_argument when neither a player nor an address is named.
	 * @throws NetError when the file cannot be written. The ban applies regardless.
	 */
	void add(const Ban& ban, int64_t nowSeconds);

	/**
	 * Removes every ban of a player id or address.
	 * @return False when there was none.
	 * @throws NetError when the file cannot be written.
	 */
	bool remove(const std::string& playerIdOrAddress);

	const std::vector<Ban>& entries() const {
		return m_bans;
	}

	/**
	 * What a ban by address covers: one IPv4 address, or the 64-bit network of
	 * an IPv6 address, within which every device chooses freely.
	 */
	static std::string addressOf(const NetEndpoint& endpoint);

   private:
	void load();
	void save() const;

	std::string m_path;
	std::vector<Ban> m_bans;
};

}  // namespace bird

#endif	// BIRD_NETWORK_IDENTITY_BANLIST_H
