#include "NavMesh.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "../platform/Log.h"
#include "../platform/VFS.h"
#include "../renders/DebugDraw.h"
#include "../renders/generic/Material.h"
#include "../renders/generic/Mesh.h"
#include "../scene/Scene.h"
#include "../scene/WorldObject.h"
#include "../scene/components/MeshComponent.h"
#include "NavAgent.h"
#include "NavInternal.h"

namespace bird {

namespace {

void validateBuildSettings(const NavMeshBuildSettings& s) {
	if (!(s.cellSize > 0.0f) || !(s.cellHeight > 0.0f)) {
		throw std::invalid_argument(
			"NavMesh::build: cellSize and cellHeight must be positive");
	}
	if (s.agentRadius < 0.0f) {
		throw std::invalid_argument("NavMesh::build: agentRadius must be non-negative");
	}
	if (!(s.agentHeight > 0.0f)) {
		throw std::invalid_argument("NavMesh::build: agentHeight must be positive");
	}
	if (s.agentMaxClimb < 0.0f) {
		throw std::invalid_argument("NavMesh::build: agentMaxClimb must be non-negative");
	}
	if (!(s.agentMaxSlope > 0.0f && s.agentMaxSlope < 90.0f)) {
		throw std::invalid_argument(
			"NavMesh::build: agentMaxSlope must be in (0, 90) degrees");
	}
	if (s.vertsPerPoly < 3 || s.vertsPerPoly > DT_VERTS_PER_POLYGON) {
		throw std::invalid_argument(
			"NavMesh::build: vertsPerPoly must be in [3, 6]");
	}
	if (s.tileSize < 16 || s.tileSize > 1024) {
		throw std::invalid_argument(
			"NavMesh::build: tileSize must be in [16, 1024] cells");
	}
}

/** Per-triangle bake role, parallel to the triangle list. */
enum TriangleRole : uint8_t { kRoleWalkable = 1, kRoleObstacle = 0 };

void appendMeshTransformed(const std::shared_ptr<Mesh>& mesh, const Matrix4& transform,
						   std::vector<Vector3>& outVerts,
						   std::vector<uint32_t>& outIndices, const char* what,
						   std::vector<uint8_t>* outRoles = nullptr,
						   uint8_t role = kRoleWalkable) {
	if (!mesh) {
		throw std::invalid_argument(std::string("NavMesh::") + what + ": null mesh");
	}
	Buffer<float>* vb = mesh->getVertexBuffer();
	if (vb == nullptr || vb->m_pData == nullptr) {
		throw std::invalid_argument(std::string("NavMesh::") + what +
									": mesh has no CPU-side vertex data");
	}
	Buffer<uint32_t>* ib = mesh->getIndexBuffer();
	if (ib == nullptr || ib->m_pData == nullptr) {
		throw std::invalid_argument(std::string("NavMesh::") + what +
									": mesh has no CPU-side index data");
	}

	const uint32_t baseVertex = static_cast<uint32_t>(outVerts.size());
	const size_t floatCount = vb->getBufferSize();
	const float* vdata = vb->m_pData.get();
	for (size_t i = 0; i + 2 < floatCount; i += 3) {
		const Vector4 worldPos =
			transform * Vector4(vdata[i], vdata[i + 1], vdata[i + 2], 1.0f);
		outVerts.emplace_back(worldPos.x, worldPos.y, worldPos.z);
	}

	const uint32_t addedVerts = static_cast<uint32_t>(outVerts.size()) - baseVertex;
	const size_t idxCount = ib->getBufferSize();
	const uint32_t* idata = ib->m_pData.get();
	for (size_t i = 0; i + 2 < idxCount; i += 3) {
		if (idata[i] >= addedVerts || idata[i + 1] >= addedVerts ||
			idata[i + 2] >= addedVerts) {
			throw std::invalid_argument(std::string("NavMesh::") + what +
										": mesh index out of range");
		}
		outIndices.push_back(baseVertex + idata[i]);
		outIndices.push_back(baseVertex + idata[i + 1]);
		outIndices.push_back(baseVertex + idata[i + 2]);
		if (outRoles) outRoles->push_back(role);
	}
}

bool hasNavAgentComponent(WorldObject* obj) {
	for (const auto& comp : obj->getComponents()) {
		if (dynamic_cast<NavAgent*>(comp.get()) != nullptr) {
			return true;
		}
	}
	return false;
}

/**
 * Resolves how one mesh of a component contributes to the bake.
 * @return false when the mesh is excluded.
 */
bool resolveContribution(MeshComponent& component, int meshIndex,
						 const std::shared_ptr<Mesh>& mesh, uint8_t& role) {
	switch (component.getNavContribution()) {
		case NavContribution::Ignore:
			return false;
		case NavContribution::Obstacle:
			role = kRoleObstacle;
			return true;
		case NavContribution::Walkable:
			role = kRoleWalkable;
			return true;
		case NavContribution::Auto:
			break;
	}
	// Auto: skinned meshes move, and blended surfaces (water, glass,
	// effects) are not ground. Both used to flood the bake (issue #32).
	if (mesh->isSkinned()) return false;
	const _ref<Material> material = component.getMaterial(meshIndex);
	if (material && (material->getBlendMode() == BlendMode::Transparent ||
					 material->getBlendMode() == BlendMode::Additive)) {
		return false;
	}
	role = kRoleWalkable;
	return true;
}

/** Snapped so that rebaking the same level yields the same origin. */
WorldVector3 bakeOriginFor(const WorldVector3& position) {
	constexpr double kGrid = 1024.0;
	return glm::floor(position / kGrid + 0.5) * kGrid;
}

/** Appends geometry relative to `origin`, which the first object found decides. */
void collectSceneGeometry(Scene* scene, std::optional<WorldVector3>& origin,
		std::vector<Vector3>& outVerts, std::vector<uint32_t>& outIndices,
		std::vector<uint8_t>& outRoles) {
	for (auto& child : scene->getChildren()) {
		WorldObject* obj = child.get();
		if (obj == nullptr) continue;

		if (obj->getType() == SCENE) {
			collectSceneGeometry(static_cast<Scene*>(obj), origin, outVerts, outIndices, outRoles);
			continue;
		}

		// Skip dynamic navigation agents so they are not baked as static obstacles.
		if (hasNavAgentComponent(obj)) continue;

		for (auto& comp : obj->getComponents()) {
			auto* meshComp = dynamic_cast<MeshComponent*>(comp.get());
			if (meshComp == nullptr) continue;

			if (obj->needsMatrixUpdate()) {
				obj->updateTransformationMatrix();
			}
			if (!origin) origin = bakeOriginFor(obj->getTransformPosition());
			const Matrix4 worldMat = obj->getRenderMatrix(*origin);
			const auto& meshes = meshComp->getMeshes();
			for (size_t m = 0; m < meshes.size(); ++m) {
				const auto& mesh = meshes[m];
				if (!mesh || !mesh->getVertexBuffer() ||
					!mesh->getVertexBuffer()->m_pData ||
					!mesh->getIndexBuffer() ||
					!mesh->getIndexBuffer()->m_pData) {
					continue;
				}
				uint8_t role = kRoleWalkable;
				if (!resolveContribution(*meshComp, static_cast<int>(m), mesh,
										 role)) {
					continue;
				}
				appendMeshTransformed(mesh, worldMat, outVerts, outIndices,
									  "buildFromScene", &outRoles, role);
			}
		}
	}
}

/** Simple byte writer for binary serialization. */
class ByteWriter {
   public:
	template <typename T>
	void write(const T& value) {
		const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
		m_buf.insert(m_buf.end(), bytes, bytes + sizeof(T));
	}

