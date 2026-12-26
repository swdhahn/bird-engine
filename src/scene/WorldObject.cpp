//
// Created by Seth Hahn on 11/30/22.
//

#include "WorldObject.h"

#include "../animation/AnimationSystem.h"
#include "../events/EventBus.h"
#include "../hotreload/EntityHandleRegistry.h"
#include "RemovalBan.h"
#include "Scene.h"

namespace bird {

WorldObject::~WorldObject() {
	// Unregister components from every engine system before they are
	// freed. A no-op when the object was already deinitialized. Qualified
	// call: derived parts are gone, and Scene deinitializes its children in
	// its own destructor.
	WorldObject::deinit();
	hotreload::EntityHandleRegistry::get().unregisterEntity(m_id);
	// Tweens hold raw pointers to their target; none may outlive it.
	if (ANIMATION_SYSTEM) ANIMATION_SYSTEM->cancelOwner(this);
	// Event listeners owned by this entity must never fire after destruction.
	if (EVENT_BUS) EVENT_BUS->unsubscribeByOwner(m_id);
}

WorldObject::WorldObject()
	: m_id(++s_uniqueIdentificationIndex),
	  m_uuid(UUID::generate()),
	  m_name(),
	  m_worldPosition(),
	  m_localPosition(),
	  m_scale(1),
	  m_worldRotation(glm::quat(1.0, 0.0, 0.0, 0.0)),
	  m_localRotation(glm::quat(1.0, 0.0, 0.0, 0.0)),
	  m_transformMatrix(1),
	  m_transformPosition(0.0),
	  m_parent(nullptr),
	  m_needsMatrixUpdate(true),
	  m_isInitiated(false),
	  m_ephemeral(false) {
	hotreload::EntityHandleRegistry::get().registerEntity(m_id, this);
}

void WorldObject::init(Scene* parent) {
	m_parent = parent;
	for (int i = 0; i < m_components.size(); i++) {
		m_components[i]->_init();
		m_components[i]->init();
	}
	m_isInitiated = true;
	if (m_needsMatrixUpdate) enqueueTransform();
}

void WorldObject::deinit() {
	if (!m_isInitiated) return;
	for (int i = 0; i < m_components.size(); i++) {
		m_components[i]->deinit();
		m_components[i]->_deinit();
	}
	if (EVENT_BUS) EVENT_BUS->unsubscribeByOwner(m_id);
	dequeueTransform();
	m_isInitiated = false;
}

bool WorldObject::isInitiated() const {
	return m_isInitiated;
}

bool WorldObject::isVisibleInHierarchy() const {
	for (const WorldObject* node = this; node != nullptr;
		 node = node->m_parent) {
		if (!node->m_visible) return false;
	}
	return true;
}

void WorldObject::setEphemeral(bool ephemeral) {
	m_ephemeral = ephemeral;
}

bool WorldObject::isEphemeral() const {
	return m_ephemeral;
}

const uint64_t& WorldObject::getID() const {
	return m_id;
}

bool WorldObject::operator==(const WorldObject& e) {
	return e.getID() == m_id;
}

const UUID& WorldObject::getUUID() const {
	return m_uuid;
}

void WorldObject::setUUID(const UUID& uuid) {
	m_uuid = uuid;
}

std::string WorldObject::getUUIDString() const {
	return m_uuid.toString();
}

void WorldObject::setUUIDString(const std::string& uuid) {
	m_uuid = UUID::fromString(uuid);
}

const std::string& WorldObject::getName() const {
	return m_name;
}

void WorldObject::setName(const std::string& name) {
	m_name = name;
}

void WorldObject::translate(const WorldVector3& delta) {
	m_worldPosition += delta;
	markTransformChanged();
}

void WorldObject::translateLocal(const Vector3& delta) {
	m_localPosition += delta;
	markTransformChanged();
}

void WorldObject::rotate(const Vector3& axis, const float& angle) {
	m_worldRotation = fromAngleAxis(angle, axis) * m_worldRotation;
	markTransformChanged();
}

void WorldObject::rotateLocal(const Vector3& axis, const float& angle) {
	m_localRotation = fromAngleAxis(angle, axis) * m_localRotation;
	markTransformChanged();
}

const WorldVector3& WorldObject::getWorldPosition() const {
	return m_worldPosition;
}

void WorldObject::setWorldPosition(WorldVector3 mWorldPosition) {
	m_worldPosition = mWorldPosition;
	markTransformChanged();
}

const Vector3& WorldObject::getLocalPosition() const {
	return m_localPosition;
}

void WorldObject::setLocalPosition(Vector3 mLocalPosition) {
	m_localPosition = mLocalPosition;
	markTransformChanged();
}

const Quaternion& WorldObject::getWorldRotation() const {
	return m_worldRotation;
}

void WorldObject::setWorldRotation(Quaternion mWorldRotation) {
	m_worldRotation = mWorldRotation;
	markTransformChanged();
}

const Quaternion& WorldObject::getLocalRotation() const {
	return m_localRotation;
}

void WorldObject::setLocalRotation(Quaternion mLocalRotation) {
	m_localRotation = mLocalRotation;
	markTransformChanged();
}

const Matrix4& WorldObject::getTransformMatrix() const {
	return m_transformMatrix;
}

void WorldObject::setTransformMatrix(Matrix4 transformMatrix) {
	m_transformMatrix = transformMatrix;
	m_transformPosition = WorldVector3(Vector3(transformMatrix[3]));
	// Kept by updateTransformationMatrix() until the transform next changes.
	m_matrixOverridden = true;
	m_needsMatrixUpdate = true;
	// Whatever follows the object by revision (culling bounds) must look again.
	m_transformRevision++;
	enqueueTransform();
	if (m_static) notifyStaticChanged();
}

Matrix4 WorldObject::getRenderMatrix(const WorldVector3& origin) const {
	Matrix4 model = m_transformMatrix;
	model[3] = Vector4(Vector3(m_transformPosition - origin), 1.0f);
	return model;
}

void WorldObject::_setRenderPose(const WorldVector3& position, const Quaternion& rotation) {
	Matrix4 model = glm::scale(glm::toMat4(rotation), m_scale);
	model[3] = Vector4(Vector3(position), 1.0f);
	// For this frame only: the next update rebuilds the matrix from the transform.
	m_transformMatrix = model;
	m_transformPosition = position;
	m_needsMatrixUpdate = true;
	enqueueTransform();
}

void WorldObject::updateTransformationMatrix() {
	if (!m_matrixOverridden) {
		updateTransformMatrix(this, &m_transformMatrix);
		m_transformPosition = m_worldPosition + m_localPosition;
	}
	m_needsMatrixUpdate = false;
}

bool WorldObject::needsMatrixUpdate() const {
	return m_needsMatrixUpdate;
}

const Vector3& WorldObject::getScale() const {
	return m_scale;
}

void WorldObject::setScale(Vector3 scale) {
	m_scale = scale;
	markTransformChanged();
}

namespace {

// Defined out of line: with -Bsymbolic, an inline static member would be
// duplicated by copy relocation in executables, which would then read a
// counter the engine never writes.
uint64_t s_staticEpoch = 0;

/** Live objects whose matrix is stale. Entries hold their own index. */
std::vector<WorldObject*>& dirtyTransforms() {
	// Never destroyed: objects with static storage may outlive any order.
	static auto* list = new std::vector<WorldObject*>();
	return *list;
}

}  // namespace

void WorldObject::enqueueTransform() {
	if (!m_isInitiated || m_dirtyIndex != kNotQueued) return;
	m_dirtyIndex = static_cast<uint32_t>(dirtyTransforms().size());
	dirtyTransforms().push_back(this);
}

void WorldObject::dequeueTransform() {
	if (m_dirtyIndex == kNotQueued) return;
	std::vector<WorldObject*>& list = dirtyTransforms();
	list[m_dirtyIndex] = list.back();
	list[m_dirtyIndex]->m_dirtyIndex = m_dirtyIndex;
	list.pop_back();
	m_dirtyIndex = kNotQueued;
}

void WorldObject::_updateDirtyTransforms() {
	std::vector<WorldObject*>& list = dirtyTransforms();
	for (WorldObject* object : list) {
		object->m_dirtyIndex = kNotQueued;
		// Already false when something refreshed the matrix by hand.
		if (object->m_needsMatrixUpdate) object->updateTransformationMatrix();
	}
	list.clear();
}

uint64_t WorldObject::staticEpoch() {
	return s_staticEpoch;
}

void WorldObject::markTransformChanged() {
	m_matrixOverridden = false;
	m_needsMatrixUpdate = true;
	m_transformRevision++;
	enqueueTransform();
	if (m_static) notifyStaticChanged();
}

void WorldObject::notifyStaticChanged() {
	s_staticEpoch++;
	if (!m_isInitiated) return;
	for (auto& component : m_components) component->_onStaticHostChanged();
}

void WorldObject::setStatic(bool isStatic) {
	if (m_static == isStatic) return;
	m_static = isStatic;
	notifyStaticChanged();
}

uint64_t WorldObject::getTransformRevision() const {
	return m_transformRevision;
}

std::vector<_own<Component>>& WorldObject::getComponents() {
	return m_components;
}

void WorldObject::addComponent(_own<Component> component) {
	Component* c = component.get();
	m_components.emplace_back(_mv(component));
	m_componentRevision++;
	c->setWorldObject(this);
	if (m_isInitiated) {
		c->_init();
		c->init();
		if (m_static) notifyStaticChanged();
	}
}

void WorldObject::removeComponent(Component* component) {
	RemovalBan::check();
	if (m_isInitiated) {
		component->deinit();
		component->_deinit();
	}
	m_components.erase(std::remove_if(m_components.begin(), m_components.end(),
									  [&](_own<Component>& comp) {
										  return (component == comp.get());
									  }),
					   m_components.end());
	m_componentRevision++;
	if (m_static) notifyStaticChanged();
}

Scene* WorldObject::getParent() {
	return m_parent;
}

}  // namespace bird
