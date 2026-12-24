#ifndef BIRD_PHYSICSREPLAY_H
#define BIRD_PHYSICSREPLAY_H

#include <memory>

namespace bird {

class RigidBodyComponent;

/**
 * Engine-internal: repeats past steps of one dynamic body, which multiplayer
 * needs to correct a wrong prediction. For the lifetime of this object, all
 * other bodies stand still like walls, characters do not move, and contacts
 * are not reported. Afterwards, the others continue as if nothing happened.
 *
 * Costs O(active bodies + bodies within reach + contacts) once, and one
 * simulation of a single body for each step.
 */
class PhysicsReplay {
   public:
	/**
	 * @param body In a world and dynamic. Restore its state beforehand.
	 * @param reach How far the body might travel meanwhile (m). Sleeping
	 *              bodies farther away could be pushed.
	 * @throws std::logic_error for a body that is not dynamic or not in a world.
	 */
	PhysicsReplay(RigidBodyComponent& body, float reach);
	~PhysicsReplay();
	PhysicsReplay(const PhysicsReplay&) = delete;
	PhysicsReplay& operator=(const PhysicsReplay&) = delete;

	/** Simulates one step and writes the pose to the object. */
	void step(float fixedDelta);

   private:
	struct Native;
	std::unique_ptr<Native> m_native;
	RigidBodyComponent& m_body;
};

}  // namespace bird

#endif	// !BIRD_PHYSICSREPLAY_H
