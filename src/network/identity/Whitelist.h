#ifndef BIRD_NETWORK_IDENTITY_WHITELIST_H
#define BIRD_NETWORK_IDENTITY_WHITELIST_H

#include <string>
#include <vector>

namespace bird {

/** Somebody who may join a server that admits nobody else. */
struct WhitelistEntry {
	/** Identity as in NetSession::playerId(). */
	std::string playerId;
	/** The player's name at that time, for whoever reads the list. Proves nothing. */
	std::string name;
};

/** Everyone admitted to a private server, kept in a JSON file. */
class Whitelist {
   public:
	/**
	 * @param path File of the list; empty keeps the entries in memory.
	 * @throws NetError when an existing file cannot be read or is malformed.
	 */
	explicit Whitelist(std::string path = "");

	/** Whether a player is listed. Never true for a guest, whose id is empty. */
	bool contains(const std::string& playerId) const;

	/**
	 * Adds a player, or renames one who is listed already.
	 * @throws std::invalid_argument unless `playerId` has the form `provider:id`,
	 *         and both texts are printable: a name alone proves nothing.
	 * @throws NetError when the file cannot be written. The entry applies regardless.
	 */
	void add(const WhitelistEntry& entry);

	/**
	 * Removes a player.
	 * @return False when the player was not listed.
	 * @throws NetError when the file cannot be written.
	 */
	bool remove(const std::string& playerId);

	const std::vector<WhitelistEntry>& entries() const {
		return m_entries;
	}

   private:
	void save() const;

	std::string m_path;
	std::vector<WhitelistEntry> m_entries;
};

}  // namespace bird

#endif	// BIRD_NETWORK_IDENTITY_WHITELIST_H
