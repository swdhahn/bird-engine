#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "network/NetErrors.h"
#include "network/crypto/SealedFile.h"
#include "network/recording/SessionRecording.h"
#include "network/session/NetSession.h"
#include "network/socket/MemoryHub.h"

using namespace bird;

namespace {

using Bytes = std::vector<uint8_t>;

/** A path of its own for every test; removes the file and its key afterwards. */
class RecordingFile : public ::testing::Test {
   protected:
	RecordingFile() {
		const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
		path = (std::filesystem::temp_directory_path() / ("bird-rec" + std::to_string(stamp)))
					   .string();
	}
	~RecordingFile() override {
		std::filesystem::remove(path);
		std::filesystem::remove(path + ".key");
	}

	Bytes contents() const {
		std::ifstream file(path, std::ios::binary);
		return Bytes(std::istreambuf_iterator<char>(file), {});
	}
	void replace(const Bytes& bytes) const {
		std::ofstream file(path, std::ios::binary | std::ios::trunc);
		file.write(reinterpret_cast<const char*>(bytes.data()),
				static_cast<std::streamsize>(bytes.size()));
	}
	void writeBlocks(int count) const {
		SealedFileWriter writer(path, 1 << 20);
		for (int block = 0; block < count; block++) {
			const Bytes data(100, static_cast<uint8_t>(block));
			ASSERT_TRUE(writer.write(data.data(), data.size()));
		}
	}
	/** Blocks that can be read before the end. */
	int readable() const {
		SealedFileReader reader(path);
		Bytes block;
		int count = 0;
		while (reader.read(block)) {
			EXPECT_EQ(block, Bytes(100, static_cast<uint8_t>(count)));
			count++;
		}
		return count;
	}

	std::string path;
};

bool contains(const Bytes& haystack, const std::string& needle) {
	return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end()) !=
		   haystack.end();
}

using NetSealedFile = RecordingFile;
using NetSessionRecording = RecordingFile;

}  // namespace

