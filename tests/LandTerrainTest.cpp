#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

#include "serialization/Json.h"
#include "terrain/LandSwell.h"
#include "terrain/LandTerrainGenerator.h"
#include "world/GroundColorMap.h"
#include "world/WaterCellLoader.h"
#include "world/WaterWaves.h"

using namespace bird;

namespace {

LandSettings seeded(uint32_t seed) {
	LandSettings settings;
	settings.seed = seed;
	settings.riverChance = 1.0f;
	return settings;
}

float heightAt(const TerrainGenerator& ground, const WorldVector2& position) {
	float height = 0.0f;
	ground.heights(&position, 1, &height);
	return height;
}

/** Calls visit(id) for the corners within `cells` cells of the origin. */
template <typename Visit>
void forCorners(int64_t cells, Visit&& visit) {
	for (int64_t r = -cells; r <= cells; r++) {
		for (int64_t q = -cells; q <= cells; q++) {
			visit(CornerId{{q, r}, false});
			visit(CornerId{{q, r}, true});
		}
	}
}

}  // namespace

TEST(RegionMap, RejectsSettingsOutOfRange) {
	LandSettings settings;
	settings.regionSize = 10.0f;
	EXPECT_THROW(RegionMap{settings}, std::invalid_argument);
	settings = {};
	settings.oceanSpacing = std::nanf("");
	EXPECT_THROW(RegionMap{settings}, std::invalid_argument);
	settings = {};
	settings.riverChance = 1.5f;
	EXPECT_THROW(RegionMap{settings}, std::invalid_argument);
}

TEST(RegionMap, RejectsBiomesOutOfRange) {
	const auto refuses = [](auto&& change) {
		LandSettings settings;
		change(settings.biomes);
		EXPECT_THROW(RegionMap{settings}, std::invalid_argument);
	};
	using Biomes = std::vector<LandBiomeSettings>;
	refuses([](Biomes& biomes) { biomes.clear(); });
	refuses([](Biomes& biomes) { biomes.resize(kMaxLandBiomes + 1, biomes.front()); });
	refuses([](Biomes& biomes) { biomes.front().climate.clear(); });
	refuses([](Biomes& biomes) { biomes.back().climate.emplace_back(); });
	refuses([](Biomes& biomes) { biomes.front().seed = biomes.back().seed; });
	refuses([](Biomes& biomes) { biomes.front().seed = kMaxLandBiomes; });
	refuses([](Biomes& biomes) { biomes.front().width = 0.0f; });
	refuses([](Biomes& biomes) { biomes.front().hills = std::nanf(""); });
	refuses([](Biomes& biomes) { biomes.front().peak = -1.0f; });
	refuses([](Biomes& biomes) { biomes.front().colors.grass.y = 1.5f; });
	refuses([](Biomes& biomes) { biomes.front().colors.soil.x = std::nanf(""); });
}

TEST(RegionMap, ANewBiomeTakesOnlyTheRegionsOfItsClimate) {
	LandSettings settings = seeded(4);
	const RegionMap before(settings);
	LandBiomeSettings desert;
	desert.name = "desert";
	desert.seed = 7;
	desert.climate.emplace_back();
	desert.climate.back().warmth.min = 0.05f;
	desert.climate.back().moisture.max = -0.05f;
	settings.biomes.insert(settings.biomes.begin() + 2, desert);
	const RegionMap after(settings);
	int deserts = 0;
	for (int64_t r = -30; r <= 30; r++) {
		for (int64_t q = -30; q <= 30; q++) {
			const std::string& now = settings.biomes[after.biome({q, r})].name;
			if (now == desert.name) {
				deserts++;
			} else {
				EXPECT_EQ(now, before.settings().biomes[before.biome({q, r})].name);
			}
		}
	}
	EXPECT_GT(deserts, 50);
	EXPECT_LT(deserts, 61 * 61 / 2);
}

TEST(RegionMap, BendsThePlanReversibly) {
	const RegionMap map(seeded(3));
	for (int i = 0; i < 2000; i++) {
		const WorldVector2 plan(i * 731.3 - 700000.0, i * -417.9 + 90000.0);
		const WorldVector2 world = map.toWorld(plan);
		EXPECT_LT(glm::length(map.toPlan(world) - plan), 0.05) << i;
		EXPECT_LE(glm::length(world - plan), map.maxBend());
	}
}

