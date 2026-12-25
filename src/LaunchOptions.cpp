#include "LaunchOptions.h"

#include <stdexcept>

#include "network/socket/HostAddress.h"

namespace bird {
namespace {

/** Keys pinned by `--connect`, beside the logs in the working directory. */
constexpr const char* kKnownServersFile = "known_servers.txt";

}  // namespace

const char* LaunchOptions::usage() {
	return "Usage: Bird <app_library | script.dart | script.dill> [resource_directory] "
		   "[--renderer opengl|vulkan|metal] "
		   "[--server settings.json | --connect host[:port] [--name player] [--game-id id] "
		   "[--fingerprint key] [--temporary-identity] [--ask-password | --password-file file] | "
		   "--replay recording] [--record recording]\n"
		   "       Bird --directory settings.json";
}

LaunchOptions LaunchOptions::parse(const std::vector<std::string>& arguments) {
	LaunchOptions options;
	JoinSettings join;
	join.knownServersFile = kKnownServersFile;
	bool connect = false;
	bool describesPlayer = false;
	std::vector<std::string> positional;
	for (size_t index = 0; index < arguments.size(); index++) {
		const std::string& argument = arguments[index];
		if (argument.rfind("--", 0) != 0) {
			positional.push_back(argument);
			continue;
		}
		if (argument == "--ask-password") {
			options.askPassword = true;
			continue;
		}
		if (argument == "--temporary-identity") {
			join.temporaryIdentity = true;
			continue;
		}
		const bool known = argument == "--server" || argument == "--connect" ||
						   argument == "--name" || argument == "--game-id" ||
						   argument == "--password-file" || argument == "--fingerprint" ||
						   argument == "--record" || argument == "--replay" ||
						   argument == "--directory" || argument == "--renderer";
		if (!known) throw std::invalid_argument("unknown option " + argument);
		if (index + 1 == arguments.size() || arguments[index + 1].empty()) {
			throw std::invalid_argument(argument + " needs a value");
		}
		const std::string& value = arguments[++index];
		if (argument == "--server") {
			options.serverSettingsFile = value;
		} else if (argument == "--connect") {
			const HostAddress address = HostAddress::parse(value, join.port);
			join.host = address.host;
			join.port = address.port;
			connect = true;
		} else if (argument == "--password-file") {
			options.passwordFile = value;
		} else if (argument == "--renderer") {
			options.renderer = graphicsPipelineFromName(value);
		} else if (argument == "--record") {
			options.recordingFile = value;
		} else if (argument == "--replay") {
			options.replayFile = value;
		} else if (argument == "--directory") {
			options.directorySettingsFile = value;
		} else if (argument == "--fingerprint") {
			join.fingerprint = value;
			// The invitation proves who the server is, so nothing needs remembering.
			join.knownServersFile.clear();
		} else {
			(argument == "--name" ? join.playerName : join.gameId) = value;
			describesPlayer = true;
		}
	}
	if (options.directorySettingsFile) {
		if (arguments.size() != 2) {
			throw std::invalid_argument("--directory excludes everything else");
		}
		return options;
	}
	if (positional.empty()) throw std::invalid_argument("no application given");
	if (positional.size() > 2) {
		throw std::invalid_argument("unexpected argument '" + positional[2] + "'");
	}
	if (connect && options.serverSettingsFile) {
		throw std::invalid_argument("--server and --connect exclude each other");
	}
	const bool session = connect || options.serverSettingsFile;
	if (!options.replayFile.empty() && (session || !options.recordingFile.empty())) {
		throw std::invalid_argument("--replay excludes --server, --connect, and --record");
	}
	if (!options.recordingFile.empty() && !session) {
		throw std::invalid_argument("--record requires --server or --connect");
	}
	if (describesPlayer && !connect) {
		throw std::invalid_argument("--name and --game-id require --connect");
	}
	if (!join.fingerprint.empty() && !connect) {
		throw std::invalid_argument("--fingerprint requires --connect");
	}
	if (join.temporaryIdentity && !connect) {
		throw std::invalid_argument("--temporary-identity requires --connect");
	}
	if ((options.askPassword || options.passwordFile) && !connect) {
		throw std::invalid_argument("--ask-password and --password-file require --connect");
	}
	if (options.askPassword && options.passwordFile) {
		throw std::invalid_argument("--ask-password and --password-file exclude each other");
	}
	options.application = positional[0];
	if (positional.size() == 2) options.resourceDirectory = positional[1];
	if (connect) options.join = join;
	return options;
}

}  // namespace bird
