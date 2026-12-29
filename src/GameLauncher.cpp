#include "GameLauncher.h"

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <string>
#include <utility>

#include "Application.h"
#include "PasswordInput.h"
#include "diagnostics/CrashHandler.h"
#include "diagnostics/Logger.h"
#include "util/ResourceManager.h"

namespace bird {

namespace {

std::atomic<Application*> runningServer{nullptr};

void stopServer(int) {
	if (Application* server = runningServer.load()) server->requestQuit();
}

/** Lets Ctrl+C and service managers end a dedicated server cleanly. */
class ServerSignalScope {
   public:
	explicit ServerSignalScope(Application& app) {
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

}  // namespace

ApplicationConfig configureApplication(const LaunchOptions& options) {
	ApplicationConfig config;
	config.join = options.join;
	config.application = options.application;
	config.resourceDirectory = options.resourceDirectory;
	config.renderer = options.renderer;
	config.recordingFile = options.recordingFile;
	config.replayFile = options.replayFile;
	if (!config.replayFile.empty()) {
		config.headless = SessionReplay(config.replayFile).header().settings.dedicated;
	}
	if (options.passwordFile) {
		config.join->password = readPasswordFile(*options.passwordFile);
	} else if (options.askPassword) {
		config.join->password = promptPassword("Password for " + config.join->host + ": ");
	}
	if (options.serverSettingsFile) {
		config.server = ServerSettings::loadFile(*options.serverSettingsFile);
		config.server->dedicated = true;
		config.headless = true;
	}
	return config;
}

void startDiagnostics() {
	diag::LoggerConfig config;
	config.logFilePath = "logs/bird.log";
	diag::Logger::get().init(config);
	diag::CrashHandler::install();
}

int runGame(ApplicationConfig config, ScriptComponent* script,
			const std::function<void()>& release) {
	ResourceManager::RESOURCE_PATH = config.resourceDirectory;
	Application app(std::move(config));
	const ServerSignalScope signals(app);
	int exitCode = EXIT_SUCCESS;
	try {
		app.init(script);
	} catch (const std::exception& e) {
		BIRD_LOG_FATAL("Engine", std::string("Unhandled exception: ") + e.what());
		exitCode = EXIT_FAILURE;
	}
	if (release) release();
	diag::Logger::get().shutdown();
	return exitCode;
}

}  // namespace bird