TEST(RegionMap, CornersJoinTheRegionsAroundThem) {
	forCorners(3, [](const CornerId& id) {
		const auto around = RegionMap::cornersOf(id.cell);
		EXPECT_NE(std::find(around.begin(), around.end(), id), around.end());
		for (const CornerId& neighbor : RegionMap::neighborsOf(id)) {
			const auto back = RegionMap::neighborsOf(neighbor);
			EXPECT_NE(std::find(back.begin(), back.end(), id), back.end());
		}
		// Corners that follow each other around a region share a border.
		for (size_t i = 0; i < around.size(); i++) {
			const auto next = RegionMap::neighborsOf(around[i]);
			EXPECT_NE(std::find(next.begin(), next.end(), around[(i + 1) % 6]), next.end());
		}
	});
}

TEST(RegionMap, BlendsBiomesSmoothly) {
	const RegionMap map(seeded(5));
	BiomeBlender blender(map);
	std::set<size_t> seen;
	BiomeWeights last = blender.weights({-20000.0, 1234.0});
	for (double x = -19998.0; x < 20000.0; x += 2.0) {
		const BiomeWeights weights = blender.weights({x, 1234.0});
		float total = 0.0f;
		for (size_t b = 0; b < weights.size(); b++) {
			total += weights[b];
			ASSERT_LT(std::abs(weights[b] - last[b]), 0.03f) << x;
			if (weights[b] > 0.9f) seen.insert(b);
		}
		ASSERT_NEAR(total, 1.0f, 1.0e-4f);
		last = weights;
	}
	EXPECT_GE(seen.size(), 4u);
}

TEST(RiverNetwork, EveryRiverRunsDownToTheSeaOrALake) {
	for (const uint32_t seed : {1u, 2u, 3u}) {
		const RegionMap map(seeded(seed));
		const RiverNetwork rivers(map);
		int reachSea = 0, stretches = 0;
		forCorners(12, [&](const CornerId& id) {
			if (rivers.flow(id) == 0) return;
			stretches++;
			CornerId at = id;
			uint32_t flow = 0;
			for (int steps = 0; rivers.corner(at).downstream; steps++) {
				ASSERT_LT(steps, 200);
				const RiverCorner here = rivers.corner(at);
				ASSERT_GT(rivers.flow(at), flow) << "a river grows on its way";
				flow = rivers.flow(at);
				at = *here.downstream;
				ASSERT_LT(rivers.corner(at).continent, here.continent);
				ASSERT_LE(rivers.corner(at).level, here.level);
			}
			if (rivers.corner(at).sea) reachSea++;
		});
		EXPECT_GT(stretches, 20) << seed;
		EXPECT_GT(reachSea, stretches / 3) << seed;
	}
}

TEST(RiverNetwork, WaterNeverRunsUphillAndNeverBreaksOff) {
	const RegionMap map(seeded(2));
	const RiverNetwork rivers(map);
	const std::vector<WaterPiece> pieces =
			rivers.piecesNear({-9000.0, -9000.0}, {9000.0, 9000.0}, 0.0);
	ASSERT_GT(pieces.size(), 100u);
	int joined = 0, inner = 0;
	for (const WaterPiece& piece : pieces) {
		EXPECT_LE(piece.toLevel, piece.fromLevel);
		EXPECT_GE(piece.toLevel, 0.0f);
		EXPECT_LE(piece.toHalfWidth, RiverNetwork::kMaxHalfWidth);
		if (std::max(std::abs(piece.to.x), std::abs(piece.to.y)) > 8000.0) continue;
		if (piece.from == piece.to) continue;
		inner++;
		joined += std::any_of(pieces.begin(), pieces.end(), [&](const WaterPiece& next) {
			return next.from == piece.to && std::abs(next.fromLevel - piece.toLevel) < 1.0e-4f;
		});
	}
	// Only the last piece before the open sea has no successor.
	EXPECT_GT(joined, inner * 95 / 100);
}

