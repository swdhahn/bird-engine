#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

#include "renders/generic/Bounds.h"
#include "scene/Scene.h"
#include "scene/SpatialPartition.h"

using namespace bird;

namespace {

struct Fixture {
	std::vector<AABB> bounds;
	std::vector<int> payloads;	// stable addresses for payload pointers
};

AABB randomBox(std::mt19937& rng) {
	std::uniform_real_distribution<float> position(-400.0f, 400.0f);
	std::uniform_real_distribution<float> height(-5.0f, 40.0f);
	std::uniform_real_distribution<float> unit(0.0f, 1.0f);
	const float roll = unit(rng);
	// Mostly small props, some buildings, a few giants beyond every level.
	const float size =
			roll < 0.7f ? 0.2f + unit(rng) * 6.0f
						: (roll < 0.97f ? 10.0f + unit(rng) * 80.0f : 400.0f + unit(rng) * 1000.0f);
	const Vector3 center(position(rng), height(rng), position(rng));
	const Vector3 half(size * 0.5f, std::max(size * 0.25f, 0.5f), size * 0.5f * (0.5f + unit(rng)));
	AABB box;
	box.expand(center - half);
	box.expand(center + half);
	return box;
}

Frustum randomFrustum(std::mt19937& rng) {
	std::uniform_real_distribution<float> position(-300.0f, 300.0f);
	std::uniform_real_distribution<float> angle(0.0f, 6.2831853f);
	std::uniform_real_distribution<float> farPlane(30.0f, 900.0f);
	const Vector3 eye(position(rng), 10.0f, position(rng));
	const float yaw = angle(rng);
	const Vector3 target = eye + Vector3(std::cos(yaw), -0.15f, std::sin(yaw));
	const Matrix4 view = glm::lookAt(eye, target, Vector3(0.0f, 1.0f, 0.0f));
	const Matrix4 projection =
			glm::perspective(glm::radians(70.0f), 16.0f / 9.0f, 0.1f, farPlane(rng));
	return Frustum::fromViewProjection(projection * view);
}

std::set<void*> bruteForce(
		const Fixture& fixture, const std::vector<bool>& live, const Frustum& frustum) {
	std::set<void*> expected;
	for (size_t i = 0; i < fixture.bounds.size(); i++) {
		if (live[i] && frustum.intersects(fixture.bounds[i])) {
			expected.insert(const_cast<int*>(&fixture.payloads[i]));
		}
	}
	return expected;
}

void expectMatchesBruteForce(SpatialPartitionKind kind) {
	std::mt19937 rng(1234);
	Fixture fixture;
	const size_t count = 3000;
	fixture.payloads.resize(count);
	std::vector<SpatialProxyId> ids(count);
	std::vector<bool> live(count, true);
	SpatialPartitionSettings settings;
	settings.kind = kind;
	auto partition = SpatialPartition::create(settings);
	for (size_t i = 0; i < count; i++) {
		fixture.bounds.push_back(i % 97 == 0 ? AABB{} : randomBox(rng));
		ids[i] = partition->insert(fixture.bounds[i], &fixture.payloads[i]);
	}
	EXPECT_EQ(partition->getProxyCount(), count);

	for (int round = 0; round < 6; round++) {
		for (int q = 0; q < 20; q++) {
			const Frustum frustum = randomFrustum(rng);
			std::vector<void*> out;
			const SpatialQueryStats stats =
					partition->queryFrustum(frustum, WorldVector3(0.0), out);
			const std::set<void*> got(out.begin(), out.end());
			EXPECT_EQ(got.size(), out.size()) << "a proxy was returned twice";
			EXPECT_EQ(got, bruteForce(fixture, live, frustum));
			uint32_t liveCount = 0;
			for (bool alive : live) liveCount += alive ? 1u : 0u;
			EXPECT_EQ(stats.proxiesReturned + stats.weightRejected, liveCount);
		}
		// Move a third, remove a few, re-add some: the index must follow.
		std::uniform_real_distribution<float> unit(0.0f, 1.0f);
		for (size_t i = 0; i < count; i++) {
			const float r = unit(rng);
			if (!live[i]) {
				if (r < 0.5f) {
					fixture.bounds[i] = randomBox(rng);
					ids[i] = partition->insert(fixture.bounds[i], &fixture.payloads[i]);
					live[i] = true;
				}
			} else if (r < 0.3f) {
				// Small moves stay in the cell; large ones change cells and levels.
				AABB moved = fixture.bounds[i];
				if (!moved.isEmpty()) {
					const Vector3 shift =
							r < 0.15f ? Vector3(0.5f, 0.0f, -0.5f)
									  : Vector3(unit(rng) * 300.0f, 0.0f, -unit(rng) * 300.0f);
					moved.min += shift;
					moved.max += shift;
				}
				fixture.bounds[i] = moved;
				partition->update(ids[i], moved);
			} else if (r < 0.35f) {
				partition->remove(ids[i]);
				live[i] = false;
			}
		}
	}
}

}  // namespace

