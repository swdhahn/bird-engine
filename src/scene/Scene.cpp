//
// Created by Seth Hahn on 11/17/22.
//

#include "Scene.h"

#include "RemovalBan.h"

#include <algorithm>
#include <memory>
#include <stdexcept>

#include "../Application.h"
#include "../foliage/FoliageSystem.h"
#include "../navigation/NavServer.h"
#include "../physics/PhysicsServer.h"
#include "../renders/GraphicsPipeline.h"
#include "Camera.h"
#include "components/MeshComponent.h"

namespace bird {

Scene::Scene() : WorldObject(), m_childrenScenes(), m_children() {}

Scene::~Scene() {
	// A scene destroyed while live (a dropped sub-scene, a level swap) must
	// unregister its children from the renderer, physics and scripts first;
	// otherwise those systems keep pointers into freed objects (issue #27).
	// The scene's own physics world dies with the scene, so its removals stay
	// silent: event callbacks may reference state that no longer exists.
	if (m_physicsWorld) m_physicsWorld->_beginTeardown();
	Scene::deinit();
}

void Scene::init(Scene* parent) {
	WorldObject::init(parent);
	m_childrenDeferred = false;
	// By index: initializing a child may add siblings (terrain chunks do).
	for (size_t i = 0; i < m_children.size(); i++) {
		if (!m_children[i]->isInitiated()) m_children[i]->init(this);
	}
}

void Scene::deinit() {
	// A child may remove siblings meanwhile, such as objects it drew for itself.
	// Stepping back by their number skips nobody; a second deinit() does nothing.
	for (size_t i = 0; i < m_children.size();) {
		const size_t before = m_children.size();
		m_children[i]->deinit();
		const size_t removed = before - std::min(before, m_children.size());
		i = i + 1 - std::min(i + 1, removed);
	}
	WorldObject::deinit();
}

void Scene::addChild(_own<WorldObject> worldObject) {
	WorldObject* world = worldObject.get();
	if (world->getType() == SCENE) {
		m_childrenScenes.push_back((Scene*)world);
	}
	m_children.push_back(_mv(worldObject));
	if (!defersChildren()) world->init(this);
}

bool Scene::defersChildren() const {
	if (m_childrenDeferred) return true;
	// A scene that is not yet part of the running application's tree would be
	// taken for a root: its children would create physics and navigation worlds
	// of their own and stay in them once the scene joins the real tree. They
	// wait for init() instead, which runs when the scene is attached.
	const Scene* root = APPLICATION != nullptr ? APPLICATION->getRootScene() : nullptr;
	return root != nullptr && root != this && !isInitiated() && m_parent == nullptr;
}

_own<WorldObject> Scene::detachChild(WorldObject* worldObject) {
	// Searched from the back: objects created at run time are the ones that
	// come and go. Erasing keeps the children's order, which saves rely on.
	const auto find = [this, worldObject] {
		return std::find_if(m_children.rbegin(), m_children.rend(),
				[worldObject](const _own<WorldObject>& childPtr) {
					return childPtr.get() == worldObject;
				});
	};
	if (find() == m_children.rend()) {
		throw std::invalid_argument("Scene::detachChild: not a child of this scene");
	}
	RemovalBan::check();
	// Deinitialize while still attached, so components can reach the scene.
	worldObject->deinit();
	// deinit() may add or remove siblings (terrain chunks do), so look again.
	const auto it = std::prev(find().base());
	_own<WorldObject> owned = _mv(*it);
	m_children.erase(it);
	if (worldObject->getType() == SCENE) {
		m_childrenScenes.erase(
			std::remove(m_childrenScenes.begin(), m_childrenScenes.end(),
						(Scene*)worldObject),
			m_childrenScenes.end());
	}
	return owned;
}

void Scene::removeChild(WorldObject* worldObject) {
	detachChild(worldObject);
}

std::vector<_own<WorldObject>>& Scene::getChildren() {
	return m_children;
}

std::vector<Scene*>& Scene::getChildrenScenes() {
	return m_childrenScenes;
}

PhysicsWorld* Scene::createPhysicsWorld(const PhysicsWorldSettings& settings) {
	if (m_physicsWorld) {
		throw std::logic_error("Scene::createPhysicsWorld: scene already owns a world");
	}
	PhysicsServer* server = PhysicsServer::get();
	if (server == nullptr) {
		throw std::logic_error("Scene::createPhysicsWorld: no PhysicsServer exists");
	}
	m_physicsWorld = _own_mk<PhysicsWorld>(*server, settings);
	return m_physicsWorld.get();
}

PhysicsWorld* Scene::getPhysicsWorld() {
	for (Scene* scene = this; scene != nullptr; scene = scene->getParent()) {
		if (scene->m_physicsWorld) return scene->m_physicsWorld.get();
		if (scene->getParent() == nullptr) return scene->createPhysicsWorld();
	}
	return nullptr;	 // unreachable: the loop always reaches the root
}

bool Scene::ownsPhysicsWorld() const {
	return m_physicsWorld != nullptr;
}

NavWorld* Scene::createNavWorld(const NavWorldSettings& settings) {
	if (m_navWorld) {
		throw std::logic_error("Scene::createNavWorld: scene already owns a NavWorld");
	}
	NavServer* server = NavServer::get();
	if (server == nullptr) {
		throw std::logic_error("Scene::createNavWorld: no NavServer exists");
	}
	m_navWorld = _own_mk<NavWorld>(*server, settings);
	return m_navWorld.get();
}

NavWorld* Scene::getNavWorld() {
	for (Scene* scene = this; scene != nullptr; scene = scene->getParent()) {
		if (scene->m_navWorld) return scene->m_navWorld.get();
		if (scene->getParent() == nullptr) return scene->createNavWorld();
	}
	return nullptr;	 // unreachable: the loop always reaches the root
}

bool Scene::ownsNavWorld() const {
	return m_navWorld != nullptr;
}

namespace {

/**
 * Collects the mesh components of a subtree that index into the partition
 * the subtree's root uses: stops at sub-scenes owning their own partition.
 */
void collectPartitionedMeshes(Scene* scene, bool isRoot, std::vector<MeshComponent*>& out) {
	if (!isRoot && scene->ownsSpatialPartition()) return;
	auto collectFrom = [&out](WorldObject* object) {
		for (auto& component : object->getComponents()) {
			if (auto* mesh = dynamic_cast<MeshComponent*>(component.get())) out.push_back(mesh);
		}
	};
	collectFrom(scene);
	for (auto& child : scene->getChildren()) {
		if (auto* sub = dynamic_cast<Scene*>(child.get())) {
			collectPartitionedMeshes(sub, false, out);
		} else {
			collectFrom(child.get());
		}
	}
}

}  // namespace

void Scene::setSpatialPartitionSettings(const SpatialPartitionSettings& settings) {
	std::unique_ptr<SpatialPartition> replacement = SpatialPartition::create(settings);
	std::vector<MeshComponent*> meshes;
	collectPartitionedMeshes(this, true, meshes);
	// Detach every proxy first: the old partition may be this scene's own
	// (about to be destroyed) or an ancestor's (kept for other meshes).
	// The pipeline counts meshes per partition, so it must do the removal.
	GraphicsPipeline* pipeline = APPLICATION ? APPLICATION->getGraphicsPipeline() : nullptr;
	if (pipeline != nullptr) {
		for (MeshComponent* mesh : meshes) pipeline->_detachSpatialProxy(mesh);
	}
	m_spatialPartition = std::move(replacement);
	if (pipeline != nullptr) {
		for (MeshComponent* mesh : meshes) pipeline->_requeueSpatialProxy(mesh);
	}
}

SpatialPartition* Scene::getSpatialPartition() {
	for (Scene* scene = this; scene != nullptr; scene = scene->getParent()) {
		if (scene->m_spatialPartition) return scene->m_spatialPartition.get();
		if (scene->getParent() == nullptr) {
			scene->m_spatialPartition = SpatialPartition::create(SpatialPartitionSettings{});
			return scene->m_spatialPartition.get();
		}
	}
	return nullptr;	 // unreachable: the loop always reaches the root
}

SpatialPartitionSettings Scene::getSpatialPartitionSettings() {
	return getSpatialPartition()->getSettings();
}

bool Scene::ownsSpatialPartition() const {
	return m_spatialPartition != nullptr;
}

uint32_t Scene::getSpatialProxyCount() {
	return getSpatialPartition()->getProxyCount();
}

uint32_t Scene::getSpatialCellCount() {
	return getSpatialPartition()->getCellCount();
}

FoliageSystem* Scene::getFoliageSystem() {
	for (auto& component : getComponents()) {
		if (auto* foliage = dynamic_cast<FoliageSystem*>(component.get())) return foliage;
	}
	return nullptr;
}

}  // namespace bird