TEST(RiverNetwork, ChanceZeroLeavesTheLandDry) {
	LandSettings settings = seeded(2);
	settings.riverChance = 0.0f;
	const RegionMap map(settings);
	EXPECT_TRUE(RiverNetwork(map).piecesNear({-9000.0, -9000.0}, {9000.0, 9000.0}, 0.0).empty());
}

TEST(LandSwell, ClimbsFromTheEdgeToTheMiddleOfTheMountains) {
	LandSettings settings = seeded(3);
	settings.riverChance = 0.0f;
	const RegionMap map(settings);
	const RiverNetwork rivers(map);
	LandSwell swell(map, rivers);
	int mountains = 0;
	for (int64_t r = -40; r <= 40; r++) {
		for (int64_t q = -40; q <= 40; q++) {
			if (settings.biomes[map.biome({q, r})].name != "alpine") continue;
			mountains++;
			const auto ids = RegionMap::cornersOf({q, r});
			WorldVector2 middle(0.0);
			for (const CornerId& id : ids) middle += map.corner(id) / 6.0;
			const float top = swell.at(middle);
			EXPECT_GT(top, 0.5f * settings.biomes[0].peak);
			// Where an edge borders on lower land, the way in from it leads up.
			for (size_t i = 0; i < 6; i++) {
				const WorldVector2 edge = (map.corner(ids[i]) + map.corner(ids[(i + 1) % 6])) * 0.5;
				const RegionId beyond = map.cellAt(middle + (edge - middle) * 1.5);
				if (settings.biomes[map.biome(beyond)].name == "alpine") continue;
				EXPECT_LT(swell.at(edge), top) << q << ", " << r;
			}
		}
	}
	EXPECT_GT(mountains, 20);
}

TEST(LandSwell, IsSmoothAndLeavesRiversTheirValleys) {
	const RegionMap map(seeded(3));
	const RiverNetwork rivers(map);
	LandSwell swell(map, rivers);
	float highest = 0.0f;
	for (const double z : {-31000.0, 4000.0, 23000.0}) {
		float last = swell.at({-60000.0, z});
		for (double x = -59990.0; x < 60000.0; x += 10.0) {
			const float here = swell.at({x, z});
			ASSERT_LT(std::abs(here - last), 12.0f) << x << ", " << z;
			highest = std::max(highest, last = here);
		}
	}
	EXPECT_GT(highest, 150.0f);
	forCorners(12, [&](const CornerId& id) {
		if (rivers.flow(id) == 0) return;
		const WorldVector2 middle =
				(map.corner(id) + map.corner(*rivers.corner(id).downstream)) * 0.5;
		EXPECT_NEAR(swell.at(middle), 0.0f, 1.0e-3f);
	});
}

TEST(LandSwell, IsLevelWithoutPeaks) {
	LandSettings settings = seeded(3);
	for (LandBiomeSettings& biome : settings.biomes) biome.peak = 0.0f;
	const RegionMap map(settings);
	const RiverNetwork rivers(map);
	LandSwell swell(map, rivers);
	for (double x = -20000.0; x < 20000.0; x += 500.0) EXPECT_EQ(swell.at({x, x}), 0.0f);
}

TEST(LandTerrain, RiverBedsLieBelowTheirWaterAndBanksAbove) {
	const LandTerrainGenerator ground(seeded(2));
	int beds = 0, banks = 0, dryBanks = 0, downstream = 0;
	for (const WaterPiece& piece :
			ground.rivers().piecesNear({-9000.0, -9000.0}, {9000.0, 9000.0}, 0.0)) {
		if (piece.from == piece.to || piece.toLevel < 6.0f || piece.fromHalfWidth < 3.0f) continue;
		beds++;
		ASSERT_LT(heightAt(ground, piece.from), piece.fromLevel - 0.3f);
		ASSERT_GE(ground.biomeAt(piece.from), static_cast<int32_t>(LandWaterside::River));
		const Vector2 current = ground.waterSurfaceAt(piece.from).current;
		downstream += glm::dot(WorldVector2(current), piece.to - piece.from) > 0.0;
		const WorldVector2 run = glm::normalize(piece.to - piece.from);
		for (const double side : {-1.0, 1.0}) {
			const WorldVector2 bank = piece.from + WorldVector2(-run.y, run.x) * side *
															  (piece.fromHalfWidth + 5.0);
			banks++;
			dryBanks += heightAt(ground, bank) > piece.fromLevel;
		}
	}
	ASSERT_GT(beds, 100);
	EXPECT_GT(downstream, beds * 95 / 100);
	// Beside a bank may lie the next bend or a joining river.
	EXPECT_GT(dryBanks, banks * 95 / 100);
}

