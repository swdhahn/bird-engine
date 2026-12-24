#ifndef BIRD_SERVERCONSOLE_H
#define BIRD_SERVERCONSOLE_H

#include <functional>
#include <memory>
#include <string>

namespace bird {

class NetworkSystem;

/**
 * Commands that the owner of a dedicated server types into its terminal.
 *
 * Reads standard input only. No command ever arrives over the network, so no
 * password or permission exists that could be guessed or stolen.
 */
class ServerConsole {
   public:
	/**
	 * @param network Must outlive this object.
	 * @param stop Ends the server.
	 */
	ServerConsole(NetworkSystem& network, std::function<void()> stop);

	/** Begins to read standard input, on a thread of its own. */
	void open();

	/** Runs the commands typed since the last call and prints their results. */
	void update();

	/**
	 * Runs one command.
	 * @return Text for the owner; a mistake is explained, never thrown.
	 */
	std::string execute(const std::string& line);

   private:
	struct Input;

	NetworkSystem& m_network;
	std::function<void()> m_stop;
	/** Shared with the reading thread, which may outlive this object. */
	std::shared_ptr<Input> m_input;
};

}  // namespace bird

#endif	// BIRD_SERVERCONSOLE_H
