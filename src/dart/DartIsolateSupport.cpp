#include "DartIsolateSupport.h"

#include <atomic>

#include "DartEventBridge.h"
#include "DartNetBridge.h"
#include "DartScriptComponent.h"
#include "../diagnostics/Logger.h"

namespace bird {

namespace {

/** Messages for the isolate that handleDartMessages() has yet to handle. */
std::atomic<int> waitingMessages{0};

/** Called on arbitrary threads. */
void noteMessage(Dart_Isolate) {
	waitingMessages.fetch_add(1);
}

/** The text of a Dart object, or an empty string. */
std::string textOf(Dart_Handle object) {
	if (Dart_IsError(object) || Dart_IsNull(object)) return "";
	const Dart_Handle string = Dart_ToString(object);
	const char* text = nullptr;
	if (Dart_IsError(string) || Dart_IsError(Dart_StringToCString(string, &text))) return "";
	return text ? text : "";
}

}  // namespace

std::string describeDartError(Dart_Handle handle) {
	const char* message = Dart_GetError(handle);
	const std::string fallback = message ? message : "unknown Dart error";
	if (!Dart_IsUnhandledExceptionError(handle)) return fallback;
	const std::string exception = textOf(Dart_ErrorGetException(handle));
	const std::string trace = textOf(Dart_ErrorGetStackTrace(handle));
	return (exception.empty() ? fallback : exception) + (trace.empty() ? "" : "\n" + trace);
}

void claimDartMessages() {
	waitingMessages = 0;
	Dart_SetMessageNotifyCallback(noteMessage);
}

void handleDartMessages() {
	for (int count = waitingMessages.exchange(0); count > 0; count--) {
		const Dart_Handle result = Dart_HandleMessage();
		if (Dart_IsError(result)) {
			BIRD_LOG_ERROR("Dart", "Asynchronous code: " + describeDartError(result));
		}
	}
}

void releaseDartCallbacks() {
	bird_events_unregister_callbacks();
	bird_DartScript_setFactory(nullptr);
	resetDartNetCallbacks();
}

}  // namespace bird