TEST(LandTerrain, LakesLieLevelAndDeepWhereRiversEnter) {
	const LandTerrainGenerator ground(seeded(2));
	int spots = 0;
	for (const WaterPiece& lake :
			ground.rivers().piecesNear({-9000.0, -9000.0}, {9000.0, 9000.0}, 0.0)) {
		// Rivers give way within 25 m of the shore, which bays draw in to 0.44 widths.
		const double calm = 0.44 * lake.fromHalfWidth - 26.0;
		if (lake.from != lake.to || calm <= 0.0) continue;
		for (int i = 0; i < 64; i++) {
			const double turn = i * 0.0981748;
			const WorldVector2 spot =
					lake.from + WorldVector2(std::cos(turn), std::sin(turn)) * calm;
			ASSERT_LT(lake.gapTo(spot), -25.0f);
			spots++;
			const WaterSurface surface = ground.waterSurfaceAt(spot);
			ASSERT_NEAR(surface.level, lake.fromLevel, 0.01f) << spot.x << ", " << spot.y;
			ASSERT_LT(glm::length(surface.current), 0.01f) << spot.x << ", " << spot.y;
			ASSERT_LT(heightAt(ground, spot), lake.fromLevel - 1.0f) << spot.x << ", " << spot.y;
		}
	}
	EXPECT_GT(spots, 100);
}

TEST(LandTerrain, RiverPlacesRunOnWithoutJumps) {
	const LandTerrainGenerator ground(seeded(2));
	int steps = 0, smooth = 0, ahead = 0, resting = 0;
	for (const WaterPiece& piece :
			ground.rivers().piecesNear({-9000.0, -9000.0}, {9000.0, 9000.0}, 0.0)) {
		if (piece.from == piece.to || piece.toLevel < 6.0f) continue;
		// From the middle of a piece to beyond its end, where the next one takes over.
		const WorldVector2 run = glm::normalize(piece.to - piece.from);
		for (const double bank : {-0.7, 0.7}) {
			const WorldVector2 side = WorldVector2(-run.y, run.x) * (piece.toHalfWidth * bank);
			RiverPlace last = ground.waterSurfaceAt(piece.to - run * 5.0 + side).river;
			for (double x = -4.0; x <= 5.0; x += 1.0) {
				const RiverPlace here = ground.waterSurfaceAt(piece.to + run * x + side).river;
				steps++;
				smooth += std::abs(here.along - last.along) < 3.0f &&
						  std::abs(here.across - last.across) < 1.5f;
				ahead += here.along >= last.along;
				resting += here.along == last.along;
				last = here;
			}
		}
	}
	ASSERT_GT(steps, 1000);
	// Joining rivers have their own coordinates up to where they meet.
	EXPECT_GT(smooth, steps * 97 / 100);
	EXPECT_GT(ahead, steps * 97 / 100);
	// Not even outside a bend may patterns be drawn out.
	EXPECT_LT(resting, steps / 100);
}

TEST(LandTerrain, GroundHasNoSteps) {
	const LandTerrainGenerator ground(seeded(4));
	for (const double z : {-3100.0, 0.0, 5170.0}) {
		std::vector<WorldVector2> line;
		for (double x = -12000.0; x < 12000.0; x += 1.0) line.emplace_back(x, z);
		std::vector<float> heights(line.size());
		ground.heights(line.data(), line.size(), heights.data());
		for (size_t i = 1; i < heights.size(); i++) {
			ASSERT_LT(std::abs(heights[i] - heights[i - 1]), 4.0f) << line[i].x << ", " << z;
		}
	}
}