	void writeBytes(const uint8_t* data, size_t count) {
		m_buf.insert(m_buf.end(), data, data + count);
	}

	std::vector<uint8_t> take() { return std::move(m_buf); }

   private:
	std::vector<uint8_t> m_buf;
};

/** Bounds-checked byte reader for binary deserialization. */
class ByteReader {
   public:
	ByteReader(const uint8_t* data, size_t size) : m_data(data), m_size(size) {}

	template <typename T>
	bool read(T& out) {
		if (m_offset + sizeof(T) > m_size) return false;
		std::memcpy(&out, m_data + m_offset, sizeof(T));
		m_offset += sizeof(T);
		return true;
	}

	bool readBytes(uint8_t* dst, size_t count) {
		if (m_offset + count > m_size) return false;
		std::memcpy(dst, m_data + m_offset, count);
		m_offset += count;
		return true;
	}

   private:
	const uint8_t* m_data;
	size_t m_size;
	size_t m_offset = 0;
};

/** Mixes a 64-bit value into a running FNV-1a style hash for debug cache versioning. */
void hashCombine(uint64_t& seed, uint64_t value) {
	seed ^= value + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
}

uint64_t floatBits(float f) {
	uint32_t bits = 0;
	std::memcpy(&bits, &f, sizeof(bits));
	return static_cast<uint64_t>(bits);
}

uint64_t debugLayerVersion(uint64_t navVersion, const NavDebugSettings& s) {
	uint64_t h = navVersion;
	hashCombine(h, floatBits(s.heightOffset));
	hashCombine(h, floatBits(s.navMeshColor.x));
	hashCombine(h, floatBits(s.navMeshColor.y));
	hashCombine(h, floatBits(s.navMeshColor.z));
	hashCombine(h, floatBits(s.navMeshColor.w));
	hashCombine(h, floatBits(s.navMeshBoundaryColor.x));
	hashCombine(h, floatBits(s.navMeshBoundaryColor.y));
	hashCombine(h, floatBits(s.navMeshBoundaryColor.z));
	hashCombine(h, floatBits(s.navMeshBoundaryColor.w));
	return h == 0 ? 1 : h;
}

}  // namespace

NavMesh::NavMesh() : m_impl(std::make_unique<NavMeshImpl>()) {}

NavMesh::~NavMesh() = default;

namespace {

/** A finished tile, ready for dtNavMesh::addTile. Owns dtAlloc memory. */
struct BakedTile {
	unsigned char* data = nullptr;
	int size = 0;
};

/** Shared, read-only input for every tile worker. */
struct TiledBakeInput {
	const std::vector<float>* verts = nullptr;
	const std::vector<int>* tris = nullptr;
	/** Recast area per triangle (RC_WALKABLE_AREA or RC_NULL_AREA). */
	const std::vector<unsigned char>* areas = nullptr;
	/** Triangle indices overlapping each tile (with border), row-major. */
	const std::vector<std::vector<int>>* tileTriangles = nullptr;
	rcConfig base{};
	float boundsMin[3] = {0, 0, 0};
	float boundsMax[3] = {0, 0, 0};
	int tilesX = 0;
	const NavMeshBuildSettings* settings = nullptr;
};

/**
 * Runs the Recast pipeline for one tile. Returns an empty tile when the
 * area holds nothing walkable. Thread-safe: touches only its own state.
 * @throws std::runtime_error when a Recast stage fails.
 */
BakedTile bakeTile(const TiledBakeInput& in, int tx, int ty) {
	const std::vector<int>& triList =
		(*in.tileTriangles)[static_cast<size_t>(ty * in.tilesX + tx)];
	if (triList.empty()) return {};

	rcConfig cfg = in.base;
	const float tileWorld = static_cast<float>(cfg.tileSize) * cfg.cs;
	const float border = static_cast<float>(cfg.borderSize) * cfg.cs;
	cfg.bmin[0] = in.boundsMin[0] + tx * tileWorld - border;
	cfg.bmin[1] = in.boundsMin[1];
	cfg.bmin[2] = in.boundsMin[2] + ty * tileWorld - border;
	cfg.bmax[0] = in.boundsMin[0] + (tx + 1) * tileWorld + border;
	cfg.bmax[1] = in.boundsMax[1];
	cfg.bmax[2] = in.boundsMin[2] + (ty + 1) * tileWorld + border;

	// Gather this tile's triangles and their areas.
	std::vector<int> tris;
	std::vector<unsigned char> areas;
	tris.reserve(triList.size() * 3);
	areas.reserve(triList.size());
	for (int t : triList) {
		const size_t base = static_cast<size_t>(t) * 3;
		tris.push_back((*in.tris)[base]);
		tris.push_back((*in.tris)[base + 1]);
		tris.push_back((*in.tris)[base + 2]);
		areas.push_back((*in.areas)[static_cast<size_t>(t)]);
	}
	const int ntris = static_cast<int>(areas.size());
	const int nverts = static_cast<int>(in.verts->size() / 3);

	rcContext ctx(false);
	struct HeightfieldGuard {
		rcHeightfield* p = rcAllocHeightfield();
		~HeightfieldGuard() { rcFreeHeightField(p); }
	} solid;
	if (!solid.p || !rcCreateHeightfield(&ctx, *solid.p, cfg.width, cfg.height,
										 cfg.bmin, cfg.bmax, cfg.cs, cfg.ch)) {
		throw std::runtime_error("failed to create a tile heightfield");
	}
	if (!rcRasterizeTriangles(&ctx, in.verts->data(), nverts, tris.data(),
							  areas.data(), ntris, *solid.p, cfg.walkableClimb)) {
		throw std::runtime_error("failed to rasterize a tile");
	}

	const NavMeshBuildSettings& s = *in.settings;
	if (s.filterLowHangingWalkableObstacles) {
		rcFilterLowHangingWalkableObstacles(&ctx, cfg.walkableClimb, *solid.p);
	}
	if (s.filterLedgeSpans) {
		rcFilterLedgeSpans(&ctx, cfg.walkableHeight, cfg.walkableClimb, *solid.p);
	}
	if (s.filterWalkableLowHeightSpans) {
		rcFilterWalkableLowHeightSpans(&ctx, cfg.walkableHeight, *solid.p);
	}

	struct CompactGuard {
		rcCompactHeightfield* p = rcAllocCompactHeightfield();
		~CompactGuard() { rcFreeCompactHeightfield(p); }
	} chf;
	if (!chf.p || !rcBuildCompactHeightfield(&ctx, cfg.walkableHeight,
											 cfg.walkableClimb, *solid.p, *chf.p)) {
		throw std::runtime_error("failed to build a compact heightfield");
	}
	if (chf.p->spanCount == 0) return {};
	if (!rcErodeWalkableArea(&ctx, cfg.walkableRadius, *chf.p) ||
		!rcBuildDistanceField(&ctx, *chf.p) ||
		!rcBuildRegions(&ctx, *chf.p, cfg.borderSize, cfg.minRegionArea,
						cfg.mergeRegionArea)) {
		throw std::runtime_error("failed to build tile regions");
	}

	struct ContourGuard {
		rcContourSet* p = rcAllocContourSet();
		~ContourGuard() { rcFreeContourSet(p); }
	} cset;
	if (!cset.p || !rcBuildContours(&ctx, *chf.p, cfg.maxSimplificationError,
									cfg.maxEdgeLen, *cset.p)) {
		throw std::runtime_error("failed to build tile contours");
	}
	if (cset.p->nconts == 0) return {};

	struct PolyMeshGuard {
		rcPolyMesh* p = rcAllocPolyMesh();
		~PolyMeshGuard() { rcFreePolyMesh(p); }
	} pmesh;
	if (!pmesh.p || !rcBuildPolyMesh(&ctx, *cset.p, cfg.maxVertsPerPoly, *pmesh.p)) {
		throw std::runtime_error(
			"failed to build a tile polygon mesh (reduce tileSize)");
	}
	if (pmesh.p->npolys == 0) return {};
	for (int i = 0; i < pmesh.p->npolys; ++i) {
		if (pmesh.p->areas[i] == RC_WALKABLE_AREA) {
			pmesh.p->flags[i] = kNavPolyFlagWalk;
		}
	}

	struct DetailGuard {
		rcPolyMeshDetail* p = rcAllocPolyMeshDetail();
		~DetailGuard() { rcFreePolyMeshDetail(p); }
	} dmesh;
	if (!dmesh.p || !rcBuildPolyMeshDetail(&ctx, *pmesh.p, *chf.p,
										   cfg.detailSampleDist,
										   cfg.detailSampleMaxError, *dmesh.p)) {
		throw std::runtime_error("failed to build a tile detail mesh");
	}

	// Detour addresses tile vertices with 16-bit indices.
	if (pmesh.p->nverts >= 0xffff) {
		throw std::runtime_error(
			"a tile has more than 65,534 vertices (reduce tileSize)");
	}

	dtNavMeshCreateParams params{};
	params.verts = pmesh.p->verts;
	params.vertCount = pmesh.p->nverts;
	params.polys = pmesh.p->polys;
	params.polyAreas = pmesh.p->areas;
	params.polyFlags = pmesh.p->flags;
	params.polyCount = pmesh.p->npolys;
	params.nvp = pmesh.p->nvp;
	params.detailMeshes = dmesh.p->meshes;
	params.detailVerts = dmesh.p->verts;
	params.detailVertsCount = dmesh.p->nverts;
	params.detailTris = dmesh.p->tris;
	params.detailTriCount = dmesh.p->ntris;
	params.walkableHeight = s.agentHeight;
	params.walkableRadius = s.agentRadius;
	params.walkableClimb = s.agentMaxClimb;
	params.tileX = tx;
	params.tileY = ty;
	params.tileLayer = 0;
	rcVcopy(params.bmin, pmesh.p->bmin);
	rcVcopy(params.bmax, pmesh.p->bmax);
	params.cs = cfg.cs;
	params.ch = cfg.ch;
	params.buildBvTree = true;

	BakedTile tile;
	if (!dtCreateNavMeshData(&params, &tile.data, &tile.size)) {
		throw std::runtime_error("failed to create Detour data for a tile");
	}
	return tile;
}

int ceilLog2(unsigned int v) {
	int bits = 0;
	while ((1u << bits) < v) ++bits;
	return bits;
}

}  // namespace

_ref<NavMesh> NavMesh::buildTiled(const std::vector<Vector3>& vertices,
		const std::vector<uint32_t>& indices, const std::vector<uint8_t>& roles,
		const NavMeshBuildSettings& settings, const WorldVector3& origin) {
	const size_t triCount = indices.size() / 3;
	std::vector<float> flatVerts(vertices.size() * 3);
	for (size_t i = 0; i < vertices.size(); ++i) {
		flatVerts[i * 3 + 0] = vertices[i].x;
		flatVerts[i * 3 + 1] = vertices[i].y;
		flatVerts[i * 3 + 2] = vertices[i].z;
	}
	std::vector<int> flatTris(indices.size());
	for (size_t i = 0; i < indices.size(); ++i) {
		if (indices[i] >= vertices.size()) {
			throw std::invalid_argument("NavMesh::build: triangle index out of range");
		}
		flatTris[i] = static_cast<int>(indices[i]);
	}

	TiledBakeInput in;
	rcConfig& cfg = in.base;
	cfg.cs = settings.cellSize;
	cfg.ch = settings.cellHeight;
	cfg.walkableSlopeAngle = settings.agentMaxSlope;
	cfg.walkableHeight = static_cast<int>(std::ceil(settings.agentHeight / cfg.ch));
	cfg.walkableClimb = static_cast<int>(std::floor(settings.agentMaxClimb / cfg.ch));
	cfg.walkableRadius = static_cast<int>(std::ceil(settings.agentRadius / cfg.cs));
	cfg.maxEdgeLen = static_cast<int>(settings.edgeMaxLen / cfg.cs);
	cfg.maxSimplificationError = settings.edgeMaxError;
	cfg.minRegionArea = static_cast<int>(rcSqr(settings.regionMinSize));
	cfg.mergeRegionArea = static_cast<int>(rcSqr(settings.regionMergeSize));
	cfg.maxVertsPerPoly = settings.vertsPerPoly;
	cfg.detailSampleDist =
		settings.detailSampleDist < 0.9f ? 0.0f : cfg.cs * settings.detailSampleDist;
	cfg.detailSampleMaxError = cfg.ch * settings.detailSampleMaxError;
	cfg.tileSize = settings.tileSize;
	cfg.borderSize = cfg.walkableRadius + 3;  // Recast's recommended margin
	cfg.width = cfg.tileSize + cfg.borderSize * 2;
	cfg.height = cfg.tileSize + cfg.borderSize * 2;

	rcCalcBounds(flatVerts.data(), static_cast<int>(vertices.size()),
				 in.boundsMin, in.boundsMax);
	int gridW = 0;
	int gridH = 0;
	rcCalcGridSize(in.boundsMin, in.boundsMax, cfg.cs, &gridW, &gridH);
	const int tilesX = (gridW + cfg.tileSize - 1) / cfg.tileSize;
	const int tilesY = (gridH + cfg.tileSize - 1) / cfg.tileSize;
	const int tileCount = std::max(1, tilesX) * std::max(1, tilesY);
	// 32-bit poly refs: tile bits + poly bits share 22 bits.
	const int tileBits = ceilLog2(static_cast<unsigned int>(tileCount));
	if (tileBits > 14) {
		throw std::invalid_argument(
			"NavMesh::build: the area needs " + std::to_string(tileCount) +
			" tiles (limit 16384); increase tileSize or cellSize");
	}
	const int polyBits = 22 - tileBits;
	in.tilesX = std::max(1, tilesX);

	// Walkability by slope, then obstacles forced to never be walkable.
	std::vector<unsigned char> areas(triCount, 0);
	rcContext ctx(false);
	rcMarkWalkableTriangles(&ctx, cfg.walkableSlopeAngle, flatVerts.data(),
							static_cast<int>(vertices.size()), flatTris.data(),
							static_cast<int>(triCount), areas.data());
	for (size_t t = 0; t < triCount; ++t) {
		if (roles[t] == kRoleObstacle) areas[t] = RC_NULL_AREA;
	}

	// Bucket triangles into every tile their XZ bounds touch (incl. border).
	std::vector<std::vector<int>> tileTriangles(static_cast<size_t>(tileCount));
	const float tileWorld = static_cast<float>(cfg.tileSize) * cfg.cs;
	const float border = static_cast<float>(cfg.borderSize) * cfg.cs;
	for (size_t t = 0; t < triCount; ++t) {
		float minX = flatVerts[static_cast<size_t>(flatTris[t * 3]) * 3];
		float maxX = minX;
		float minZ = flatVerts[static_cast<size_t>(flatTris[t * 3]) * 3 + 2];
		float maxZ = minZ;
		for (int k = 1; k < 3; ++k) {
			const size_t v = static_cast<size_t>(flatTris[t * 3 + k]) * 3;
			minX = std::min(minX, flatVerts[v]);
			maxX = std::max(maxX, flatVerts[v]);
			minZ = std::min(minZ, flatVerts[v + 2]);
			maxZ = std::max(maxZ, flatVerts[v + 2]);
		}
		auto tileIndex = [&](float world, float origin, int count) {
			const int i = static_cast<int>(std::floor((world - origin) / tileWorld));
			return std::clamp(i, 0, std::max(1, count) - 1);
		};
		const int x0 = tileIndex(minX - border, in.boundsMin[0], tilesX);
		const int x1 = tileIndex(maxX + border, in.boundsMin[0], tilesX);
		const int z0 = tileIndex(minZ - border, in.boundsMin[2], tilesY);
		const int z1 = tileIndex(maxZ + border, in.boundsMin[2], tilesY);
		for (int z = z0; z <= z1; ++z) {
			for (int x = x0; x <= x1; ++x) {
				tileTriangles[static_cast<size_t>(z * in.tilesX + x)].push_back(
					static_cast<int>(t));
			}
		}
	}

	in.verts = &flatVerts;
	in.tris = &flatTris;
	in.areas = &areas;
	in.tileTriangles = &tileTriangles;
	in.settings = &settings;

	// Bake tiles on worker threads pulling from a shared counter.
	std::vector<BakedTile> tiles(static_cast<size_t>(tileCount));
	std::atomic<int> next{0};
	std::mutex errorMutex;
	std::string firstError;
	auto worker = [&]() {
		for (;;) {
			const int index = next.fetch_add(1);
			if (index >= tileCount) return;
			{
				std::lock_guard<std::mutex> lock(errorMutex);
				if (!firstError.empty()) return;
			}
			try {
				tiles[static_cast<size_t>(index)] =
					bakeTile(in, index % in.tilesX, index / in.tilesX);
			} catch (const std::exception& e) {
				std::lock_guard<std::mutex> lock(errorMutex);
				if (firstError.empty()) {
					firstError = "tile (" + std::to_string(index % in.tilesX) +
								 ", " + std::to_string(index / in.tilesX) +
								 "): " + e.what();
				}
			}
		}
	};
	const unsigned hardware = std::max(1u, std::thread::hardware_concurrency());
	const int workerCount =
		std::min(tileCount, static_cast<int>(std::min(hardware, 16u)));
	std::vector<std::thread> threads;
	for (int i = 1; i < workerCount; ++i) threads.emplace_back(worker);
	worker();  // the calling thread works too
	for (std::thread& t : threads) t.join();

	auto freeTiles = [&tiles]() {
		for (BakedTile& tile : tiles) {
			dtFree(tile.data);
			tile.data = nullptr;
		}
	};
	if (!firstError.empty()) {
		freeTiles();
		throw std::runtime_error("NavMesh::build: " + firstError);
	}

	auto result = _ref_mk<NavMesh>();
	NavMeshImpl& impl = *result->m_impl;
	impl.navMesh = dtAllocNavMesh();
	if (!impl.navMesh) {
		freeTiles();
		throw std::runtime_error("NavMesh::build: failed to allocate dtNavMesh");
	}
	dtNavMeshParams params{};
	rcVcopy(params.orig, in.boundsMin);
	params.tileWidth = tileWorld;
	params.tileHeight = tileWorld;
	params.maxTiles = 1 << tileBits;
	params.maxPolys = 1 << polyBits;
	if (dtStatusFailed(impl.navMesh->init(&params))) {
		freeTiles();
		throw std::runtime_error("NavMesh::build: failed to initialize dtNavMesh");
	}
	int added = 0;
	for (BakedTile& tile : tiles) {
		if (!tile.data) continue;
		if (dtStatusFailed(impl.navMesh->addTile(tile.data, tile.size,
												 DT_TILE_FREE_DATA, 0, nullptr))) {
			freeTiles();
			throw std::runtime_error("NavMesh::build: failed to add a tile");
		}
		tile.data = nullptr;  // owned by the navmesh now
		++added;
	}
	if (added == 0) {
		throw std::runtime_error(
			"NavMesh::build: no walkable polygons generated (check geometry size "
			"and build settings)");
	}

	impl.navQuery = dtAllocNavMeshQuery();
	if (!impl.navQuery ||
		dtStatusFailed(impl.navQuery->init(impl.navMesh, kNavMaxQueryNodes))) {
		throw std::runtime_error(
			"NavMesh::build: failed to initialize dtNavMeshQuery");
	}
	impl.buildSettings = settings;
	impl.origin = origin;
	impl.version = DebugDrawList::newVersion();
	return result;
}

namespace {

/** Shared input validation for every public build entry point. */
void validateGeometry(const std::vector<Vector3>& vertices,
					  const std::vector<uint32_t>& indices, const char* what) {
	if (vertices.empty() || indices.empty()) {
		throw std::invalid_argument(std::string("NavMesh::") + what +
									": input geometry is empty");
	}
	if (indices.size() % 3 != 0) {
		throw std::invalid_argument(std::string("NavMesh::") + what +
									": index count must be a multiple of 3");
	}
}

}  // namespace

_ref<NavMesh> NavMesh::build(const std::vector<Vector3>& vertices,
		const std::vector<uint32_t>& indices, const NavMeshBuildSettings& settings,
		const WorldVector3& origin) {
	validateBuildSettings(settings);
	validateGeometry(vertices, indices, "build");
	return buildTiled(vertices, indices, std::vector<uint8_t>(indices.size() / 3, kRoleWalkable),
			settings, origin);
}

_ref<NavMesh> NavMesh::buildFromMeshes(const std::vector<_ref<Mesh>>& meshes,
									   const NavMeshBuildSettings& settings) {
	if (meshes.empty()) {
		throw std::invalid_argument("NavMesh::buildFromMeshes: meshes list is empty");
	}
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	const Matrix4 identity(1.0f);
	for (const auto& mesh : meshes) {
		appendMeshTransformed(mesh, identity, verts, indices, "buildFromMeshes");
	}
	return build(verts, indices, settings);
}

_ref<NavMesh> NavMesh::buildFromScene(Scene* scene,
									  const NavMeshBuildSettings& settings) {
	if (scene == nullptr) {
		throw std::invalid_argument("NavMesh::buildFromScene: scene is null");
	}
	validateBuildSettings(settings);
	std::vector<Vector3> verts;
	std::vector<uint32_t> indices;
	std::vector<uint8_t> roles;
	std::optional<WorldVector3> origin;
	collectSceneGeometry(scene, origin, verts, indices, roles);
	if (verts.empty() || indices.empty()) {
		throw std::invalid_argument(
			"NavMesh::buildFromScene: scene contains no bakeable MeshComponent geometry");
	}
	return buildTiled(verts, indices, roles, settings, *origin);
}

std::vector<uint8_t> NavMesh::serialize() const {
	if (!isValid()) return {};

	const dtNavMesh* mesh = m_impl->navMesh;
	ByteWriter writer;

	// Header
	writer.write(kNavBinaryMagic);
	writer.write(kNavBinaryVersion);

	// Build settings (written field-by-field for layout independence)
	const NavMeshBuildSettings& s = m_impl->buildSettings;
	writer.write(s.cellSize);
	writer.write(s.cellHeight);
	writer.write(s.agentRadius);
	writer.write(s.agentHeight);
	writer.write(s.agentMaxClimb);
	writer.write(s.agentMaxSlope);
	writer.write(s.regionMinSize);
	writer.write(s.regionMergeSize);
	writer.write(s.edgeMaxLen);
	writer.write(s.edgeMaxError);
	writer.write(static_cast<int32_t>(s.vertsPerPoly));
	writer.write(s.detailSampleDist);
	writer.write(s.detailSampleMaxError);
	writer.write(static_cast<uint8_t>(s.filterLowHangingWalkableObstacles ? 1 : 0));
	writer.write(static_cast<uint8_t>(s.filterLedgeSpans ? 1 : 0));
	writer.write(static_cast<uint8_t>(s.filterWalkableLowHeightSpans ? 1 : 0));
	writer.write(static_cast<int32_t>(s.tileSize));
	writer.write(m_impl->origin.x);
	writer.write(m_impl->origin.y);
	writer.write(m_impl->origin.z);

	// Detour navmesh params
	const dtNavMeshParams* params = mesh->getParams();
	writer.write(*params);

	// Count populated tiles
	int32_t numTiles = 0;
	for (int i = 0; i < mesh->getMaxTiles(); ++i) {
		const dtMeshTile* tile = mesh->getTile(i);
		if (tile && tile->header && tile->dataSize > 0) {
			++numTiles;
		}
	}
	writer.write(numTiles);

	// Write each tile
	for (int i = 0; i < mesh->getMaxTiles(); ++i) {
		const dtMeshTile* tile = mesh->getTile(i);
		if (!tile || !tile->header || tile->dataSize <= 0) continue;

		const uint32_t tileRef = static_cast<uint32_t>(mesh->getTileRef(tile));
		const int32_t dataSize = static_cast<int32_t>(tile->dataSize);
		writer.write(tileRef);
		writer.write(dataSize);
		writer.writeBytes(tile->data, static_cast<size_t>(tile->dataSize));
	}

	return writer.take();
}

_ref<NavMesh> NavMesh::deserialize(const uint8_t* data, size_t size) {
	if (data == nullptr || size == 0) return nullptr;

	ByteReader reader(data, size);

	uint32_t magic = 0;
	uint32_t version = 0;
	if (!reader.read(magic) || !reader.read(version)) return nullptr;
	if (magic != kNavBinaryMagic || version < 1 || version > kNavBinaryVersion) {
		return nullptr;
	}

	NavMeshBuildSettings s{};
	int32_t vertsPerPoly = 6;
	uint8_t fLowHanging = 1;
	uint8_t fLedge = 1;
	uint8_t fLowHeight = 1;
	if (!reader.read(s.cellSize) || !reader.read(s.cellHeight) ||
		!reader.read(s.agentRadius) || !reader.read(s.agentHeight) ||
		!reader.read(s.agentMaxClimb) || !reader.read(s.agentMaxSlope) ||
		!reader.read(s.regionMinSize) || !reader.read(s.regionMergeSize) ||
		!reader.read(s.edgeMaxLen) || !reader.read(s.edgeMaxError) ||
		!reader.read(vertsPerPoly) || !reader.read(s.detailSampleDist) ||
		!reader.read(s.detailSampleMaxError) || !reader.read(fLowHanging) ||
		!reader.read(fLedge) || !reader.read(fLowHeight)) {
		return nullptr;
	}
	s.vertsPerPoly = static_cast<int>(vertsPerPoly);
	s.filterLowHangingWalkableObstacles = fLowHanging != 0;
	s.filterLedgeSpans = fLedge != 0;
	s.filterWalkableLowHeightSpans = fLowHeight != 0;
	if (version >= 2) {
		int32_t tileSize = 0;
		if (!reader.read(tileSize)) return nullptr;
		s.tileSize = static_cast<int>(tileSize);
	}

	WorldVector3 origin(0.0);
	if (version >= 3) {
		if (!reader.read(origin.x) || !reader.read(origin.y) || !reader.read(origin.z))
			return nullptr;
		if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z)) {
			return nullptr;
		}
	}

	dtNavMeshParams params{};
	int32_t numTiles = 0;
	if (!reader.read(params) || !reader.read(numTiles) || numTiles <= 0) {
		return nullptr;
	}

	auto result = _ref_mk<NavMesh>();
	result->m_impl->navMesh = dtAllocNavMesh();
	if (!result->m_impl->navMesh) return nullptr;

	if (dtStatusFailed(result->m_impl->navMesh->init(&params))) {
		return nullptr;
	}

	for (int32_t i = 0; i < numTiles; ++i) {
		uint32_t tileRef = 0;
		int32_t dataSize = 0;
		if (!reader.read(tileRef) || !reader.read(dataSize) || dataSize <= 0) {
			return nullptr;
		}
		auto* tileData = static_cast<unsigned char*>(
			dtAlloc(static_cast<size_t>(dataSize), DT_ALLOC_PERM));
		if (!tileData) return nullptr;

		if (!reader.readBytes(tileData, static_cast<size_t>(dataSize))) {
			dtFree(tileData);
			return nullptr;
		}
		dtStatus status = result->m_impl->navMesh->addTile(
			tileData, dataSize, DT_TILE_FREE_DATA, static_cast<dtTileRef>(tileRef),
			nullptr);
		if (dtStatusFailed(status)) {
			dtFree(tileData);
			return nullptr;
		}
	}

	result->m_impl->navQuery = dtAllocNavMeshQuery();
	if (!result->m_impl->navQuery ||
		dtStatusFailed(
			result->m_impl->navQuery->init(result->m_impl->navMesh, kNavMaxQueryNodes))) {
		return nullptr;
	}

	result->m_impl->buildSettings = s;
	result->m_impl->origin = origin;
	result->m_impl->version = DebugDrawList::newVersion();
	return result;
}

