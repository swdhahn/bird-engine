#include <gtest/gtest.h>

#include <stdexcept>

#include "LaunchOptions.h"

using bird::LaunchOptions;

TEST(LaunchOptions, KeepsThePositionalForm) {
	const LaunchOptions options = LaunchOptions::parse({"game", "resources/"});
	EXPECT_EQ(options.application, "game");
	EXPECT_EQ(options.resourceDirectory, "resources/");
	EXPECT_FALSE(options.serverSettingsFile);
	EXPECT_FALSE(options.join);
}

TEST(LaunchOptions, ReadsServerAndClientModes) {
	const LaunchOptions server = LaunchOptions::parse({"--server", "server.json", "game"});
	EXPECT_EQ(server.application, "game");
	EXPECT_EQ(server.serverSettingsFile, "server.json");

	const LaunchOptions client = LaunchOptions::parse(
			{"game", "--connect", "play.example:9000", "--name", "Ada", "--game-id", "arena"});
	ASSERT_TRUE(client.join);
	EXPECT_EQ(client.join->host, "play.example");
	EXPECT_EQ(client.join->port, 9000);
	EXPECT_EQ(client.join->playerName, "Ada");
	EXPECT_EQ(client.join->gameId, "arena");
	EXPECT_FALSE(client.join->knownServersFile.empty());
	EXPECT_FALSE(client.askPassword);
	EXPECT_FALSE(client.passwordFile);
}

TEST(LaunchOptions, ChoosesTheRenderer) {
	EXPECT_EQ(LaunchOptions::parse({"game"}).renderer, bird::GRAPHICS_PIPELINE_OPENGL);
	EXPECT_EQ(LaunchOptions::parse({"game", "--renderer", "vulkan"}).renderer,
			bird::GRAPHICS_PIPELINE_VULKAN);
	EXPECT_EQ(LaunchOptions::parse({"game", "--renderer", "metal"}).renderer,
			bird::GRAPHICS_PIPELINE_METAL);
}

TEST(LaunchOptions, ReadsRecordings) {
	const auto recording = LaunchOptions::parse({"game", "--connect", "host", "--record", "r"});
	EXPECT_EQ(recording.recordingFile, "r");
	EXPECT_EQ(LaunchOptions::parse({"game", "--replay", "r"}).replayFile, "r");
}

TEST(LaunchOptions, ReadsPasswordSources) {
	EXPECT_TRUE(LaunchOptions::parse({"--ask-password", "game", "--connect", "host"}).askPassword);
	EXPECT_EQ(LaunchOptions::parse({"game", "--connect", "host", "--password-file", "p.txt"})
					  .passwordFile,
			"p.txt");
}

TEST(LaunchOptions, ReadsEveryAddressForm) {
	const auto address = [](const std::string& text) {
		const LaunchOptions options = LaunchOptions::parse({"game", "--connect", text});
		return options.join->host + "|" + std::to_string(options.join->port);
	};
	EXPECT_EQ(address("localhost"), "localhost|7777");
	EXPECT_EQ(address("127.0.0.1:80"), "127.0.0.1|80");
	EXPECT_EQ(address("::1"), "::1|7777");
	EXPECT_EQ(address("[::1]"), "::1|7777");
	EXPECT_EQ(address("[::1]:80"), "::1|80");
}

TEST(LaunchOptions, RejectsMistakes) {
	const std::vector<std::vector<std::string>> mistakes = {{}, {"game", "--sever", "x"},
			{"game", "--renderer", "opengll"}, {"game", "--renderer"},
			{"game", "--server"}, {"game", "--connect", ""}, {"a", "b", "c"},
			{"game", "--connect", "host:"}, {"game", "--connect", "host:0"},
			{"game", "--connect", "host:65536"}, {"game", "--connect", "host:8x"},
			{"game", "--connect", ":80"}, {"game", "--connect", "[::1"},
			{"game", "--connect", "[::1]80"}, {"game", "--name", "Ada"},
			{"game", "--server", "s.json", "--connect", "host"}, {"game", "--ask-password"},
			{"game", "--password-file", "p.txt"}, {"game", "--record", "r"},
			{"game", "--replay", "r", "--record", "s"},
			{"game", "--replay", "r", "--connect", "host"},
			{"game", "--connect", "host", "--password-file"},
			{"game", "--connect", "host", "--password", "secret"},
			{"game", "--connect", "host", "--ask-password", "--password-file", "p.txt"}};
	for (const auto& arguments : mistakes) {
		EXPECT_THROW(LaunchOptions::parse(arguments), std::invalid_argument)
				<< (arguments.empty() ? "no arguments" : arguments.back());
	}
}

TEST(LaunchOptions, ADirectoryRunsAlone) {
	const auto options = LaunchOptions::parse({"--directory", "directory.json"});
	EXPECT_EQ(options.directorySettingsFile, "directory.json");
	EXPECT_THROW(LaunchOptions::parse({"--directory"}), std::invalid_argument);
	EXPECT_THROW(LaunchOptions::parse({"game", "--directory", "d.json"}), std::invalid_argument);
	EXPECT_THROW(LaunchOptions::parse({"--directory", "d.json", "--server", "s.json"}),
			std::invalid_argument);
}

TEST(LaunchOptions, ATemporaryIdentityConcernsPlayersOnly) {
	EXPECT_FALSE(LaunchOptions::parse({"game", "--connect", "host"}).join->temporaryIdentity);
	EXPECT_TRUE(LaunchOptions::parse({"game", "--temporary-identity", "--connect", "host"})
						.join->temporaryIdentity);
	EXPECT_THROW(LaunchOptions::parse({"game", "--temporary-identity"}), std::invalid_argument);
	EXPECT_THROW(LaunchOptions::parse({"game", "--server", "s.json", "--temporary-identity"}),
			std::invalid_argument);
}

TEST(LaunchOptions, AFingerprintReplacesRememberedServers) {
	const auto options = LaunchOptions::parse({"game", "--connect", "host", "--fingerprint", "ab"});
	EXPECT_EQ(options.join->fingerprint, "ab");
	EXPECT_TRUE(options.join->knownServersFile.empty());
	const auto ordinary = LaunchOptions::parse({"game", "--connect", "host"});
	EXPECT_FALSE(ordinary.join->knownServersFile.empty());
	EXPECT_THROW(LaunchOptions::parse({"game", "--fingerprint", "ab"}), std::invalid_argument);
}