TEST(LandTerrain, IsTheSameInAnyOrderOnAnyThread) {
	const LandTerrainGenerator first(seeded(6)), second(seeded(6));
	std::vector<WorldVector2> positions;
	for (int i = 0; i < 4000; i++) {
		positions.emplace_back((i * 7919) % 9000 - 4500.0, (i * 104729) % 9000 - 4500.0);
	}
	std::vector<float> expected(positions.size());
	first.heights(positions.data(), positions.size(), expected.data());
	std::vector<std::thread> threads;
	std::vector<std::vector<float>> results(4, std::vector<float>(positions.size()));
	for (size_t t = 0; t < results.size(); t++) {
		threads.emplace_back([&, t] {
			for (size_t i = 0; i < positions.size(); i++) {
				const size_t k = (i * 1009 + t * 977) % positions.size();
				second.heights(&positions[k], 1, &results[t][k]);
			}
		});
	}
	for (std::thread& thread : threads) thread.join();
	for (const std::vector<float>& result : results) EXPECT_EQ(result, expected);
}

TEST(LandTerrain, NothingGrowsInWaterAndSnowCoversPeaks) {
	const LandTerrainGenerator ground(seeded(1));
	int wet = 0, snowy = 0;
	for (int i = 0; i < 40000; i++) {
		TerrainSurfacePoint point;
		point.position = {(i % 200) * 150.0 - 15000.0, (i / 200) * 150.0 - 15000.0};
		point.height = heightAt(ground, point.position);
		const int32_t biome = ground.biomeAt(point.position);
		ASSERT_GE(biome, 0);
		ASSERT_LE(biome, static_cast<int32_t>(LandWaterside::Sea));
		const Vector4 weights = ground.groundWeights(point);
		ASSERT_NEAR(weights.x + weights.y + weights.z + weights.w, 1.0f, 1.0e-3f);
		if (point.height < 0.0f) {
			wet++;
			ASSERT_GE(biome, static_cast<int32_t>(LandWaterside::River));
			ASSERT_EQ(ground.foliageDensity(0, point), 0.0f);
		}
		if (weights.w > 0.5f) {
			snowy++;
			ASSERT_GT(point.height, 50.0f);
		}
	}
	EXPECT_GT(wet, 1000);
	EXPECT_GT(snowy, 50);
}

TEST(LandTerrain, GroundTakesTheColorsOfItsBiomes) {
	LandSettings settings = seeded(4);
	const LandTerrainGenerator ground(settings);
	const RegionMap& map = ground.regions();
	BiomeBlender blender(map);
	int pure = 0;
	Vector3 last = ground.groundColorsAt({-20000.0, 1234.0}).grass;
	for (double x = -19990.0; x < 20000.0; x += 10.0) {
		const WorldVector2 position(x, 1234.0);
		const GroundColors here = ground.groundColorsAt(position);
		ASSERT_LT(glm::length(here.grass - last), 0.05f) << x;
		last = here.grass;
		const BiomeWeights weights = blender.weights(map.toPlan(position));
		for (size_t b = 0; b < settings.biomes.size(); b++) {
			if (weights[b] < 0.9999f) continue;
			pure++;
			EXPECT_LT(glm::length(here.grass - settings.biomes[b].colors.grass), 0.01f) << x;
			EXPECT_LT(glm::length(here.soil - settings.biomes[b].colors.soil), 0.01f) << x;
		}
	}
	EXPECT_GT(pure, 500);
}

TEST(GroundColorMap, GivesEachLoadedCellItsPlace) {
	const LandTerrainGenerator ground(seeded(4));
	WorldGrid grid;
	grid.origin = WorldVector3(-256.0, 0.0, -256.0);
	grid.cellSize = 256.0;
	const GroundColorMap map(ground, grid, 2304.0f);
	EXPECT_EQ(map.cellTexels(), 16u);
	// Wide enough for everything within the radius, and to repeat exactly.
	EXPECT_GE(map.texels() / map.cellTexels(), 2u * 2304u / 256u + 2u);
	EXPECT_FLOAT_EQ(map.placement().x * 256.0f * (map.texels() / map.cellTexels()), 1.0f);
	EXPECT_EQ(map.placement().y, -256.0f);

	const GroundColorMap::Cell cell = map.cell({-5, 7});
	ASSERT_EQ(cell[0].size(), 16u * 16u * 4u);
	// Texel (3, 2) lies at its middle.
	const GroundColors there =
			ground.groundColorsAt({-256.0 - 5 * 256.0 + 56.0, -256.0 + 7 * 256.0 + 40.0});
	const size_t texel = (2 * 16 + 3) * 4;
	for (int i = 0; i < 3; i++) {
		EXPECT_NEAR(cell[0][texel + i] / 255.0f, there.grass[i], 0.003f);
		EXPECT_NEAR(cell[1][texel + i] / 255.0f, there.soil[i], 0.003f);
	}
}

