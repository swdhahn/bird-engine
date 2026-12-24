#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

#include "PasswordInput.h"
#include "network/session/ServerSettings.h"

using namespace bird;

namespace {

class PasswordTest : public ::testing::Test {
   protected:
	void SetUp() override {
		folder = std::filesystem::temp_directory_path() /
				 ("bird_password_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
		std::filesystem::create_directory(folder);
	}
	void TearDown() override {
		std::filesystem::remove_all(folder);
	}

	std::string write(const std::string& name, const std::string& text) {
		const std::filesystem::path path = folder / name;
		std::ofstream(path, std::ios::binary) << text;
		std::filesystem::permissions(
				path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write);
		return path.string();
	}

	std::filesystem::path folder;
};

}  // namespace

TEST_F(PasswordTest, ReadsTheFirstLineOfAFile) {
	EXPECT_EQ(readPasswordFile(write("a", "open sesame\r\nnotes")).text(), "open sesame");
	EXPECT_EQ(readPasswordFile(write("b", "bare")).text(), "bare");
	const std::string longest(kMaxPasswordBytes, 'x');
	EXPECT_EQ(readPasswordFile(write("c", longest)).text(), longest);
	EXPECT_EQ(readPasswordFile(write("d", longest + "\n")).text(), longest);
}

TEST_F(PasswordTest, RefusesUnusableFiles) {
	EXPECT_THROW(readPasswordFile((folder / "absent").string()), std::runtime_error);
	EXPECT_THROW(readPasswordFile(write("empty", "")), std::runtime_error);
	EXPECT_THROW(readPasswordFile(write("blank", "\nsecond")), std::runtime_error);
	EXPECT_THROW(readPasswordFile(write("long", std::string(kMaxPasswordBytes + 1, 'x'))),
			std::runtime_error);
#if !defined(_WIN32)
	const std::string shared = write("shared", "secret");
	std::filesystem::permissions(
			shared, std::filesystem::perms::group_read, std::filesystem::perm_options::add);
	EXPECT_THROW(readPasswordFile(shared), std::runtime_error);
#endif
}

TEST_F(PasswordTest, SettingsKeepTheServerKeyBesideThem) {
	const std::string path = write("arena.json", "{\"port\": 7000}");
	EXPECT_EQ(std::filesystem::path(ServerSettings::loadFile(path).identityFile),
			folder / "arena.key");
	const std::string chosen = write("other.json", "{\"identityFile\": \"mine.key\"}");
	EXPECT_EQ(ServerSettings::loadFile(chosen).identityFile, "mine.key");

	const std::string key = (folder / "arena.key").string();
	const ServerPublicKey first = ServerIdentity::loadOrCreate(key).publicKey();
	EXPECT_EQ(ServerIdentity::loadOrCreate(key).publicKey(), first);
}

TEST(SecretString, LeavesNothingBehind) {
	const std::string text = "tr0ub4dor";  // short enough to live inside std::string
	alignas(SecretString) unsigned char storage[sizeof(SecretString)] = {};
	const auto holdsText = [&] {
		const std::string bytes(reinterpret_cast<const char*>(storage), sizeof(storage));
		return bytes.find(text.substr(0, 4)) != std::string::npos;
	};
	auto* secret = new (storage) SecretString(text);
	ASSERT_TRUE(holdsText());
	SecretString taken = std::move(*secret);
	EXPECT_EQ(taken.text(), text);
	EXPECT_FALSE(holdsText());

	*secret = taken;
	ASSERT_TRUE(holdsText());
	*secret = SecretString("x");
	EXPECT_FALSE(holdsText());
	*secret = taken;
	secret->~SecretString();
	EXPECT_FALSE(holdsText());
}
