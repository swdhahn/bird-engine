#ifndef BIRD_REMOVALBAN_H
#define BIRD_REMOVALBAN_H

namespace bird {

/**
 * Engine-internal: while one exists, no scene gives up a child and no object a
 * component, because the engine holds references to them across game code.
 * Main thread only.
 */
class RemovalBan {
   public:
	RemovalBan();
	~RemovalBan();
	RemovalBan(const RemovalBan&) = delete;
	RemovalBan& operator=(const RemovalBan&) = delete;

	/** @throws std::logic_error while a ban exists. */
	static void check();
};

}  // namespace bird

#endif	// BIRD_REMOVALBAN_H
