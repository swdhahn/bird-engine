#include "foliage/FoliagePrototype.h"
#include "foliage/FoliageSystem.h"
#include "renders/generic/Material.h"
#include "renders/generic/MeshArrays.h"
#include "scene/SpatialPartitionSettings.h"
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>

#include "animation/skeletal/SkeletalAnimationComponent.h"
#include "animation/skeletal/SkeletalAsset.h"
#include "c_wrapper.h"
#include "dart/DartRuntime.h"
#include "dart/ScriptThread.h"
#include "events/EventBus.h"
#include "navigation/NavMesh.h"
#include "scene/Scene.h"
#include "scene/WorldObject.h"
#include "scene/components/ProcessScript.h"

namespace fs = std::filesystem;

static std::string readFileText(const fs::path& p) {
	std::ifstream in(p);
	std::ostringstream ss;
	ss << in.rdbuf();
	return ss.str();
}

TEST(DartIntegrationTest, GeneratedCWrapperRoundTrip) {
	void* scenePtr = bird_Scene_new();
	ASSERT_NE(scenePtr, nullptr);

	BVec3 delta{1.5f, -2.0f, 3.25f};
	bird_WorldObject_translate(scenePtr, delta);

	BVec3 pos = bird_WorldObject_getWorldPosition(scenePtr);
	EXPECT_NEAR(pos.x, 1.5f, 1e-4f);
	EXPECT_NEAR(pos.y, -2.0f, 1e-4f);
	EXPECT_NEAR(pos.z, 3.25f, 1e-4f);

	void* childPtr = bird_WorldObject_new();
	ASSERT_NE(childPtr, nullptr);
	bird_Scene_addChild(scenePtr, childPtr);

	BPtrList children = bird_Scene_getChildren(scenePtr);
	EXPECT_EQ(children.length, 1);
	EXPECT_EQ(children.data[0], childPtr);
	bird_ptr_list_free(children);

	// Test std::string marshalling + free helper
	void* actionPtr = bird_Action_new("jump");
	ASSERT_NE(actionPtr, nullptr);
	char* name = bird_Action_getName(actionPtr);
	ASSERT_NE(name, nullptr);
	EXPECT_STREQ(name, "jump");
	bird_string_free(name);
	bird_Action_delete(actionPtr);

	bird_Scene_delete(scenePtr);
}

TEST(DartIntegrationTest, FoliageAndPartitionBindingsRoundTrip) {
	// Scene partition settings: read, change, apply.
	void* scenePtr = bird_Scene_new();
	void* settings = bird_Scene_getSpatialPartitionSettings(scenePtr);
	ASSERT_NE(settings, nullptr);
	EXPECT_EQ(bird_SpatialPartitionSettings_get_kind(settings),
			  static_cast<int32_t>(bird::SpatialPartitionKind::HashedGrid));
	bird_SpatialPartitionSettings_set_kind(settings,
										   static_cast<int32_t>(bird::SpatialPartitionKind::Flat));
	bird_Scene_setSpatialPartitionSettings(scenePtr, settings);
	bird_SpatialPartitionSettings_delete(settings);
	settings = bird_Scene_getSpatialPartitionSettings(scenePtr);
	EXPECT_EQ(bird_SpatialPartitionSettings_get_kind(settings),
			  static_cast<int32_t>(bird::SpatialPartitionKind::Flat));
	bird_SpatialPartitionSettings_delete(settings);
	bird_Scene_delete(scenePtr);

	// A foliage system fed through the bulk float path, then queried.
	const std::vector<float> positions = {-0.5f, 0, -0.5f, -0.5f, 1, 0.5f, 0.5f, 1, 0.5f, 0.5f, 0, -0.5f};
	const std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3};
	auto prototype = bird::FoliagePrototype::fromMeshes(
		{bird::createMeshFromArrays(positions, indices, std::make_shared<bird::Material>())});
	auto* prototypeHandle = new std::shared_ptr<bird::FoliagePrototype>(prototype);
	void* foliage = bird_FoliageSystem_new();
	const uint32_t id = bird_FoliageSystem_addPrototype(foliage, prototypeHandle);
	const float packed[16] = {10, 0, 0, 0, 1, 0.5f, 0, 0, 20, 0, 0, 0, 1, 0.5f, 0, 0};
	EXPECT_EQ(bird_FoliageSystem_addInstances(foliage, id, packed, 16), 0u);
	EXPECT_EQ(bird_FoliageSystem_getInstanceCount(foliage, id), 2u);
	void* hit = bird_FoliageSystem_raycast(foliage, BVec3{0, 0.5f, 0}, BVec3{1, 0, 0}, 100.0f);
	ASSERT_NE(hit, nullptr);
	EXPECT_EQ(bird_FoliageHit_get_instanceId(hit), 0u);
	bird_FoliageHit_delete(hit);
	EXPECT_EQ(bird_FoliageSystem_raycast(foliage, BVec3{0, 50, 0}, BVec3{1, 0, 0}, 100.0f), nullptr);

	// A bad list length reports std::invalid_argument instead of terminating.
	bird_error_clear();
	bird_FoliageSystem_addInstances(foliage, id, packed, 3);
	ASSERT_NE(*bird_error_pending_flag(), 0);
	EXPECT_STREQ(bird_error_type(), "std::invalid_argument");
	bird_error_clear();
	EXPECT_EQ(bird_FoliageSystem_getInstanceCount(foliage, id), 2u);
	bird_FoliageSystem_delete(foliage);
	delete prototypeHandle;
}

