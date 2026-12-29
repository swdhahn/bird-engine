#include <gtest/gtest.h>

#include <cmath>

#include "terrain/TerrainGenerator.h"
#include "world/TerrainHorizonMap.h"

using namespace bird;
namespace th = bird::terrain_horizon;

namespace {

constexpr float kPi = 3.14159265f;

/** Flat at 0, with a 100 m cliff wherever world X is above wallX. */
float wall(double x, double, double wallX = 50.0) {
	return x > wallX ? 100.0f : 0.0f;
}

class WallGenerator : public TerrainGenerator {
   public:
	void heights(const WorldVector2* positions, size_t count, float* out) const override {
		for (size_t i = 0; i < count; i++) out[i] = wall(positions[i].x, positions[i].y, 300.0);
	}
};

}  // namespace

TEST(TerrainHorizonTest, FlatGroundHasNoHorizon) {
	const auto angles = th::horizonAngles([](double, double) { return 12.0f; }, 5.0, -7.0);
	for (float angle : angles) EXPECT_FLOAT_EQ(angle, 0.0f);
}

TEST(TerrainHorizonTest, ACliffRisesOnlyWhereItStands) {
	const auto angles =
			th::horizonAngles([](double x, double z) { return wall(x, z); }, 0.0, 0.0);
	// +X meets the cliff at the 64 m step, the steepest view of its top.
	EXPECT_NEAR(angles[0], std::atan(99.5f / 64.0f), 1e-4f);
	// Diagonals toward +X meet it at the 80 m step (x = 56.6).
	EXPECT_NEAR(angles[1], std::atan(99.5f / 80.0f), 1e-4f);
	EXPECT_NEAR(angles[7], std::atan(99.5f / 80.0f), 1e-4f);
	// Everything facing away sees flat ground.
	for (uint32_t k : {2u, 3u, 4u, 5u, 6u}) EXPECT_FLOAT_EQ(angles[k], 0.0f) << k;
}

TEST(TerrainHorizonTest, LooksNoFartherThanItsLastStep) {
	const float edge = th::maxDistance();
	const auto beyond = th::horizonAngles(
			[edge](double x, double) { return x > edge + 1.0 ? 1000.0f : 0.0f; }, 0.0, 0.0);
	EXPECT_FLOAT_EQ(beyond[0], 0.0f);
	const auto within = th::horizonAngles(
			[edge](double x, double) { return x > edge - 1.0 ? 1000.0f : 0.0f; }, 0.0, 0.0);
	EXPECT_GT(within[0], 0.0f);
}

TEST(TerrainHorizonTest, EncodesFlatToStraightUp) {
	EXPECT_EQ(th::encodeAngle(0.0f), 0);
	EXPECT_EQ(th::encodeAngle(-0.3f), 0);
	EXPECT_EQ(th::encodeAngle(kPi / 4.0f), 128);
	EXPECT_EQ(th::encodeAngle(kPi / 2.0f), 255);
	EXPECT_EQ(th::encodeAngle(3.0f), 255);
}

TEST(TerrainHorizonTest, CellsStoreFourDirectionsPerSquare) {
	const WallGenerator generator;
	WorldGrid grid;
	grid.cellSize = 256.0;
	const TerrainHorizonMap map(generator, grid, 1000.0f);
	ASSERT_EQ(map.cellTexels(), 32u);
	// Power-of-two cells, wider than twice the radius.
	EXPECT_GE(map.texels() / map.cellTexels(), 8u);

	// Cell 0 spans X 0..256 at the origin; the cliff rises at X = 300.
	const TerrainHorizonMap::Cell horizons = map.cell({0, 0});
	ASSERT_EQ(horizons.size(), 32u * 32u * 4u * 2u);
	const size_t lastInRow = (31u * 32u + 31u) * 4u;  // texel at X 252, Z 252
	const size_t upper = 32u * 32u * 4u;
	EXPECT_GT(horizons[lastInRow + 0], 100);  // direction 0, +X: the cliff
	EXPECT_EQ(horizons[upper + lastInRow + 0], 0);  // direction 4, -X: flat
	const size_t first = 0;  // texel at X 4, farther from the cliff
	EXPECT_LT(horizons[first + 0], horizons[lastInRow + 0]);
}
