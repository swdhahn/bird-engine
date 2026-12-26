// Regression tests for issue #27: objects destroyed while still live must
// unregister from engine systems before their memory is released.

#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "scene/Scene.h"
#include "scene/WorldObject.h"
#include "scene/components/Component.h"

using namespace bird;

namespace {

/** Records lifecycle calls into a log that outlives the component. */
struct LifecycleLog {
	int inits = 0;
	int deinits = 0;
	/** True if deinit ran while the owning object was still intact. */
	bool ownerAliveAtDeinit = true;
};

class ProbeComponent : public Component {
   public:
	explicit ProbeComponent(std::shared_ptr<LifecycleLog> log)
		: m_log(std::move(log)) {}
	void init() override { ++m_log->inits; }
	void deinit() override {
		++m_log->deinits;
		// The owning object must still answer basic queries.
		if (world_object() == nullptr) m_log->ownerAliveAtDeinit = false;
	}

   private:
	std::shared_ptr<LifecycleLog> m_log;
};

std::unique_ptr<WorldObject> probedObject(
	const std::shared_ptr<LifecycleLog>& log) {
	auto object = std::make_unique<WorldObject>();
	object->addComponent(std::make_unique<ProbeComponent>(log));
	return object;
}

}  // namespace

TEST(Lifetime, DestroyingALiveObjectDeinitializesItsComponents) {
	auto log = std::make_shared<LifecycleLog>();
	{
		Scene scene;
		scene.init(nullptr);
		auto object = probedObject(log);
		object->init(&scene);
		EXPECT_EQ(log->inits, 1);
		// Destroyed without removeChild/deinit, as a dropped owner would.
	}
	EXPECT_EQ(log->deinits, 1);
	EXPECT_TRUE(log->ownerAliveAtDeinit);
}

TEST(Lifetime, DestroyingALiveSceneDeinitializesNestedChildren) {
	auto outer = std::make_shared<LifecycleLog>();
	auto inner = std::make_shared<LifecycleLog>();
	{
		Scene root;
		root.init(nullptr);
		auto level = std::make_unique<Scene>();
		Scene* levelPtr = level.get();
		root.addChild(std::move(level));
		levelPtr->addChild(probedObject(outer));
		auto room = std::make_unique<Scene>();
		Scene* roomPtr = room.get();
		levelPtr->addChild(std::move(room));
		roomPtr->addChild(probedObject(inner));
		EXPECT_EQ(outer->inits, 1);
		EXPECT_EQ(inner->inits, 1);
	}
	EXPECT_EQ(outer->deinits, 1);
	EXPECT_EQ(inner->deinits, 1);
}

TEST(Lifetime, DeinitRunsExactlyOnceAcrossRemovalAndDestruction) {
	auto log = std::make_shared<LifecycleLog>();
	Scene scene;
	scene.init(nullptr);
	auto object = probedObject(log);
	WorldObject* raw = object.get();
	scene.addChild(std::move(object));
	{
		std::unique_ptr<WorldObject> detached = scene.detachChild(raw);
		EXPECT_EQ(log->deinits, 1);
	}  // destroyed after an explicit detach: no second deinit
	EXPECT_EQ(log->deinits, 1);
}

TEST(Lifetime, NeverInitializedObjectsAreNotDeinitialized) {
	auto log = std::make_shared<LifecycleLog>();
	{ auto object = probedObject(log); }
	EXPECT_EQ(log->inits, 0);
	EXPECT_EQ(log->deinits, 0);
}

// ---- IterationSafeList: the process-script registry (issue #27) ----

#include "util/IterationSafeList.h"

namespace {
struct Counter {
	int visits = 0;
};
}  // namespace

TEST(IterationSafeList, SelfRemovalDuringIterationVisitsEveryOtherOnce) {
	bird::IterationSafeList<Counter> list;
	Counter a, b, c;
	list.add(&a);
	list.add(&b);
	list.add(&c);
	list.forEach([&](Counter& item) {
		item.visits++;
		if (&item == &a) list.remove(&a);  // removes itself mid-loop
	});
	EXPECT_EQ(a.visits, 1);
	EXPECT_EQ(b.visits, 1);	// not skipped by a shifted index
	EXPECT_EQ(c.visits, 1);
	EXPECT_EQ(list.size(), 2u);
}