TEST(WaterSheet, CoversEveryRiverAndLiesOnItsLevel) {
	const LandTerrainGenerator ground(seeded(2));
	int checked = 0;
	for (int64_t z = -20; z < 20; z++) {
		for (int64_t x = -20; x < 20; x++) {
			const WorldVector2 corner(x * 256.0, z * 256.0);
			const WaterSheet sheet = buildWaterSheet(ground, corner, 256.0);
			const auto pieces = ground.rivers().piecesNear(corner, corner + 256.0, 0.0);
			for (const WaterPiece& piece : pieces) {
				const WorldVector2 local = piece.from - corner;
				if (std::min(local.x, local.y) < 0.0 || std::max(local.x, local.y) >= 256.0) continue;
				// Some triangle must lie above the middle of the river.
				bool covered = false;
				for (size_t i = 0; i < sheet.indices.size() && !covered; i += 3) {
					WorldVector2 low(1.0e9), high(-1.0e9);
					float level = 0.0f;
					for (size_t c = 0; c < 3; c++) {
						const float* v = &sheet.positions[size_t{sheet.indices[i + c]} * 3];
						low = glm::min(low, WorldVector2(v[0], v[2]));
						high = glm::max(high, WorldVector2(v[0], v[2]));
						level += v[1] / 3.0f;
					}
					covered = local.x >= low.x && local.x <= high.x && local.y >= low.y &&
							  local.y <= high.y && std::abs(level - piece.fromLevel) < 0.6f;
				}
				ASSERT_TRUE(covered) << piece.from.x << ", " << piece.from.y;
				checked++;
			}
		}
	}
	EXPECT_GT(checked, 100);
}

TEST(WaterSheet, MeetsItsNeighborsWithoutGaps) {
	const LandTerrainGenerator ground(seeded(2));
	int compared = 0;
	// Along the shared edge, the triangles of either sheet must have the same wet corners.
	const auto edge = [](const WaterSheet& sheet, float side) {
		std::set<std::pair<int, int>> corners;
		for (const uint32_t i : sheet.indices) {
			const float* v = &sheet.positions[size_t{i} * 3];
			if (v[0] == side && sheet.textureCoords[size_t{i} * 2] > 0.0f) {
				corners.insert({static_cast<int>(std::lround(v[2] * 100.0f)),
						static_cast<int>(std::lround(v[1] * 100.0f))});
			}
		}
		return corners;
	};
	for (int64_t z = -14; z < 14; z++) {
		WaterSheet last;
		for (int64_t x = -14; x < 14; x++) {
			WaterSheet sheet = buildWaterSheet(ground, {x * 256.0, z * 256.0}, 256.0);
			if (!last.indices.empty() && !sheet.indices.empty()) {
				const auto here = edge(sheet, 0.0f), there = edge(last, 256.0f);
				EXPECT_EQ(here, there) << x << ", " << z;
				compared += here.size() > 20;
			}
			last = std::move(sheet);
		}
	}
	EXPECT_GT(compared, 20);
}

TEST(WaterWaves, RollOverTheDeepSeaOnly) {
	WaterSurface water;
	float highest = 0.0f, shallow = 0.0f;
	for (int i = 0; i < 400; i++) {
		const WorldVector2 at(i * 3.0, i * 1.7);
		const float deep = waveHeight(water, 10.0f, at, 12.0);
		highest = std::max(highest, std::abs(deep));
		shallow = std::max(shallow, std::abs(waveHeight(water, 0.01f, at, 12.0)));
		// Whole again after 2048 m, as the shader needs.
		EXPECT_NEAR(waveHeight(water, 10.0f, at + WorldVector2(2048.0, -2048.0), 12.0), deep, 1e-4f);
	}
	EXPECT_GT(highest, 0.35f);
	EXPECT_LE(highest, 0.74f);
	EXPECT_LT(shallow, 0.16f);
	EXPECT_NE(waveHeight(water, 10.0f, {5.0, 5.0}, 1.0), waveHeight(water, 10.0f, {5.0, 5.0}, 2.0));
	EXPECT_EQ(waveHeight(water, -1.0f, {5.0, 5.0}, 1.0), 0.0f);
	water.sea = 0.0f;
	EXPECT_EQ(waveHeight(water, 10.0f, {5.0, 5.0}, 1.0), 0.0f);
}