bool NavMesh::saveToFile(const std::string& path) const {
	std::vector<uint8_t> bytes = serialize();
	if (bytes.empty()) return false;

	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out.is_open()) return false;
	out.write(reinterpret_cast<const char*>(bytes.data()),
			  static_cast<std::streamsize>(bytes.size()));
	return out.good();
}

_ref<NavMesh> NavMesh::loadFromFile(const std::string& path) {
	if (auto vfsBytes = platform::VFS::get().readFile(path)) {
		return deserialize(vfsBytes->data(), vfsBytes->size());
	}
	std::ifstream in(path, std::ios::binary | std::ios::ate);
	if (!in.is_open()) return nullptr;
	const std::streamsize sz = in.tellg();
	if (sz <= 0) return nullptr;
	in.seekg(0, std::ios::beg);
	std::vector<uint8_t> bytes(static_cast<size_t>(sz));
	if (!in.read(reinterpret_cast<char*>(bytes.data()), sz)) return nullptr;
	return deserialize(bytes.data(), bytes.size());
}

NavPath NavMesh::findPath(
		const WorldVector3& start, const WorldVector3& end, const Vector3& searchExtents) const {
	if (!isValid()) return NavPath();

	dtQueryFilter filter;
	filter.setIncludeFlags(kNavPolyFlagWalk);
	filter.setExcludeFlags(0);

	float startPos[3], endPos[3], extents[3];
	toRecast(start, m_impl->origin, startPos);
	toRecast(end, m_impl->origin, endPos);
	toRecast(searchExtents, extents);

	dtPolyRef startRef = 0;
	dtPolyRef endRef = 0;
	float nearestStart[3] = {};
	float nearestEnd[3] = {};

	if (dtStatusFailed(m_impl->navQuery->findNearestPoly(
			startPos, extents, &filter, &startRef, nearestStart)) ||
		startRef == 0) {
		return NavPath();
	}
	if (dtStatusFailed(m_impl->navQuery->findNearestPoly(
			endPos, extents, &filter, &endRef, nearestEnd)) ||
		endRef == 0) {
		return NavPath();
	}

	dtPolyRef polyPath[kNavMaxPathPolys];
	int polyCount = 0;
	dtStatus pathStatus = m_impl->navQuery->findPath(
		startRef, endRef, nearestStart, nearestEnd, &filter, polyPath, &polyCount,
		kNavMaxPathPolys);
	if (dtStatusFailed(pathStatus) || polyCount == 0) {
		return NavPath();
	}

	const bool partial =
		dtStatusDetail(pathStatus, DT_PARTIAL_RESULT) || (polyPath[polyCount - 1] != endRef);

	// If the path is partial, clamp the final position to the last reached polygon.
	float actualEnd[3] = {nearestEnd[0], nearestEnd[1], nearestEnd[2]};
	if (partial) {
		m_impl->navQuery->closestPointOnPoly(polyPath[polyCount - 1], nearestEnd,
											 actualEnd, nullptr);
	}

	float straightPath[kNavMaxPathPolys * 3];
	unsigned char straightFlags[kNavMaxPathPolys];
	dtPolyRef straightPolys[kNavMaxPathPolys];
	int straightCount = 0;

	dtStatus straightStatus = m_impl->navQuery->findStraightPath(
		nearestStart, actualEnd, polyPath, polyCount, straightPath, straightFlags,
		straightPolys, &straightCount, kNavMaxPathPolys);
	if (dtStatusFailed(straightStatus) || straightCount == 0) {
		return NavPath();
	}

	std::vector<WorldVector3> points;
	points.reserve(static_cast<size_t>(straightCount));
	for (int i = 0; i < straightCount; ++i) {
		points.push_back(fromRecast(&straightPath[i * 3], m_impl->origin));
	}

	return NavPath(std::move(points), partial);
}

