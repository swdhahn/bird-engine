#include "DartCompiledHost.h"

#include <dart_api.h>

#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "DartIsolateSupport.h"
#include "MainThread.h"
#include "ScriptThread.h"
#include "../GameLauncher.h"
#include "../LaunchOptions.h"

namespace bird {

DartCompiledHost::DartCompiledHost(const BirdCompiledGame& game) : m_game(game) {
	claimScriptThread();
	claimDartMessages();
}

void DartCompiledHost::enterGame(Scene& scene) {
	m_game.enter(reinterpret_cast<int64_t>(&scene));
	m_game.drainMicrotasks();
}

void DartCompiledHost::leaveGame() {
	m_game.leave();
	m_game.drainMicrotasks();
}

void DartCompiledHost::pumpMessages() {
	destroyDeferred();
	Dart_EnterScope();
	handleDartMessages();
	Dart_ExitScope();
	m_game.drainMicrotasks();
}

}  // namespace bird

extern "C" {

BIRD_DART_C_API int32_t bird_runCompiledGame(
	int32_t argc, const char* const* argv, const BirdCompiledGame* game) {
	bird::LaunchOptions options;
	bird::ApplicationConfig config;
	try {
		if (argc < 0 || (argc > 0 && argv == nullptr) || game == nullptr || !game->enter ||
			!game->leave || !game->drainMicrotasks) {
			throw std::invalid_argument("bird_runCompiledGame: missing argument");
		}
		// Without the embedded virtual machine, these calls must reach the program's own.
		if (Dart_CurrentIsolate() == nullptr || !Dart_IsPrecompiledRuntime()) {
			throw std::logic_error("only a program made by `dart compile exe` can run the engine");
		}
		// The parser expects the application first; here that is the program itself.
		std::vector<std::string> arguments{"compiled game"};
		arguments.insert(arguments.end(), argv, argv + argc);
		options = bird::LaunchOptions::parse(arguments);
		if (options.directorySettingsFile) {
			throw std::invalid_argument("--directory is an option of Bird alone");
		}
		config = bird::configureApplication(options);
		config.isProgram = true;
	} catch (const std::exception& e) {
		std::cerr << e.what() << std::endl;
		return EXIT_FAILURE;
	}
	bird::startDiagnostics();
	int exitCode = EXIT_FAILURE;
	const Dart_Isolate isolate = Dart_CurrentIsolate();
	const auto run = [&] {
		bird::DartCompiledHost host(*game);
		exitCode = bird::runGame(std::move(config), new bird::DartAppScript(&host), [] {
			bird::releaseDartCallbacks();
			bird::abandonScriptThread();
		});
	};
	// An isolate is current on one thread at a time.
	Dart_ExitIsolate();
	try {
		bird::runOnMainThread([&] {
			Dart_EnterIsolate(isolate);
			run();
			Dart_ExitIsolate();
		});
	} catch (const std::exception& e) {
		std::cerr << "Cannot start the engine: " << e.what() << std::endl;
	}
	Dart_EnterIsolate(isolate);
	return exitCode;
}

}  // extern "C"
