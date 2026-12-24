#include "DartRuntime.h"

#include <dart_api.h>
#include <dart_dll.h>

#include <atomic>
#include <filesystem>
#include <iostream>

#include "DartEventBridge.h"
#include "DartNetBridge.h"
#include "DartScriptComponent.h"
#include "ScriptThread.h"
#include "../diagnostics/Logger.h"

namespace fs = std::filesystem;

namespace bird {

namespace {

/** Messages for the isolate that pumpMessages() has yet to handle. */
std::atomic<int> waitingMessages{0};

/** Called on arbitrary threads. */
void noteMessage(Dart_Isolate) {
	waitingMessages.fetch_add(1);
}

/** Drops every pointer into an isolate that is about to end. */
void releaseCallbacks() {
	bird_events_unregister_callbacks();
	bird_DartScript_setFactory(nullptr);
	resetDartNetCallbacks();
}

}  // namespace

DartRuntime::~DartRuntime() {
	shutdown();
}

bool DartRuntime::init(bool startServiceIsolate, int servicePort) {
	if (m_vmInitialized) return true;

	DartDllConfig config;
	config.start_service_isolate = startServiceIsolate;
	// The library starts the service whatever the flag says; only a negative
	// port keeps that service from listening.
	config.service_port = startServiceIsolate ? servicePort : -1;

	if (!DartDll_Initialize(config)) {
		m_lastError = "DartDll_Initialize failed";
		std::cerr << "[DartRuntime] " << m_lastError << std::endl;
		return false;
	}
	m_vmInitialized = true;
	return true;
}

std::string DartRuntime::findPackageConfig(const std::string& scriptPath) {
	std::error_code ec;
	fs::path dir = fs::weakly_canonical(fs::path(scriptPath), ec).parent_path();
	while (!dir.empty()) {
		fs::path candidate = dir / ".dart_tool" / "package_config.json";
		if (fs::exists(candidate, ec)) {
			return candidate.string();
		}
		fs::path parent = dir.parent_path();
		if (parent == dir) break;
		dir = parent;
	}
	return "";
}

bool DartRuntime::checkHandleError(Dart_Handle handle,
								   const std::string& context) {
	if (Dart_IsError(handle)) {
		const char* err = Dart_GetError(handle);
		std::string detail = err ? err : "unknown Dart error";

		if (Dart_IsUnhandledExceptionError(handle)) {
			Dart_Handle exc = Dart_ErrorGetException(handle);
			Dart_Handle st = Dart_ErrorGetStackTrace(handle);
			if (!Dart_IsError(exc) && !Dart_IsNull(exc)) {
				Dart_Handle excStr = Dart_ToString(exc);
				const char* cstr = nullptr;
				if (!Dart_IsError(excStr) &&
					!Dart_IsError(Dart_StringToCString(excStr, &cstr)) &&
					cstr) {
					detail = cstr;
				}
			}
			if (!Dart_IsError(st) && !Dart_IsNull(st)) {
				Dart_Handle stStr = Dart_ToString(st);
				const char* cstr = nullptr;
				if (!Dart_IsError(stStr) &&
					!Dart_IsError(Dart_StringToCString(stStr, &cstr)) &&
					cstr && cstr[0] != '\0') {
					detail += "\n";
					detail += cstr;
				}
			}
		}

		m_lastError = context + ": " + detail;
		BIRD_LOG_ERROR("Dart", m_lastError);
		return false;
	}
	return true;
}

bool DartRuntime::loadScript(const std::string& scriptPath,
							 const std::string& packageConfigPath) {
	if (!m_vmInitialized && !init()) return false;
	claimScriptThread();

	if (m_isolate != nullptr) {
		releaseCallbacks();
		Dart_EnterIsolate(m_isolate);
		if (m_rootLibrary != nullptr) {
			Dart_DeletePersistentHandle(m_rootLibrary);
			m_rootLibrary = nullptr;
		}
		Dart_ShutdownIsolate();
		m_isolate = nullptr;
	}

	std::string pkgCfg = packageConfigPath.empty()
							 ? findPackageConfig(scriptPath)
							 : packageConfigPath;
	const char* pkgPtr = pkgCfg.empty() ? nullptr : pkgCfg.c_str();

	m_isolate = DartDll_LoadScript(scriptPath.c_str(), pkgPtr, nullptr);
	if (m_isolate == nullptr) {
		m_lastError = "DartDll_LoadScript failed for: " + scriptPath;
		std::cerr << "[DartRuntime] " << m_lastError << std::endl;
		return false;
	}

	Dart_EnterIsolate(m_isolate);
	// Otherwise a thread of the virtual machine would run script code beside this one.
	waitingMessages = 0;
	Dart_SetMessageNotifyCallback(noteMessage);
	Dart_EnterScope();
	Dart_Handle rootLib = Dart_RootLibrary();
	bool ok = checkHandleError(rootLib, "Dart_RootLibrary");
	if (ok) {
		m_rootLibrary = Dart_NewPersistentHandle(rootLib);
	}
	Dart_ExitScope();
	Dart_ExitIsolate();
	return ok;
}

bool DartRuntime::runMain() {
	if (!m_isolate || !m_rootLibrary) {
		m_lastError = "No Dart script loaded";
		return false;
	}

	Dart_EnterIsolate(m_isolate);
	Dart_EnterScope();
	Dart_Handle rootLib = Dart_HandleFromPersistent(m_rootLibrary);
	Dart_Handle res = DartDll_RunMain(rootLib);
	bool ok = checkHandleError(res, "DartDll_RunMain");
	if (ok) {
		Dart_Handle drainRes = DartDll_DrainMicrotaskQueue();
		ok = checkHandleError(drainRes, "DartDll_DrainMicrotaskQueue");
	}
	Dart_ExitScope();
	Dart_ExitIsolate();
	return ok;
}

bool DartRuntime::invokeTopLevelPtr(const std::string& fnName, void* ptrArg,
									bool optional) {
	if (!m_isolate || !m_rootLibrary) {
		m_lastError = "No Dart script loaded";
		return false;
	}

	Dart_EnterIsolate(m_isolate);
	Dart_EnterScope();
	Dart_Handle rootLib = Dart_HandleFromPersistent(m_rootLibrary);
	Dart_Handle name = Dart_NewStringFromCString(fnName.c_str());

	// Check if the function exists when marked optional.
	if (optional) {
		Dart_Handle lookup = Dart_GetField(rootLib, name);
		if (Dart_IsError(lookup)) {
			Dart_ExitScope();
			Dart_ExitIsolate();
			return true;
		}
	}

	Dart_Handle args[1] = {
		Dart_NewInteger(reinterpret_cast<intptr_t>(ptrArg))};
	Dart_Handle res = Dart_Invoke(rootLib, name, 1, args);
	bool ok = checkHandleError(res, "Dart_Invoke(" + fnName + ")");
	if (ok) {
		Dart_Handle drainRes = DartDll_DrainMicrotaskQueue();
		ok = checkHandleError(drainRes, "DartDll_DrainMicrotaskQueue");
	}
	Dart_ExitScope();
	Dart_ExitIsolate();
	return ok;
}

bool DartRuntime::invokeTopLevelVoid(const std::string& fnName, bool optional) {
	if (!m_isolate || !m_rootLibrary) {
		m_lastError = "No Dart script loaded";
		return false;
	}

	Dart_EnterIsolate(m_isolate);
	Dart_EnterScope();
	Dart_Handle rootLib = Dart_HandleFromPersistent(m_rootLibrary);
	Dart_Handle name = Dart_NewStringFromCString(fnName.c_str());

	if (optional) {
		Dart_Handle lookup = Dart_GetField(rootLib, name);
		if (Dart_IsError(lookup)) {
			Dart_ExitScope();
			Dart_ExitIsolate();
			return true;
		}
	}

	Dart_Handle res = Dart_Invoke(rootLib, name, 0, nullptr);
	bool ok = checkHandleError(res, "Dart_Invoke(" + fnName + ")");
	if (ok) {
		Dart_Handle drainRes = DartDll_DrainMicrotaskQueue();
		ok = checkHandleError(drainRes, "DartDll_DrainMicrotaskQueue");
	}
	Dart_ExitScope();
	Dart_ExitIsolate();
	return ok;
}

void DartRuntime::pumpMessages() {
	destroyDeferred();
	if (!m_isolate) return;
	Dart_EnterIsolate(m_isolate);
	Dart_EnterScope();
	// Messages that arrive meanwhile wait for the next frame, so none can stall this one.
	for (int count = waitingMessages.exchange(0); count > 0; count--) {
		checkHandleError(Dart_HandleMessage(), "Asynchronous code");
	}
	checkHandleError(DartDll_DrainMicrotaskQueue(), "Asynchronous code");
	Dart_ExitScope();
	Dart_ExitIsolate();
}

bool DartRuntime::notifyHotReload() {
	return invokeTopLevelVoid("onHotReload", /*optional=*/true);
}

void DartRuntime::shutdown() {
	if (m_isolate != nullptr) {
		releaseCallbacks();
		Dart_EnterIsolate(m_isolate);
		if (m_rootLibrary != nullptr) {
			Dart_DeletePersistentHandle(m_rootLibrary);
			m_rootLibrary = nullptr;
		}
		Dart_ShutdownIsolate();
		m_isolate = nullptr;
	}
	if (m_vmInitialized) {
		DartDll_Shutdown();
		m_vmInitialized = false;
		// Objects still deferred are left to the end of the process: the window
		// is gone by now, and with it the graphics context they would need.
	}
}

}  // namespace bird