TEST(DartIntegrationTest, OnlyTheScriptThreadDestroysEngineObjects) {
	bird::claimScriptThread();
	auto prototype = bird::FoliagePrototype::fromMeshes({bird::createMeshFromArrays(
			{0, 0, 0, 1, 0, 0, 0, 0, 1}, {0, 2, 1}, std::make_shared<bird::Material>())});
	std::weak_ptr<bird::FoliagePrototype> watched = prototype;
	auto* handle = new std::shared_ptr<bird::FoliagePrototype>(std::move(prototype));

	// Dart's garbage collector finalizes on threads of its own.
	std::thread([handle] { bird_FoliagePrototype_ref_delete(handle); }).join();
	EXPECT_FALSE(watched.expired());
	bird::destroyDeferred();
	EXPECT_TRUE(watched.expired());

	auto* second = new std::shared_ptr<bird::Material>(std::make_shared<bird::Material>());
	std::weak_ptr<bird::Material> disposed = *second;
	bird_Material_ref_delete(second);
	EXPECT_TRUE(disposed.expired());
}

TEST(DartIntegrationTest, ObjectsReleasedAfterTheEngineEndedAreLeftAlone) {
	static int destroyed;
	destroyed = 0;
	const auto destroy = [](void*) { destroyed++; };
	bird::claimScriptThread();
	EXPECT_FALSE(bird::deferToScriptThread(nullptr, destroy));
	bird::abandonScriptThread();
	EXPECT_TRUE(bird::deferToScriptThread(nullptr, destroy));
	bird::destroyDeferred();
	EXPECT_EQ(destroyed, 0);
	bird::claimScriptThread();
	EXPECT_FALSE(bird::deferToScriptThread(nullptr, destroy));
}

TEST(DartIntegrationTest, CWrapperReportsCppExceptionsInsteadOfTerminating) {
	void* material = bird_Material_create();
	ASSERT_NE(material, nullptr);
	const float positions[] = {0, 0, 0, 1, 0, 0, 0, 0, 1};
	const uint32_t badIndices[] = {0, 1, 7};
	const int32_t* pending = bird_error_pending_flag();
	ASSERT_EQ(*pending, 0);

	void* mesh = bird_fn_createMeshFromArrays(
			positions, 9, badIndices, 3, material, nullptr, 0, nullptr, 0, nullptr, 0);
	EXPECT_EQ(mesh, nullptr);
	EXPECT_EQ(*pending, 1);
	EXPECT_STREQ(bird_error_type(), "std::invalid_argument");
	EXPECT_NE(std::string(bird_error_message()).find("exceeds vertex count"), std::string::npos);
	bird_error_clear();
	EXPECT_EQ(*pending, 0);
	EXPECT_STREQ(bird_error_message(), "");

	const uint32_t goodIndices[] = {0, 2, 1};
	mesh = bird_fn_createMeshFromArrays(
			positions, 9, goodIndices, 3, material, nullptr, 0, nullptr, 0, nullptr, 0);
	EXPECT_NE(mesh, nullptr);
	EXPECT_EQ(*pending, 0);
	bird_Mesh_ref_delete(mesh);
	bird_Material_ref_delete(material);
}

TEST(DartIntegrationTest, GeneratedDartContainsCppDocumentation) {
	fs::path genDir = fs::path(BIRD_SOURCE_DIR) / "dart" / "bird_engine" /
					  "lib" / "src" / "generated";

	std::string worldObjDart = readFileText(genDir / "world_object.dart");
	EXPECT_NE(worldObjDart.find("/// 3D spatial entity in the scene graph."),
			  std::string::npos);
	EXPECT_NE(
		worldObjDart.find(
			"/// Translates the object along world axes and marks the transform dirty."),
		std::string::npos);
	EXPECT_NE(worldObjDart.find("/// - [delta]:"), std::string::npos);

	std::string sceneDart = readFileText(genDir / "scene.dart");
	EXPECT_NE(sceneDart.find("class Scene extends WorldObject"),
			  std::string::npos);
	EXPECT_NE(
		sceneDart.find(
			"/// Takes ownership of a child entity and associates it with this Scene."),
		std::string::npos);

	std::string cameraDart = readFileText(genDir / "camera.dart");
	EXPECT_NE(cameraDart.find("class Camera extends WorldObject"),
			  std::string::npos);
	EXPECT_NE(cameraDart.find("/// 3D perspective camera entity."),
			  std::string::npos);
}

