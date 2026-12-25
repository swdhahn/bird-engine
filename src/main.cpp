#include <atomic>
#include <csignal>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "Application.h"
#include "ApplicationConfig.h"
#include "LaunchOptions.h"
#include "PasswordInput.h"
#include "diagnostics/CrashHandler.h"
#include "diagnostics/Logger.h"
#include "network/discovery/DirectoryProtocol.h"
#include "network/discovery/ServerDirectory.h"
#include "platform/Clock.h"
#include "platform/Log.h"
#include "scene/Scene.h"
#include "scene/components/Script.h"
#include "util/ResourceManager.h"

#ifdef BIRD_ENABLE_DART
#include "dart/DartRuntime.h"
#include "dart/DartScriptComponent.h"
#endif

// --- Platform Specific Includes & Macros ---
#if defined(_WIN32) || defined(_WIN64)
#include <windows.h>

// Windows Definitions
#define LIB_HANDLE HMODULE
#define LIB_OPEN(path) LoadLibraryA(path)
#define LIB_SYM(handle, name) GetProcAddress(handle, name)
#define LIB_CLOSE(handle) FreeLibrary(handle)

// Helper to get a readable string from Windows errors
std::string GetPlatformError() {
	DWORD error = GetLastError();
	if (error == 0) return "Unknown Error";
	LPSTR messageBuffer = nullptr;
	size_t size = FormatMessageA(
		FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
			FORMAT_MESSAGE_IGNORE_INSERTS,
		NULL, error, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
		(LPSTR)&messageBuffer, 0, NULL);
	std::string message(messageBuffer, size);
	LocalFree(messageBuffer);
	return message;
}

// Windows usually needs an extension for LoadLibrary, unlike dlopen which
// sometimes guesses
const std::string LIB_EXT = ".dll";

#else
#include <dlfcn.h>

// POSIX Definitions (Linux/macOS)
#define LIB_HANDLE void*
#define LIB_OPEN(path) dlopen(path, RTLD_NOW | RTLD_GLOBAL)
#define LIB_SYM(handle, name) dlsym(handle, name)
#define LIB_CLOSE(handle) dlclose(handle)

std::string GetPlatformError() {
	const char* err = dlerror();
	return err ? std::string(err) : "Unknown Error";
}

#if defined(__APPLE__)
const std::string LIB_EXT = ".dylib";
#else
const std::string LIB_EXT = ".so";
#endif
#endif

/*
 *
 * 1. Shader has a list of materials
 * 2. each material has a list of mesh pointers
 * 3. each model has a list of mesh pointers
 *
 * 1. We loop through shaders. loop through materials in each shader.
 * 2. We loop through models. Connect pair shader material and material for each
 * mesh. Loop through meshes.
 *
 * shader -> entity -> mesh -> material
 *
 */

/* TODO:
 *
 * use glBufferSubData for updates and glBufferData for buffer
 * creation/allocation only
 *
 * Finish linear and bicubic/near interpolation for textures
 * Finish transformations
 *
 * /home/swdhahn/Programming/cWorkspace/bird-engine/src/renders/generic/Texture.cpp: In destructor ‘virtual bird::Texture::~Texture()’:
/home/swdhahn/Programming/cWorkspace/bird-engine/src/renders/generic/Texture.cpp:67:16:
warning: deleting ‘void*’ is undefined [-Wdelete-incomplete] 67 |         delete
m_pData; |                ^~~~~~~

 *
 */
static bool hasSuffix(const std::string& str, const std::string& suffix) {
	return str.size() >= suffix.size() &&
		   str.compare(str.size() - suffix.size(), suffix.size(), suffix) == 0;
}

