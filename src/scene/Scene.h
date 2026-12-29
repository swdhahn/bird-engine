//
// Created by Seth Hahn on 11/17/22.
//

#ifndef BIRD_SCENE_H
#define BIRD_SCENE_H

#include <memory>
#include <vector>

#include "../navigation/NavWorld.h"
#include "../physics/PhysicsWorld.h"
#include "SpatialPartition.h"
#include "SpatialPartitionSettings.h"
#include "WorldObject.h"

namespace bird {

class FoliageSystem;

/**
 * Container and spatial grouping node for entities in the scene tree.
 *
 * Inherits from WorldObject and owns child WorldObject instances via unique
 * pointers (_own<WorldObject>). Can contain nested Scene subtrees. The
 * Application recursively traverses scenes via Application::processScene()
 * to resolve transform matrices and render geometry.
 */
class Scene : public WorldObject {
	BIRD_OBJECT(SCENE)
   public:
	Scene();
	~Scene() override;

	/** Initializes this scene's components, then every child not yet initialized. */
	void init(Scene* parent) override;

	/** Deinitializes every child (recursively for sub-scenes), then itself. */
	void deinit() override;

	/**
	 * Takes ownership of a child entity and associates it with this Scene.
	 *
	 * Initializes the child with this scene as parent, or leaves that to
	 * init() while children are deferred (see _deferChildren). In a running
	 * application, a scene that has not been added to the scene tree yet also
	 * defers them: its children initialize when it is attached, so they join
	 * the tree's physics and navigation worlds. If the child is also
	 * a Scene (getType() == SCENE), it is also tracked in getChildrenScenes().
	 *
	 * @param worldObject Unique pointer to the entity being added.
	 */
	void addChild(_own<WorldObject> worldObject);

	/**
	 * Deinitializes and removes a child entity from this scene.
	 *
	 * @param worldObject Raw pointer to the child to be destroyed.
	 */
	void removeChild(WorldObject* worldObject);

	/**
	 * Deinitializes a child and hands its ownership back, so the object can
	 * be added to another scene (its physics body is rebuilt there).
	 *
	 * @param worldObject Raw pointer to a direct child of this scene.
	 * @return The detached object.
	 * @throws std::invalid_argument when worldObject is not a direct child.
	 * @throws std::logic_error while a multiplayer correction repeats past steps.
	 */
	_own<WorldObject> detachChild(WorldObject* worldObject);

	/**
	 * Marks a scene still being assembled: children added now initialize when
	 * the scene itself does, instead of creating physics and navigation worlds
	 * for a scene that is about to join another.
	 */
	BIRD_NO_EXPORT void _deferChildren() {
		m_childrenDeferred = true;
	}

	std::vector<_own<WorldObject>>& getChildren();
	std::vector<Scene*>& getChildrenScenes();

	/**
	 * Gives this scene its own isolated physics simulation. Bodies in this
	 * scene and its sub-scenes (down to the next scene owning a world) live
	 * there and never interact with bodies of other worlds. Call before
	 * adding bodies.
	 *
	 * @throws std::logic_error when this scene already owns a world or no
	 *         PhysicsServer exists.
	 */
	PhysicsWorld* createPhysicsWorld(const PhysicsWorldSettings& settings = {});

	/**
	 * The world bodies in this scene belong to: this scene's own world, else
	 * the nearest ancestor's. The root scene creates a default world lazily,
	 * so ordinary games never call createPhysicsWorld().
	 *
	 * @throws std::logic_error when a world must be created and no
	 *         PhysicsServer exists.
	 */
	PhysicsWorld* getPhysicsWorld();

	/** True when this scene owns a world (rather than using an ancestor's). */
	bool ownsPhysicsWorld() const;

	/**
	 * Gives this scene its own isolated navigation world (NavMesh + Detour Crowd).
	 * NavAgents in this scene and its sub-scenes (down to the next scene owning a
	 * NavWorld) use this world. Call before adding NavAgent components.
	 *
	 * @param settings Crowd capacity and maximum agent radius.
	 * @return Pointer to the newly created NavWorld owned by this scene.
	 * @throws std::logic_error when this scene already owns a NavWorld or no
	 *         NavServer exists.
	 */
	NavWorld* createNavWorld(const NavWorldSettings& settings = {});

	/**
	 * Returns the NavWorld for this scene: this scene's own world, else the
	 * nearest ancestor's. The root scene creates a default NavWorld lazily.
	 *
	 * @return Pointer to the active NavWorld.
	 * @throws std::logic_error when a world must be created and no NavServer exists.
	 */
	NavWorld* getNavWorld();

	/** True when this scene owns a NavWorld (rather than using an ancestor's). */
	bool ownsNavWorld() const;

	/**
	 * Chooses the spatial structure this scene indexes its renderables with
	 * (and that of its sub-scenes, down to the next scene that chooses its
	 * own). Rebuilding moves every mesh already indexed into the new
	 * structure, at O(meshes in the subtree), so call it early when you can.
	 *
	 * @throws std::invalid_argument when the settings are out of range.
	 */
	void setSpatialPartitionSettings(const SpatialPartitionSettings& settings);

	/**
	 * Settings of the partition this scene's meshes use: its own, else the
	 * nearest ancestor's (the root creates a default hashed grid lazily).
	 */
	SpatialPartitionSettings getSpatialPartitionSettings();

	/** True when this scene owns a partition (rather than using an ancestor's). */
	bool ownsSpatialPartition() const;

	/** Meshes indexed in the partition this scene uses. */
	uint32_t getSpatialProxyCount();

	/** Non-empty cells of the partition this scene uses (0 for a flat partition). */
	uint32_t getSpatialCellCount();

	/**
	 * The partition this scene's meshes use: its own, else the nearest
	 * ancestor's. The root scene creates a default one lazily.
	 */
	BIRD_NO_EXPORT SpatialPartition* getSpatialPartition();

	/**
	 * The first FoliageSystem component on this scene object, or null.
	 * Attach one with addComponent(FoliageSystem()).
	 */
	FoliageSystem* getFoliageSystem();

   protected:
	// Declared before m_children so children (and their bodies/agents) are
	// destroyed while the worlds are still alive.
	_own<PhysicsWorld> m_physicsWorld;
	_own<NavWorld> m_navWorld;
	std::unique_ptr<SpatialPartition> m_spatialPartition;
	std::vector<_own<WorldObject>> m_children;
	bool m_childrenDeferred = false;
	/** True when a child added now must wait for init(). */
	bool defersChildren() const;
	std::vector<Scene*> m_childrenScenes;
};

}  // namespace bird

#endif	// BIRD_SCENE_H