std::optional<NavPoint> NavMesh::findNearestPoint(
		const WorldVector3& position, const Vector3& searchExtents) const {
	if (!isValid()) return std::nullopt;

	dtQueryFilter filter;
	filter.setIncludeFlags(kNavPolyFlagWalk);
	filter.setExcludeFlags(0);

	float pos[3], extents[3], nearest[3];
	toRecast(position, m_impl->origin, pos);
	toRecast(searchExtents, extents);

	dtPolyRef ref = 0;
	if (dtStatusFailed(
			m_impl->navQuery->findNearestPoly(pos, extents, &filter, &ref, nearest)) ||
		ref == 0) {
		return std::nullopt;
	}

	NavPoint pt;
	pt.position = fromRecast(nearest, m_impl->origin);
	pt.polyRef = static_cast<uint32_t>(ref);
	return pt;
}

bool NavMesh::isValid() const {
	return m_impl && m_impl->navMesh != nullptr && m_impl->navQuery != nullptr;
}

int NavMesh::getTileCount() const {
	if (!isValid()) return 0;
	int count = 0;
	const dtNavMesh* mesh = m_impl->navMesh;
	for (int i = 0; i < mesh->getMaxTiles(); ++i) {
		const dtMeshTile* tile = mesh->getTile(i);
		if (tile && tile->header) ++count;
	}
	return count;
}

