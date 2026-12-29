#ifndef BIRD_DART_ISOLATE_SUPPORT_H
#define BIRD_DART_ISOLATE_SUPPORT_H

#include <dart_api.h>

#include <string>

namespace bird {

/** The error in `handle`, with its stack trace if it has one. Needs a current isolate and scope. */
std::string describeDartError(Dart_Handle handle);

/**
 * Leaves the messages of the current isolate to handleDartMessages(). Otherwise
 * a thread of the virtual machine would run script code beside this one.
 */
void claimDartMessages();

/**
 * Handles the messages that have arrived for the current isolate, and logs
 * errors. Messages that arrive meanwhile wait for the next call. Needs a
 * current scope.
 */
void handleDartMessages();

/** Drops every pointer into an isolate that is about to end. */
void releaseDartCallbacks();

}  // namespace bird

#endif	// BIRD_DART_ISOLATE_SUPPORT_H
