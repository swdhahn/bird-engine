#include <gtest/gtest.h>

#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "dart/DartCompiledHost.h"

namespace fs = std::filesystem;

namespace {

#ifdef __APPLE__
const std::vector<const char*> kLibraries{"libBird_core.dylib", "libdart_dll.dylib"};
#else
const std::vector<const char*> kLibraries{"libBird_core.so", "libdart_dll.so"};
#endif

struct Outcome {
	std::string output;
	int status = -1;
};

/** Runs a shell command and gathers all that it prints. */
Outcome runCommand(const std::string& command) {
	Outcome outcome;
	FILE* pipe = popen((command + " 2>&1").c_str(), "r");
	if (pipe == nullptr) return outcome;
	std::array<char, 512> buffer{};
	while (std::fgets(buffer.data(), buffer.size(), pipe)) outcome.output += buffer.data();
	outcome.status = pclose(pipe);
	return outcome;
}

std::string quoted(const fs::path& path) {
	return "'" + path.string() + "'";
}

/** Expects the texts in `output`, each after the one before. */
void expectInOrder(const std::string& output, const std::vector<std::string>& texts) {
	size_t from = 0;
	for (const std::string& text : texts) {
		const size_t found = output.find(text, from);
		ASSERT_NE(found, std::string::npos) << "missing or too early: " << text << "\n" << output;
		from = found + text.size();
	}
}

}  // namespace

TEST(DartCompiledGame, RunsTheEngineAndItsOwnAsynchronousCode) {
	const fs::path source = BIRD_SOURCE_DIR;
	const fs::path packages = source / "test/.dart_tool/package_config.json";
	if (!fs::exists(packages)) GTEST_SKIP() << "run `dart pub get` in test/ first";
	const fs::path folder = fs::temp_directory_path() / "bird_compiled_game_test";
	fs::remove_all(folder);
	fs::create_directories(folder);
	// The program looks for the engine beside itself.
	for (const char* library : kLibraries) {
		fs::create_symlink(fs::path(BIRD_LIBRARY_DIR) / library, folder / library);
	}
	std::ofstream(folder / "server.json")
			<< R"({"name": "Compiled", "bindAddress": "127.0.0.1", "port": 47613})";
	const fs::path program = folder / "game";
	const Outcome compiled = runCommand(quoted(BIRD_DART_EXE) + " compile exe --packages=" +
			quoted(packages) + " -o " + quoted(program) + " " +
			quoted(source / "tests/compiled_game.dart"));
	ASSERT_EQ(compiled.status, 0) << compiled.output;

	const std::string start = "cd " + quoted(folder) + " && perl -e 'alarm 30; exec @ARGV' ./game ";
	const Outcome run = runCommand(start + "--server server.json </dev/null");
	EXPECT_EQ(run.status, 0) << run.output;
	expectInOrder(run.output, {"enter 0", "failed entry", "first microtask", "second microtask",
			"failed microtask", "nested microtask", "timer", "file true", "leave true"});
	EXPECT_NE(run.output.find("failed future"), std::string::npos) << run.output;

	const Outcome mistake = runCommand(start + "--no-such-option");
	EXPECT_NE(mistake.status, 0);
	EXPECT_NE(mistake.output.find("--no-such-option"), std::string::npos) << mistake.output;
	fs::remove_all(folder);
}

TEST(DartCompiledGame, RefusesToRunOutsideACompiledProgram) {
	const BirdCompiledGame game{[](int64_t) {}, [] {}, [] {}};
	EXPECT_NE(bird_runCompiledGame(0, nullptr, &game), 0);
	EXPECT_NE(bird_runCompiledGame(0, nullptr, nullptr), 0);
}
