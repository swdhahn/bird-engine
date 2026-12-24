#ifndef BIRD_DART_ISOLATE_SCOPE_H
#define BIRD_DART_ISOLATE_SCOPE_H

#include <dart_api.h>

namespace bird {

/** Enters an isolate for a callback into Dart, unless one is already current. */
class DartIsolateScope {
   public:
	explicit DartIsolateScope(Dart_Isolate isolate) {
		if (isolate != nullptr && Dart_CurrentIsolate() == nullptr) {
			Dart_EnterIsolate(isolate);
			m_entered = true;
		}
	}
	~DartIsolateScope() {
		if (m_entered) Dart_ExitIsolate();
	}
	DartIsolateScope(const DartIsolateScope&) = delete;
	DartIsolateScope& operator=(const DartIsolateScope&) = delete;

   private:
	bool m_entered = false;
};

}  // namespace bird

#endif	// BIRD_DART_ISOLATE_SCOPE_H