TEST_F(NetSealedFile, ReturnsWhatWasWritten) {
	writeBlocks(5);
	EXPECT_EQ(readable(), 5);
	EXPECT_FALSE(contains(contents(), std::string(16, '\1'))) << "the file is not encrypted";
#if !defined(_WIN32)
	for (const std::string& file : {path, path + ".key"}) {
		EXPECT_EQ(std::filesystem::status(file).permissions() & std::filesystem::perms::all,
				std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
	}
#endif
}

TEST_F(NetSealedFile, NeverReplacesAFile) {
	writeBlocks(1);
	EXPECT_THROW(SealedFileWriter(path, 1 << 20), NetCryptoError);
	EXPECT_EQ(readable(), 1);
	std::filesystem::remove(path + ".key");
	EXPECT_THROW(SealedFileWriter(path, 1 << 20), NetCryptoError);
	EXPECT_FALSE(std::filesystem::exists(path + ".key")) << "left a key without a file";
}

TEST_F(NetSealedFile, RevealsAlterations) {
	writeBlocks(3);
	const Bytes original = contents();
	const size_t block = (original.size() - 8) / 3;
	// A byte of the text, of a tag, and of a length.
	for (const size_t position : {size_t(8 + 4 + 10), 8 + block - 1, size_t(8)}) {
		Bytes altered = original;
		altered[position] ^= 1;
		replace(altered);
		EXPECT_THROW(readable(), NetCryptoError) << position;
	}
	Bytes exchanged = original;
	std::swap_ranges(exchanged.begin() + 8, exchanged.begin() + 8 + static_cast<ptrdiff_t>(block),
			exchanged.begin() + 8 + static_cast<ptrdiff_t>(block));
	replace(exchanged);
	EXPECT_THROW(readable(), NetCryptoError);
}

TEST_F(NetSealedFile, SurvivesACrashAndNeedsItsKey) {
	writeBlocks(3);
	Bytes cut = contents();
	cut.resize(cut.size() - 7);
	replace(cut);
	EXPECT_EQ(readable(), 2);
	std::filesystem::remove(path + ".key");
	EXPECT_THROW(readable(), NetCryptoError);
}

TEST_F(NetSealedFile, StopsAtItsLimit) {
	{
		SealedFileWriter writer(path, 300);
		const Bytes data(100, 0);
		EXPECT_TRUE(writer.write(data.data(), data.size()));
		EXPECT_TRUE(writer.write(data.data(), data.size()));
		EXPECT_FALSE(writer.write(data.data(), data.size()));
	}
	EXPECT_LE(std::filesystem::file_size(path), 300u);
}

TEST_F(NetSessionRecording, GroupsEntriesByFrame) {
	const uint8_t data[] = {1, 2, 3};
	{
		RecordingHeader header;
		header.hosting = true;
		header.playerName = "Hana";
		header.settings.passwordHash = "secret hash";
		header.settings.identityFile = "server.key";
		SessionRecorder recorder(path, header);
		recorder.frame(1.0);
		recorder.joined(1, "Ada", "device:17");
		recorder.delay(1, 0.25);
		recorder.delay(1, 0.25);
		recorder.message(1, NetChannel::Reliable, 0, data, 3);
		recorder.input(7, data, 20);
		recorder.left(1, "late", true);
		recorder.frame(2.0);
	}
	SessionReplay replay(path);
	EXPECT_TRUE(replay.header().hosting);
	EXPECT_EQ(replay.header().playerName, "Hana");
	EXPECT_TRUE(replay.header().settings.passwordHash.empty());
	EXPECT_NE(replay.header().settings.identityFile, "server.key");

	ASSERT_TRUE(replay.nextFrame());
	EXPECT_EQ(replay.seconds(), 1.0);
	ASSERT_EQ(replay.events().size(), 3u) << "an unchanged delay was repeated";
	EXPECT_EQ(replay.events()[0].text, "Ada");
	EXPECT_EQ(replay.events()[1].seconds, 0.25);
	EXPECT_EQ(replay.events()[2].bytes, Bytes(data, data + 3));
	EXPECT_FALSE(replay.takeInput(8));
	const auto input = replay.takeInput(7);
	ASSERT_TRUE(input);
	EXPECT_EQ(input->bitCount, 20);
	EXPECT_FALSE(replay.takeInput(7));

	ASSERT_TRUE(replay.nextFrame());
	ASSERT_EQ(replay.events().size(), 1u) << "a late departure belongs to the next frame";
	EXPECT_EQ(replay.events()[0].text, "late");
	EXPECT_FALSE(replay.nextFrame());
}

TEST_F(NetSessionRecording, HoldsMessagesButNoSecrets) {
	const std::string password = "correct horse battery";
	const std::string chat = "good evening";
	MemoryHub hub;
	const auto hostSocket = hub.open();
	const auto clientSocket = hub.open();
	NetSession host(*hostSocket);
	NetSession client(*clientSocket);
	ServerSettings settings;
	settings.passwordHash = hashPassword(password);
	host.host(settings, "Hana");
	host.record(path);
	const std::string address = hostSocket->localEndpoint().toString();
	JoinSettings join;
	join.host = address.substr(1, address.find(']') - 1);
	join.port = hostSocket->localEndpoint().port;
	join.playerName = "Ada";
	join.password = password;
	client.join(join);
	double now = 0.0;
	const auto frame = [&] {
		now += 1.0 / 60.0;
		host.poll(now);
		client.poll(now);
		host.flush(now);
		client.flush(now);
	};
	// The password check runs on a thread of its own, in real time.
	for (int count = 0; count < 500 && !client.active(); count++) {
		frame();
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
	ASSERT_TRUE(client.active());
	client.send(kHostPeerId, NetChannel::Reliable, reinterpret_cast<const uint8_t*>(chat.data()),
			chat.size());
	for (int count = 0; count < 30; count++) frame();
	EXPECT_THROW(host.record(path + "2"), std::logic_error) << "recording began too late";
	host.close();
	EXPECT_FALSE(host.recording());

	EXPECT_FALSE(contains(contents(), chat));
	Bytes everything;
	SealedFileReader reader(path);
	for (Bytes block; reader.read(block);) {
		everything.insert(everything.end(), block.begin(), block.end());
	}
	EXPECT_TRUE(contains(everything, chat));
	EXPECT_FALSE(contains(everything, password));
	EXPECT_FALSE(contains(everything, settings.passwordHash));

	std::string heard;
	NetSession repeated;
	repeated.setMessageHandler([&](uint32_t, NetChannel, const uint8_t* data, size_t size) {
		heard.assign(reinterpret_cast<const char*>(data), size);
	});
	repeated.replay(std::make_unique<SessionReplay>(path));
	while (repeated.replaying()->nextFrame()) repeated.poll(repeated.replaying()->seconds());
	EXPECT_EQ(heard, chat);
	EXPECT_EQ(repeated.roster().size(), 2u);
	repeated.close();
	EXPECT_THROW(repeated.join(join), std::logic_error) << "a replay reached the network";
}
