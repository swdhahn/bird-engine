#include "ObjectCellLoader.h"

#include <filesystem>
#include <stdexcept>
#include <vector>

#include "../diagnostics/Logger.h"
#include "../hotreload/EntityHandleRegistry.h"
#include "../physics/RigidBodyComponent.h"
#include "../platform/VFS.h"
#include "../scene/Scene.h"
#include "../serialization/JsonArchive.h"
#include "../serialization/PrefabManager.h"
#include "../serialization/SceneSerializer.h"
#include "../util/ResourceManager.h"
#include "WorldManifest.h"

namespace bird {

namespace {

constexpr const char* kSceneFormat = "bird_scene";

RigidBodyComponent* movingBody(WorldObject& object) {
	for (auto& component : object.getComponents()) {
		auto* body = dynamic_cast<RigidBodyComponent*>(component.get());
		if (body != nullptr && body->isInWorld() &&
				body->getSettings().motionType == MotionType::Dynamic) {
			return body;
		}
	}
	return nullptr;
}

void moveObject(WorldObject& object, Scene& from, Scene& to) {
	RigidBodyComponent* body = movingBody(object);
	const Vector3 linear = body ? body->getLinearVelocity() : Vector3(0.0f);
	const Vector3 angular = body ? body->getAngularVelocity() : Vector3(0.0f);
	to.addChild(from.detachChild(&object));
	if (body != nullptr && body->isInWorld()) {
		body->setLinearVelocity(linear);
		body->setAngularVelocity(angular);
	}
}

/** Reads the models a cell mentions, so the main thread does not wait for the disk. */
void prefetchModels(const JsonValue& value, const CancellationToken& token) {
	if (token.isCancelled()) return;
	if (value.isArray()) {
		for (const JsonValue& element : value.asArray()) prefetchModels(element, token);
	} else if (value.isObject()) {
		for (const auto& [key, member] : value.asObject()) {
			if ((key == "assetPath" || key == "shapeModel") && member.isString()) {
				if (!member.asString().empty()) RESOURCE_MANAGER->prefetchModel(member.asString());
			} else {
				prefetchModels(member, token);
			}
		}
	}
}

class ObjectContent : public CellContent {
   public:
	ObjectContent(const CellCoord& coord, JsonValue objects, std::string directory,
			std::shared_ptr<ObjectResidents> residents)
		: m_coord(coord), m_objects(std::move(objects)), m_residents(std::move(residents)) {
		m_context.assetDirectory = std::move(directory);
	}

	bool activate(Scene& cell) override {
		m_residents->scenes[m_coord] = &cell;
		if (m_next < m_objects.size()) addNext(cell);
		if (m_next < m_objects.size()) return false;
		m_objects = JsonValue();
		m_next = 0;
		return true;
	}

	void deactivate(Scene& cell) override {
		m_residents->releaseCell(m_coord, cell);
	}

   private:
	void addNext(Scene& cell) {
		const JsonValue& stored = m_objects.asArray()[m_next++];
		try {
			// One damaged object must not cost the player the rest of the cell.
			JsonReadArchive archive(stored);
			m_context.prefabManager = PrefabManager::get();
			archive.setContext(&m_context);
			UUID id = UUID::nil();
			if (archive.field("uuid", id) && m_residents->isAlive(id)) return;
			_own<WorldObject> object = SceneSerializer::deserializeEntity(archive);
			if (!object) throw std::runtime_error("unknown prefab");
			m_residents->remember(*object);
			cell.addChild(std::move(object));
		} catch (const std::exception& error) {
			BIRD_LOG_ERROR("World", "Skipped object " + std::to_string(m_next - 1) + " of cell " +
											std::to_string(m_coord.x) + "," +
											std::to_string(m_coord.z) + ": " + error.what());
		}
	}

	CellCoord m_coord;
	JsonValue m_objects;
	size_t m_next = 0;
	SerializationContext m_context;
	std::shared_ptr<ObjectResidents> m_residents;
};

}  // namespace

bool ObjectResidents::isAlive(const UUID& id) const {
	const auto found = m_entities.find(id);
	return found != m_entities.end() &&
		   hotreload::EntityHandleRegistry::get().isValid(found->second);
}

void ObjectResidents::remember(const WorldObject& object) {
	m_entities[object.getUUID()] = object.getID();
}

void ObjectResidents::releaseCell(const CellCoord& coord, Scene& cell) {
	scenes.erase(coord);
	std::vector<WorldObject*> objects;
	for (auto& child : cell.getChildren()) {
		if (!child->isEphemeral()) objects.push_back(child.get());
	}
	for (WorldObject* object : objects) {
		if (owner != nullptr && !object->isStatic()) {
			const WorldVector3 position = object->getWorldPosition();
			const CellCoord now = grid.cellAt(position);
			const auto host = scenes.find(now);
			const WorldVector3 offset(position.x - viewer.x, 0.0, position.z - viewer.z);
			if (now != coord && host != scenes.end()) {
				moveObject(*object, cell, *host->second);
				continue;
			}
			if (now != coord && glm::length(offset) <= reach) {
				moveObject(*object, cell, *owner);
				continue;
			}
		}
		m_entities.erase(object->getUUID());
	}
}

ObjectCellLoader::ObjectCellLoader(std::string directory, const char* suffix, Cells cells,
		std::shared_ptr<ObjectResidents> residents)
	: m_directory(std::move(directory)),
	  m_suffix(suffix),
	  m_cells(std::move(cells)),
	  m_residents(std::move(residents)) {}

std::unique_ptr<CellContent> ObjectCellLoader::load(
		const CellCoord& coord, const CancellationToken& token) const {
	const std::string path = WorldManifest::cellPath(m_directory, coord, m_suffix);
	JsonValue objects = readObjects(path);
	if (RESOURCE_MANAGER != nullptr) prefetchModels(objects, token);
	return std::make_unique<ObjectContent>(coord, std::move(objects),
			std::filesystem::path(path).parent_path().generic_string(), m_residents);
}

JsonValue ObjectCellLoader::readObjects(const std::string& path) {
	const auto bytes = platform::VFS::get().readFile(path);
	if (!bytes) throw std::runtime_error("ObjectCellLoader: cannot read " + path);
	std::string error;
	std::optional<JsonValue> document =
			JsonValue::parse(std::string(bytes->begin(), bytes->end()), &error);
	if (!document) throw std::runtime_error("ObjectCellLoader: " + path + ": " + error);
	const JsonValue* format = document->find("format");
	const JsonValue* version = document->find("schema_version");
	const JsonValue* scene = document->find("scene");
	const JsonValue* objects = scene != nullptr ? scene->find("children") : nullptr;
	if (format == nullptr || !format->isString() || format->asString() != kSceneFormat ||
			version == nullptr || version->asInt() != SceneSerializer::kSchemaVersion ||
			objects == nullptr || !objects->isArray()) {
		throw std::runtime_error("ObjectCellLoader: " + path + " is not a scene file");
	}
	return *objects;
}

std::string ObjectCellLoader::writeObjects(JsonValue objects) {
	JsonValue scene = JsonValue::object();
	scene.set("objectType", "Scene");
	scene.set("children", std::move(objects));
	JsonValue document = JsonValue::object();
	document.set("format", kSceneFormat);
	document.set("schema_version", static_cast<int32_t>(SceneSerializer::kSchemaVersion));
	document.set("scene", std::move(scene));
	return document.dump(1);
}

}  // namespace bird