namespace {

std::atomic<bird::Application*> runningServer{nullptr};
std::atomic<bool> directoryStopping{false};

void stopServer(int) {
	if (bird::Application* server = runningServer.load()) server->requestQuit();
}

/** Lets Ctrl+C and service managers end a dedicated server cleanly. */
class ServerSignalScope {
   public:
	explicit ServerSignalScope(bird::Application& app) {
		if (!app.isHeadless()) return;
		runningServer = &app;
		std::signal(SIGINT, stopServer);
		std::signal(SIGTERM, stopServer);
	}
	~ServerSignalScope() {
		runningServer = nullptr;
	}
	ServerSignalScope(const ServerSignalScope&) = delete;
	ServerSignalScope& operator=(const ServerSignalScope&) = delete;
};

bird::ApplicationConfig configure(const bird::LaunchOptions& options) {
	bird::ApplicationConfig config;
	config.join = options.join;
	config.application = options.application;
	config.resourceDirectory = options.resourceDirectory;
	config.renderer = options.renderer;
	config.recordingFile = options.recordingFile;
	config.replayFile = options.replayFile;
	if (!config.replayFile.empty()) {
		config.headless = bird::SessionReplay(config.replayFile).header().settings.dedicated;
	}
	if (options.passwordFile) {
		config.join->password = bird::readPasswordFile(*options.passwordFile);
	} else if (options.askPassword) {
		config.join->password = bird::promptPassword("Password for " + config.join->host + ": ");
	}
	if (options.serverSettingsFile) {
		config.server = bird::ServerSettings::loadFile(*options.serverSettingsFile);
		config.server->dedicated = true;
		config.headless = true;
	}
	return config;
}

/** Runs the list service until the terminal or a service manager ends it. */
void runDirectory(const std::string& settingsFile) {
	bird::ServerDirectory directory(
			bird::ServerSettings::loadFile(settingsFile, bird::directory::kDefaultPort));
	bird::platform::log(bird::platform::LogLevel::Info,
			"Directory at " + directory.localEndpoint().toString() + ", key " +
					directory.fingerprint());
	const auto stop = [](int) { directoryStopping = true; };
	std::signal(SIGINT, stop);
	std::signal(SIGTERM, stop);
	while (!directoryStopping) {
		directory.update(bird::platform::now());
		bird::platform::sleep(0.01);
	}
}

}  // namespace

int main(int argc, char** argv) {
	bird::LaunchOptions options;
	bird::ApplicationConfig config;
	try {
		options = bird::LaunchOptions::parse(std::vector<std::string>(argv + 1, argv + argc));
		if (options.directorySettingsFile) {
			runDirectory(*options.directorySettingsFile);
			return 0;
		}
		config = configure(options);
	} catch (const std::exception& e) {
		std::cerr << "Bird: " << e.what() << std::endl
				  << bird::LaunchOptions::usage() << std::endl;
		return EXIT_FAILURE;
	}
	const std::string& directory_path = options.resourceDirectory;
	const std::string& inputPath = options.application;

	bird::diag::LoggerConfig logConfig;
	logConfig.logFilePath = "logs/bird.log";
	bird::diag::Logger::get().init(logConfig);
	bird::diag::CrashHandler::install();

#ifdef BIRD_ENABLE_DART
	if (hasSuffix(inputPath, ".dart") || hasSuffix(inputPath, ".dill")) {
		bird::DartRuntime dartRuntime;
		if (!dartRuntime.init()) {
			std::cerr << "Failed to initialize embedded Dart VM: "
					  << dartRuntime.lastError() << std::endl;
			return EXIT_FAILURE;
		}
		if (!dartRuntime.loadScript(inputPath)) {
			std::cerr << "Failed to load Dart script '" << inputPath
					  << "': " << dartRuntime.lastError() << std::endl;
			return EXIT_FAILURE;
		}

		auto* dartScript = new bird::DartAppScript(&dartRuntime);
		bird::Application app(std::move(config));
		const ServerSignalScope signals(app);
		bird::ResourceManager::RESOURCE_PATH = directory_path;

		try {
			app.init(dartScript);
		} catch (std::exception& e) {
			BIRD_LOG_FATAL("Engine", std::string("Unhandled exception: ") + e.what());
			dartRuntime.shutdown();
			bird::diag::Logger::get().shutdown();
			return EXIT_FAILURE;
		}

		dartRuntime.shutdown();
		bird::diag::Logger::get().shutdown();
		return 0;
	}
#endif

	std::string path = inputPath + LIB_EXT;

	LIB_HANDLE app_handle = LIB_OPEN(path.c_str());
	if (!app_handle) {
		std::cerr << "Could not load app dynamic library: " << path
				  << std::endl;
		std::cerr << "dlopen error: " << GetPlatformError() << std::endl;
		exit(1);
	}
	bird::Script<bird::Scene>* (*app_entry)();
	auto app_entry_raw = LIB_SYM(app_handle, "app_entry");
	if (app_entry_raw != nullptr) {
		app_entry =
			reinterpret_cast<bird::Script<bird::Scene>* (*)()>(app_entry_raw);
	} else {
		std::cerr << "Could not locate any 'bird::Script* app_entry();'"
				  << std::endl;
		std::cerr << "dlsym error: " << GetPlatformError() << std::endl;
		LIB_CLOSE(app_handle);
		exit(1);
	}
	bird::Script<bird::Scene>* script = app_entry();

	bird::Application app(std::move(config));
	const ServerSignalScope signals(app);
	bird::ResourceManager::RESOURCE_PATH = directory_path;

	try {
		app.init(script);
	} catch (std::exception& e) {
		BIRD_LOG_FATAL("Engine", std::string("Unhandled exception: ") + e.what());
		bird::diag::Logger::get().shutdown();
		return EXIT_FAILURE;
	}

	// The library stays loaded: registries that outlive main() hold its functions.
	bird::diag::Logger::get().shutdown();

	return 0;  //*/
}