int NavMesh::getPolyCount() const {
	if (!isValid()) return 0;
	int count = 0;
	const dtNavMesh* mesh = m_impl->navMesh;
	for (int i = 0; i < mesh->getMaxTiles(); ++i) {
		const dtMeshTile* tile = mesh->getTile(i);
		if (tile && tile->header) {
			count += tile->header->polyCount;
		}
	}
	return count;
}

const NavMeshBuildSettings& NavMesh::getBuildSettings() const {
	return m_impl->buildSettings;
}

const WorldVector3& NavMesh::getOrigin() const {
	return m_impl->origin;
}

uint64_t NavMesh::getVersion() const {
	return m_impl->version;
}

void NavMesh::debugDraw(DebugDrawList& out, const NavDebugSettings& settings) const {
	if (!isValid() || !settings.drawNavMesh) return;

	DebugDrawLayer& layer = out.cachedLayer(this);
	const uint64_t targetVersion = debugLayerVersion(m_impl->version, settings);
	if (layer.version == targetVersion) return;

	layer.vertices.clear();
	layer.origin = m_impl->origin;
	const dtNavMesh* mesh = m_impl->navMesh;
	const float lift = settings.heightOffset;

	for (int t = 0; t < mesh->getMaxTiles(); ++t) {
		const dtMeshTile* tile = mesh->getTile(t);
		if (!tile || !tile->header) continue;

		for (int p = 0; p < tile->header->polyCount; ++p) {
			const dtPoly* poly = &tile->polys[p];
			if (poly->getType() == DT_POLYTYPE_OFFMESH_CONNECTION) continue;

			for (unsigned int j = 0; j < poly->vertCount; ++j) {
				const unsigned int next = (j + 1) % poly->vertCount;
				const float* v0 = &tile->verts[poly->verts[j] * 3];
				const float* v1 = &tile->verts[poly->verts[next] * 3];

				const bool isBoundary = (poly->neis[j] == 0);
				const Vector4& color =
					isBoundary ? settings.navMeshBoundaryColor : settings.navMeshColor;

				layer.vertices.push_back(
					{Vector3(v0[0], v0[1] + lift, v0[2]), color});
				layer.vertices.push_back(
					{Vector3(v1[0], v1[1] + lift, v1[2]), color});
			}
		}
	}

	layer.version = targetVersion;
}

NavMeshImpl& NavMesh::_impl() {
	return *m_impl;
}

const NavMeshImpl& NavMesh::_impl() const {
	return *m_impl;
}

}  // namespace bird