TEST(SpatialPartition, ValidatesSettings) {
	SpatialPartitionSettings settings;
	settings.baseCellSize = 0.0f;
	EXPECT_THROW(SpatialPartition::create(settings), std::invalid_argument);
	settings = {};
	settings.levels = 0;
	EXPECT_THROW(SpatialPartition::create(settings), std::invalid_argument);
	settings = {};
	settings.levels = 9;
	EXPECT_THROW(SpatialPartition::create(settings), std::invalid_argument);
	settings = {};
	settings.levelRatio = 1;
	EXPECT_THROW(SpatialPartition::create(settings), std::invalid_argument);
	EXPECT_NO_THROW(SpatialPartition::create(SpatialPartitionSettings{}));
}

TEST(SpatialPartition, RejectsNullPayloadsAndUnknownProxies) {
	for (SpatialPartitionKind kind :
			{SpatialPartitionKind::Flat, SpatialPartitionKind::HashedGrid}) {
		SpatialPartitionSettings settings;
		settings.kind = kind;
		auto partition = SpatialPartition::create(settings);
		AABB box;
		box.expand(Vector3(0.0f));
		box.expand(Vector3(1.0f));
		EXPECT_THROW(partition->insert(box, nullptr), std::invalid_argument);
		EXPECT_THROW(partition->update(42, box), std::out_of_range);
		EXPECT_THROW(partition->remove(42), std::out_of_range);
		int payload = 0;
		const SpatialProxyId id = partition->insert(box, &payload);
		partition->remove(id);
		EXPECT_THROW(partition->remove(id), std::out_of_range);
	}
}

TEST(SpatialPartition, HashedGridPicksTheFinestEnclosingLevel) {
	SpatialPartitionSettings settings;	// 16 m, ratio 4, 3 levels: 16, 64, 256
	HashedGridSpatialPartition grid(settings);
	EXPECT_EQ(grid.levelForExtent(1.0f), 0u);
	EXPECT_EQ(grid.levelForExtent(16.0f), 0u);
	EXPECT_EQ(grid.levelForExtent(16.5f), 1u);
	EXPECT_EQ(grid.levelForExtent(200.0f), 2u);
	EXPECT_EQ(grid.levelForExtent(300.0f), 3u);	 // overflow
	EXPECT_NE(HashedGridSpatialPartition::cellKey(0, -1, 0),
			HashedGridSpatialPartition::cellKey(0, 1, 0));
	EXPECT_NE(HashedGridSpatialPartition::cellKey(0, 3, 5),
			HashedGridSpatialPartition::cellKey(1, 3, 5));
}

TEST(SpatialPartition, FlatMatchesBruteForceThroughEdits) {
	expectMatchesBruteForce(SpatialPartitionKind::Flat);
}

TEST(SpatialPartition, HashedGridMatchesBruteForceThroughEdits) {
	expectMatchesBruteForce(SpatialPartitionKind::HashedGrid);
}