TEST(WaterSheet, IsEmptyOnDryLand) {
	const LandTerrainGenerator ground(seeded(2));
	int dry = 0, sea = 0;
	for (int64_t z = -40; z < 40; z += 3) {
		for (int64_t x = -40; x < 40; x += 3) {
			const WorldVector2 corner(x * 256.0, z * 256.0);
			const WaterSheet sheet = buildWaterSheet(ground, corner, 256.0);
			const float height = heightAt(ground, corner + 128.0);
			if (height < -25.0f) {
				sea++;
				ASSERT_FALSE(sheet.indices.empty());
			}
			if (sheet.indices.empty()) {
				dry++;
				EXPECT_GT(height, 0.0f);
			}
		}
	}
	EXPECT_GT(dry, 100);
	EXPECT_GT(sea, 10);
}

TEST(LandTerrain, IsRegisteredAndReadsItsParameters) {
	JsonValue parameters = JsonValue::object();
	parameters.set("seed", 9);
	parameters.set("regionSize", 1500.0);
	const auto ground = TerrainGeneratorRegistry::create("land", parameters);
	LandSettings settings;
	settings.seed = 9;
	settings.regionSize = 1500.0f;
	const WorldVector2 somewhere(1234.0, -567.0);
	EXPECT_EQ(heightAt(*ground, somewhere), heightAt(LandTerrainGenerator(settings), somewhere));

	// The first of the usual biomes again, and one that takes the rest.
	const std::string alpine = R"({"name": "alpine",
			"climate": [{"uplift": {"min": 0.2}, "inland": {"min": 0.06}}],
			"ground": {"height": 50, "hills": 90, "peak": 220, "width": 620, "detail": 6,
				"ridged": true, "seed": 6}})";
	const std::string plain = R"({"name": "plain", "mapColor": [0.1, 0.2, 0.3],
			"colors": {"grass": [0.4, 0.5, 0.6], "soil": [0.7, 0.8, 0.9]},
			"ground": {"height": 3, "hills": 2, "width": 300, "detail": 2, "seed": 0}})";
	parameters.set("biomes", JsonValue::parse("[" + alpine + "," + plain + "]").value());
	const auto custom = TerrainGeneratorRegistry::create("land", parameters);
	LandBiomeSettings peaks = settings.biomes.front();
	peaks.colors = {};	// Left out above.
	settings.biomes = {peaks,
			{"plain", {}, 3.0f, 2.0f, 0.0f, 300.0f, 2, false, 0, {0.1f, 0.2f, 0.3f},
					{{0.4f, 0.5f, 0.6f}, {0.7f, 0.8f, 0.9f}}}};
	const LandTerrainGenerator expected(settings);
	for (int i = 0; i < 400; i++) {
		const WorldVector2 position(i * 311.0 - 60000.0, i * 173.0);
		ASSERT_EQ(heightAt(*custom, position), heightAt(expected, position));
		ASSERT_EQ(custom->biomeAt(position), expected.biomeAt(position));
		ASSERT_EQ(custom->groundColorsAt(position).soil, expected.groundColorsAt(position).soil);
	}
	parameters.set("biomes", JsonValue::parse("[" + alpine + "]").value());
	EXPECT_THROW(TerrainGeneratorRegistry::create("land", parameters), std::exception);
	parameters.set("biomes", JsonValue::parse("[" + plain + "]").value());
	EXPECT_NO_THROW(TerrainGeneratorRegistry::create("land", parameters));
	parameters.set("riverChance", 3.0);
	EXPECT_THROW(TerrainGeneratorRegistry::create("land", parameters), std::exception);
}