TEST(IterationSafeList, RemovedNeighboursAreNeverVisited) {
	bird::IterationSafeList<Counter> list;
	auto first = std::make_unique<Counter>();
	auto second = std::make_unique<Counter>();
	Counter* secondRaw = second.get();
	list.add(first.get());
	list.add(secondRaw);
	list.forEach([&](Counter& item) {
		item.visits++;
		if (&item == first.get()) {
			list.remove(secondRaw);
			second.reset();	 // destroyed: a visit would be use-after-free
		}
	});
	EXPECT_EQ(first->visits, 1);
	EXPECT_EQ(list.size(), 1u);
}

TEST(IterationSafeList, AdditionsWaitForTheNextIterationAndNestingIsSafe) {
	bird::IterationSafeList<Counter> list;
	Counter a, late;
	list.add(&a);
	list.forEach([&](Counter& item) {
		item.visits++;
		list.forEach([&](Counter& inner) { list.remove(&inner); });  // nested
		list.add(&late);
	});
	EXPECT_EQ(a.visits, 1);
	EXPECT_EQ(late.visits, 0);	// added mid-loop: waits for the next one
	EXPECT_EQ(list.size(), 1u);	// 'a' removed by the nested loop, compacted
	list.forEach([](Counter& item) { item.visits++; });
	EXPECT_EQ(late.visits, 1);
}

namespace {

/** Removes objects of its own from the scene, as a car does with its wheels. */
class CompanionOwner : public Component {
   public:
	std::vector<WorldObject*> companions;
	void init() override {}
	void deinit() override {
		for (WorldObject* companion : companions) {
			world_object()->getParent()->removeChild(companion);
		}
		companions.clear();
	}
};

}  // namespace

TEST(Lifetime, AChildMayRemoveSiblingsWhileTheSceneEnds) {
	std::vector<std::shared_ptr<LifecycleLog>> logs;
	{
		Scene scene;
		scene.init(nullptr);
		const auto add = [&] {
			logs.push_back(std::make_shared<LifecycleLog>());
			auto object = probedObject(logs.back());
			WorldObject* raw = object.get();
			scene.addChild(std::move(object));
			return raw;
		};
		add();
		WorldObject* early = add();
		WorldObject* owner = add();
		add();
		auto component = std::make_unique<CompanionOwner>();
		component->companions = {early, add(), add()};
		owner->addComponent(std::move(component));
		add();
	}
	for (const auto& log : logs) EXPECT_EQ(log->deinits, 1);
}

TEST(Lifetime, AMatrixOverrideLastsUntilTheTransformChanges) {
	Scene scene;
	auto owned = std::make_unique<WorldObject>();
	WorldObject* object = owned.get();
	object->setWorldPosition(Vector3(1.0f, 2.0f, 3.0f));
	scene.addChild(std::move(owned));
	WorldObject::_updateDirtyTransforms();

	Matrix4 custom(1.0f);
	custom[0][0] = 7.0f;
	custom[3] = Vector4(10.0f, 20.0f, 30.0f, 1.0f);
	const uint64_t revision = object->getTransformRevision();
	object->setTransformMatrix(custom);
	// Culling bounds follow the revision.
	EXPECT_NE(object->getTransformRevision(), revision);
	// The frame's matrix update must not replace what the script set.
	WorldObject::_updateDirtyTransforms();
	EXPECT_EQ(object->getTransformMatrix(), custom);
	EXPECT_FALSE(object->needsMatrixUpdate());
	EXPECT_EQ(object->getWorldPosition(), WorldVector3(1.0, 2.0, 3.0));

	object->setWorldPosition(Vector3(4.0f, 5.0f, 6.0f));
	WorldObject::_updateDirtyTransforms();
	EXPECT_NE(object->getTransformMatrix(), custom);
	EXPECT_FLOAT_EQ(object->getTransformMatrix()[0][0], 1.0f);
}