TEST(DartIntegrationTest, EmbeddedDartVmExecutesScriptEndToEnd) {
	fs::path scriptPath =
		fs::path(BIRD_SOURCE_DIR) / "tests" / "dart_integration_script.dart";
	fs::path pkgConfigPath = fs::path(BIRD_SOURCE_DIR) / "dart" /
							 "bird_engine" / ".dart_tool" /
							 "package_config.json";

	ASSERT_TRUE(fs::exists(scriptPath)) << "Missing " << scriptPath;
	ASSERT_TRUE(fs::exists(pkgConfigPath))
		<< "Missing " << pkgConfigPath << " (run dart pub get)";

	bird::DartRuntime runtime;
	ASSERT_TRUE(runtime.init(/*startServiceIsolate=*/false))
		<< runtime.lastError();
	ASSERT_TRUE(runtime.loadScript(scriptPath.string(), pkgConfigPath.string()))
		<< runtime.lastError();

	bird::Scene externalScene;
	externalScene.init(nullptr);

	ASSERT_TRUE(runtime.invokeTopLevelPtr("runIntegrationChecks",
										  static_cast<void*>(&externalScene)))
		<< runtime.lastError();

	// Verify the child entity created in Dart and transferred into externalScene
	ASSERT_EQ(externalScene.getChildren().size(), 1u);
	auto* host = externalScene.getChildren()[0].get();
	EXPECT_NEAR(host->getWorldPosition().x, 10.0f, 1e-4f);

	// Trigger Dart NativeCallable process(delta) directly from C++!
	ASSERT_EQ(host->getComponents().size(), 1u);
	auto* procComp = dynamic_cast<bird::ProcessScriptComponent*>(
		host->getComponents()[0].get());
	ASSERT_NE(procComp, nullptr);
	procComp->process(0.5f);
	procComp->process(0.25f);
	EXPECT_NEAR(host->getWorldPosition().y, 0.75f, 1e-4f);

	// Run Pass 2 UI widgets + Dart closure callbacks end-to-end
	ASSERT_TRUE(runtime.invokeTopLevelVoid("runUiIntegrationChecks"))
		<< runtime.lastError();

	// Run Pass 3 Jolt Physics + raycast + contact callbacks from Dart
	ASSERT_TRUE(runtime.invokeTopLevelVoid("runPhysicsIntegrationChecks"))
		<< runtime.lastError();

	// Run Pass 4 Cross-Boundary C++ <-> Dart EventBus & Lifecycle Cleanup checks
	{
		bird::EventBus bus;
		bird::EventBus::setGlobal(&bus);

		int cppReceivedFromDartQueued = 0;
		int cppReceivedFromDartImmediate = 0;
		std::string cppReceivedTag;
		int64_t cppReceivedDamage = 0;
		bird::Vector3 cppReceivedVec(0.0f);

		bus.subscribe("dart.to_cpp.immediate",
					  [&](const bird::EventPayload& p) {
						  ++cppReceivedFromDartImmediate;
						  cppReceivedTag = p.getString("tag");
						  cppReceivedDamage = p.getInt("damage");
						  cppReceivedVec = p.getVector3("pos");
					  });
		bus.subscribe("dart.to_cpp.queued", [&](const bird::EventPayload& p) {
			++cppReceivedFromDartQueued;
			EXPECT_TRUE(p.getBool("queued"));
		});

		ASSERT_TRUE(runtime.invokeTopLevelVoid("runEventBusIntegrationChecks"))
			<< runtime.lastError();

		// Immediate event from Dart should already have been received in C++.
		EXPECT_EQ(cppReceivedFromDartImmediate, 1);
		EXPECT_EQ(cppReceivedTag, "from-dart");
		EXPECT_EQ(cppReceivedDamage, 77);
		EXPECT_NEAR(cppReceivedVec.x, 1.5f, 1e-4f);
		EXPECT_NEAR(cppReceivedVec.y, -2.5f, 1e-4f);
		EXPECT_NEAR(cppReceivedVec.z, 3.5f, 1e-4f);

		// Queued event from Dart is still sitting in the native ring buffer!
		EXPECT_EQ(cppReceivedFromDartQueued, 0);
		EXPECT_EQ(bus.queuedCount(), 1u);
		EXPECT_EQ(bus.dispatchQueued(), 1u);
		EXPECT_EQ(cppReceivedFromDartQueued, 1);

		// Emit from C++ -> Dart (both immediate and queued) and verify in Dart.
		bird::EventPayload cppImm;
		cppImm.set("origin", "cpp-immediate")
			.set("score", 500)
			.set("flag", true)
			.set("vec2", bird::Vector2(4.0f, 8.0f));
		bus.emitImmediate("cpp.to_dart", cppImm);

		bird::EventPayload cppQueued;
		cppQueued.set("origin", "cpp-queued").set("score", 1000);
		EXPECT_TRUE(bus.emit("cpp.to_dart", cppQueued));
		EXPECT_EQ(bus.dispatchQueued(), 1u);

		ASSERT_TRUE(
			runtime.invokeTopLevelVoid("verifyCppToDartEventsAndCleanup"))
			<< runtime.lastError();

		bird::EventBus::setGlobal(nullptr);
	}

	// Bake a small floor NavMesh to a temp .bnav file and verify Dart NavMesh
	// loading, pathfinding queries, and NavAgent crowd movement end-to-end.
	{
		std::vector<bird::Vector3> verts = {
			{-15.0f, -1.0f, -15.0f}, {15.0f, -1.0f, -15.0f},
			{15.0f, 0.0f, -15.0f},   {-15.0f, 0.0f, -15.0f},
			{-15.0f, -1.0f, 15.0f},  {15.0f, -1.0f, 15.0f},
			{15.0f, 0.0f, 15.0f},    {-15.0f, 0.0f, 15.0f},
		};
		std::vector<uint32_t> indices = {
			3, 7, 6, 3, 6, 2,  // Top
			0, 1, 5, 0, 5, 4,  // Bottom
			4, 5, 6, 4, 6, 7,  // Front
			1, 0, 3, 1, 3, 2,  // Back
			5, 1, 2, 5, 2, 6,  // Right
			0, 4, 7, 0, 7, 3,  // Left
		};
		auto navMesh = bird::NavMesh::build(verts, indices);
		const fs::path tmpNavPath =
			fs::temp_directory_path() / "bird_dart_nav_integration_test.bnav";
		ASSERT_TRUE(navMesh->saveToFile(tmpNavPath.string()));

		const bool navOk =
			runtime.invokeTopLevelVoid("runNavigationIntegrationChecks");
		fs::remove(tmpNavPath);
		ASSERT_TRUE(navOk) << runtime.lastError();
	}

	// Procedural meshes built from raw Dart vertex arrays
	ASSERT_TRUE(runtime.invokeTopLevelVoid("runMeshArraysIntegrationChecks"))
		<< runtime.lastError();

	// Scene partitions and foliage through the generated Dart API
	ASSERT_TRUE(runtime.invokeTopLevelVoid("runFoliageIntegrationChecks"))
		<< runtime.lastError();

	// Procedural joint poses, world reads and bone attachment from Dart
	{
		auto skeleton = std::make_shared<bird::Skeleton>();
		skeleton->addJoint("root", -1, bird::Matrix4(1.0f), {});
		bird::JointTransform tip;
		tip.translation = bird::Vector3(0, 1, 0);
		skeleton->addJoint("tip", 0, bird::Matrix4(1.0f), tip);
		auto asset = std::make_shared<bird::SkeletalAsset>();
		asset->skeleton = skeleton;

		bird::Scene stage;
		stage.init(nullptr);
		auto character = std::make_unique<bird::WorldObject>();
		character->setWorldPosition(bird::Vector3(5, 0, 0));
		auto animation = std::make_unique<bird::SkeletalAnimationComponent>(asset);
		bird::SkeletalAnimationComponent* animationPtr = animation.get();
		character->addComponent(std::move(animation));
		stage.addChild(std::move(character));

		ASSERT_TRUE(runtime.invokeTopLevelPtr("runJointAccessIntegrationChecks", animationPtr))
				<< runtime.lastError();
		// The Dart-created sword stays attached after Dart returns.
		ASSERT_EQ(stage.getChildren().size(), 2u);
		animationPtr->setJointLocalRotation(0, bird::Quaternion(1, 0, 0, 0));
		animationPtr->process(0.0f);
		const bird::Vector3 sword = stage.getChildren()[1]->getWorldPosition();
		EXPECT_NEAR(sword.x, 5.0f, 1e-4f);
		EXPECT_NEAR(sword.y, 1.0f, 1e-4f);
	}

	// Deinit triggers Dart deinit() and closes NativeCallables cleanly before VM shutdown
	externalScene.deinit();
	runtime.shutdown();
}