TEST(SpatialPartition, HashedGridRejectsDistantCellsWholesale) {
	HashedGridSpatialPartition grid(SpatialPartitionSettings{});
	std::vector<int> payloads(2000);
	for (int i = 0; i < 2000; i++) {
		const float x = static_cast<float>(i % 50) * 20.0f + 500.0f;
		const float z = static_cast<float>(i / 50) * 20.0f + 500.0f;
		AABB box;
		box.expand(Vector3(x, 0.0f, z));
		box.expand(Vector3(x + 1.0f, 2.0f, z + 1.0f));
		grid.insert(box, &payloads[i], 3);
	}
	// A camera far away, looking away: everything goes with its cells.
	const Matrix4 view = glm::lookAt(
			Vector3(0.0f, 2.0f, 0.0f), Vector3(-1.0f, 2.0f, -1.0f), Vector3(0.0f, 1.0f, 0.0f));
	const Frustum frustum = Frustum::fromViewProjection(
			glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 300.0f) * view);
	std::vector<void*> out;
	const SpatialQueryStats stats = grid.queryFrustum(frustum, WorldVector3(0.0), out);
	EXPECT_TRUE(out.empty());
	EXPECT_EQ(stats.proxiesTested, 0u);
	EXPECT_EQ(stats.weightRejected, 2000u * 3u);
	// Only the coarse roots were tested: a small fraction of the cells.
	EXPECT_LT(stats.cellsTested, grid.getCellCount() / 4);
}

TEST(SpatialPartition, BoxQueriesMatchOverlap) {
	HashedGridSpatialPartition grid(SpatialPartitionSettings{});
	std::vector<int> payloads(3);
	auto box = [](Vector3 a, Vector3 b) {
		AABB result;
		result.expand(a);
		result.expand(b);
		return result;
	};
	grid.insert(box(Vector3(0.0f), Vector3(1.0f)), &payloads[0]);
	grid.insert(box(Vector3(10.0f), Vector3(11.0f)), &payloads[1]);
	grid.insert(box(Vector3(-500.0f, 0.0f, -500.0f), Vector3(500.0f, 1.0f, 500.0f)), &payloads[2]);
	std::vector<void*> out;
	grid.queryBox(box(Vector3(0.5f), Vector3(2.0f)), out);
	std::set<void*> got(out.begin(), out.end());
	EXPECT_EQ(got, (std::set<void*>{&payloads[0], &payloads[2]}));
}

TEST(SpatialPartition, ScenesChooseTheirStructure) {
	_own<Scene> root = _own_mk<Scene>();
	EXPECT_FALSE(root->ownsSpatialPartition());
	EXPECT_EQ(root->getSpatialPartitionSettings().kind, SpatialPartitionKind::HashedGrid);
	EXPECT_TRUE(root->ownsSpatialPartition());	// created lazily by the root

	auto child = _own_mk<Scene>();
	Scene* sub = child.get();
	root->addChild(std::move(child));
	EXPECT_FALSE(sub->ownsSpatialPartition());
	EXPECT_EQ(sub->getSpatialPartition(), root->getSpatialPartition());

	SpatialPartitionSettings flat;
	flat.kind = SpatialPartitionKind::Flat;
	sub->setSpatialPartitionSettings(flat);
	EXPECT_TRUE(sub->ownsSpatialPartition());
	EXPECT_NE(sub->getSpatialPartition(), root->getSpatialPartition());
	EXPECT_EQ(sub->getSpatialPartitionSettings().kind, SpatialPartitionKind::Flat);

	SpatialPartitionSettings bad;
	bad.levels = 0;
	EXPECT_THROW(root->setSpatialPartitionSettings(bad), std::invalid_argument);
}

TEST(SpatialPartition, StaticFlagBumpsTheStaticEpoch) {
	WorldObject object;
	const uint64_t before = WorldObject::staticEpoch();
	object.translate(Vector3(1.0f, 0.0f, 0.0f));
	EXPECT_EQ(WorldObject::staticEpoch(), before);	// dynamic objects never bump it
	object.setStatic(true);
	EXPECT_TRUE(object.isStatic());
	const uint64_t afterFlag = WorldObject::staticEpoch();
	EXPECT_GT(afterFlag, before);
	object.translate(Vector3(1.0f, 0.0f, 0.0f));
	EXPECT_GT(WorldObject::staticEpoch(), afterFlag);
}
