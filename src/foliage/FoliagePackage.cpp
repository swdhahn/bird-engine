#include "FoliagePackage.h"

#include <cstring>
#include <fstream>
#include <stdexcept>

#include "../platform/VFS.h"
#include "FoliageMaterial.h"

namespace bird::format {

namespace {

constexpr char kMagic[4] = {'B', 'F', 'O', 'L'};
constexpr uint32_t kVersion = 2;
constexpr uint32_t kMaxPrototypes = 4096;
constexpr uint32_t kMaxString = 4096;
constexpr uint32_t kMaxInstances = 100000000;

class Writer {
   public:
	template <typename T>
	void put(const T& value) {
		const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
		m_bytes.insert(m_bytes.end(), bytes, bytes + sizeof(T));
	}
	void putString(const std::string& text) {
		put(static_cast<uint32_t>(text.size()));
		m_bytes.insert(m_bytes.end(), text.begin(), text.end());
	}
	const std::vector<uint8_t>& bytes() const {
		return m_bytes;
	}

   private:
	std::vector<uint8_t> m_bytes;
};

class Reader {
   public:
	explicit Reader(std::vector<uint8_t> bytes) : m_bytes(std::move(bytes)) {}
	template <typename T>
	T get() {
		if (m_offset + sizeof(T) > m_bytes.size()) fail("truncated");
		T value;
		std::memcpy(&value, m_bytes.data() + m_offset, sizeof(T));
		m_offset += sizeof(T);
		return value;
	}
	std::string getString() {
		const uint32_t size = get<uint32_t>();
		if (size > kMaxString) fail("implausible string length");
		if (m_offset + size > m_bytes.size()) fail("truncated");
		std::string text(reinterpret_cast<const char*>(m_bytes.data() + m_offset), size);
		m_offset += size;
		return text;
	}
	void expectEnd() const {
		if (m_offset != m_bytes.size()) fail("trailing bytes");
	}
	[[noreturn]] static void fail(const char* reason) {
		throw std::runtime_error(std::string("BFOL: ") + reason);
	}

   private:
	std::vector<uint8_t> m_bytes;
	size_t m_offset = 0;
};

}  // namespace

FoliageFilePrototype describePrototype(const FoliagePrototype& prototype) {
	FoliageFilePrototype stored;
	stored.lod0Path = prototype.getLodPath(0);
	if (stored.lod0Path.empty()) {
		throw std::logic_error("FoliageSystem: prototype '" + prototype.getName() +
							   "' was built from in-memory meshes and cannot be saved");
	}
	stored.name = prototype.getName();
	bool generated = true;
	for (uint32_t level = 1; level < prototype.getLodCount(); level++) {
		if (!prototype.getLodPath(level).empty()) generated = false;
	}
	stored.generatedLods = generated && prototype.getLodCount() > 1 ? prototype.getLodCount() : 0;
	for (uint32_t level = 0; level < prototype.getLodCount(); level++) {
		if (level > 0 && stored.generatedLods == 0 && prototype.getLodPath(level).empty()) {
			throw std::logic_error("FoliageSystem: prototype '" + prototype.getName() +
								   "' mixes generated and in-memory levels and cannot be saved");
		}
		FoliageFileLod lod;
		lod.path = level == 0 ? std::string() : prototype.getLodPath(level);
		lod.screenSize = prototype.getLodScreenSize(level);
		stored.lods.push_back(lod);
	}
	stored.vertexShader = prototype.getVertexShader();
	if (const auto& material = prototype.getMaterial()) {
		auto* foliageMaterial = dynamic_cast<FoliageMaterial*>(material.get());
		if (foliageMaterial == nullptr) {
			throw std::logic_error("FoliageSystem: prototype '" + prototype.getName() +
								   "' overrides its material with a non-foliage material, "
								   "which cannot be saved");
		}
		stored.materialVertex = foliageMaterial->getVertexShaderPath();
		stored.materialFragment = foliageMaterial->getFragmentShaderPath();
		FoliageFileMaterial& m = stored.material;
		m.baseColor = foliageMaterial->getBaseColor();
		m.metallic = foliageMaterial->getMetallic();
		m.roughness = foliageMaterial->getRoughness();
		m.emissive = foliageMaterial->getEmissive();
		m.emissiveStrength = foliageMaterial->getEmissiveStrength();
		m.alphaCutoff = foliageMaterial->getAlphaCutoff();
		for (uint32_t i = 0; i < m.parameters.size(); i++) {
			m.parameters[i] = foliageMaterial->getParameter(i);
		}
		m.blendMode = static_cast<uint8_t>(foliageMaterial->getBlendMode());
		m.doubleSided = foliageMaterial->isDoubleSided() ? 1 : 0;
	}
	stored.densityStart = prototype.getDensityStart();
	stored.densityEnd = prototype.getDensityEnd();
	stored.densityFloor = prototype.getDensityFloor();
	stored.densityFadeWidth = prototype.getDensityFadeWidth();
	stored.crossfadeWidth = prototype.getCrossfadeWidth();
	stored.maxDrawDistance = prototype.getMaxDrawDistance();
	stored.impostorMode = static_cast<uint8_t>(prototype.getImpostorMode());
	stored.impostorFrameSize = prototype.getImpostorFrameSize();
	stored.castShadows = prototype.getCastShadows() ? 1 : 0;
	stored.shadowDistance = prototype.getShadowDistance();
	stored.shadowLodBias = prototype.getShadowLodBias();
	stored.swayAmplitude = prototype.getSwayAmplitude();
	stored.translucency = prototype.getTranslucency();
	stored.interactionStrength = prototype.getInteractionStrength();
	stored.collisionKind = static_cast<uint8_t>(prototype.getCollisionKind());
	stored.collisionRadius = prototype.getCollisionRadius();
	stored.collisionHeight = prototype.getCollisionHeight();
	stored.chunkSize = prototype.getChunkSize();
	return stored;
}

std::shared_ptr<FoliagePrototype> buildPrototype(const FoliageFilePrototype& stored) {
	auto prototype = FoliagePrototype::create(stored.lod0Path);
	prototype->setName(stored.name);
	if (stored.generatedLods > 1) {
		prototype->generateLods(stored.generatedLods);
	} else {
		for (size_t level = 1; level < stored.lods.size(); level++) {
			prototype->addLod(stored.lods[level].path, stored.lods[level].screenSize);
		}
	}
	for (size_t level = 0; level < stored.lods.size() && level < prototype->getLodCount();
			level++) {
		prototype->setLodScreenSize(static_cast<uint32_t>(level), stored.lods[level].screenSize);
	}
	if (!stored.vertexShader.empty()) prototype->setVertexShader(stored.vertexShader);
	if (!stored.materialVertex.empty() && !stored.materialFragment.empty()) {
		auto material = FoliageMaterial::create(stored.materialVertex, stored.materialFragment);
		const FoliageFileMaterial& m = stored.material;
		material->setBaseColor(m.baseColor).setMetallic(m.metallic).setRoughness(m.roughness);
		material->setEmissive(m.emissive).setEmissiveStrength(m.emissiveStrength);
		material->setAlphaCutoff(m.alphaCutoff).setDoubleSided(m.doubleSided != 0);
		material->setBlendMode(static_cast<BlendMode>(m.blendMode));
		for (uint32_t i = 0; i < m.parameters.size(); i++)
			material->setParameter(i, m.parameters[i]);
		prototype->setMaterial(std::move(material));
	}
	prototype->setDensityFalloff(stored.densityStart, stored.densityEnd, stored.densityFloor);
	prototype->setDensityFadeWidth(stored.densityFadeWidth);
	prototype->setCrossfadeWidth(stored.crossfadeWidth);
	prototype->setMaxDrawDistance(stored.maxDrawDistance);
	if (stored.impostorMode > 2) throw std::runtime_error("BFOL: unknown impostor mode");
	prototype->setImpostorMode(static_cast<FoliageImpostorMode>(stored.impostorMode));
	prototype->setImpostorFrameSize(stored.impostorFrameSize);
	prototype->setCastShadows(stored.castShadows != 0);
	prototype->setShadowDistance(stored.shadowDistance);
	prototype->setShadowLodBias(stored.shadowLodBias);
	prototype->setSwayAmplitude(stored.swayAmplitude);
	prototype->setTranslucency(stored.translucency);
	prototype->setInteractionStrength(stored.interactionStrength);
	if (stored.collisionKind > 3) throw std::runtime_error("BFOL: unknown collision kind");
	prototype->setCollision(static_cast<FoliageCollisionKind>(stored.collisionKind),
			stored.collisionRadius, stored.collisionHeight);
	prototype->setChunkSize(stored.chunkSize);
	return prototype;
}

void writeFoliageFile(const std::string& path, const FoliageFileData& data) {
	Writer w;
	for (char c : kMagic) w.put(c);
	w.put(kVersion);
	w.put(data.collisionRadius);
	w.put(static_cast<uint8_t>(data.trampleEnabled ? 1 : 0));
	w.put(data.trampleExtent);
	w.put(data.trampleRecovery);
	w.put(static_cast<uint32_t>(data.prototypes.size()));
	for (const FoliageFilePrototype& p : data.prototypes) {
		w.putString(p.lod0Path);
		if (p.lod0Path.empty()) continue;
		w.putString(p.name);
		w.put(static_cast<uint32_t>(p.lods.size()));
		for (const FoliageFileLod& lod : p.lods) {
			w.putString(lod.path);
			w.put(lod.screenSize);
		}
		w.put(p.generatedLods);
		w.putString(p.vertexShader);
		w.putString(p.materialVertex);
		w.putString(p.materialFragment);
		FoliageFileMaterial material = p.material;
		for (const float* value : material.values()) w.put(*value);
		for (const Vector4& parameter : material.parameters) {
			for (int i = 0; i < 4; i++) w.put(parameter[i]);
		}
		w.put(material.blendMode);
		w.put(material.doubleSided);
		w.put(p.densityStart);
		w.put(p.densityEnd);
		w.put(p.densityFloor);
		w.put(p.densityFadeWidth);
		w.put(p.crossfadeWidth);
		w.put(p.maxDrawDistance);
		w.put(p.impostorMode);
		w.put(p.impostorFrameSize);
		w.put(p.castShadows);
		w.put(p.shadowDistance);
		w.put(p.shadowLodBias);
		w.put(p.swayAmplitude);
		w.put(p.translucency);
		w.put(p.interactionStrength);
		w.put(p.collisionKind);
		w.put(p.collisionRadius);
		w.put(p.collisionHeight);
		w.put(p.chunkSize);
		w.put(p.nextId);
		w.put(static_cast<uint32_t>(p.instances.size()));
		for (const FoliageInstance& i : p.instances) {
			w.put(i.position.x);
			w.put(i.position.y);
			w.put(i.position.z);
			w.put(i.rotation.x);
			w.put(i.rotation.y);
			w.put(i.rotation.z);
			w.put(i.rotation.w);
			w.put(i.scale);
			w.put(i.tint);
			w.put(i.id);
		}
	}
	std::ofstream out(path, std::ios::binary | std::ios::trunc);
	if (!out) throw std::runtime_error("BFOL: cannot write " + path);
	out.write(reinterpret_cast<const char*>(w.bytes().data()),
			static_cast<std::streamsize>(w.bytes().size()));
	if (!out) throw std::runtime_error("BFOL: failed writing " + path);
}

FoliageFileData readFoliageFile(const std::string& path) {
	auto bytes = platform::VFS::get().readFile(path);
	if (!bytes) throw std::runtime_error("BFOL: cannot open " + path);
	Reader r(std::move(*bytes));
	char magic[4];
	for (char& c : magic) c = r.get<char>();
	if (std::memcmp(magic, kMagic, 4) != 0) Reader::fail("bad magic");
	const uint32_t version = r.get<uint32_t>();
	if (version < 1 || version > kVersion) Reader::fail("unknown version");
	FoliageFileData data;
	data.collisionRadius = r.get<float>();
	data.trampleEnabled = r.get<uint8_t>() != 0;
	data.trampleExtent = r.get<float>();
	data.trampleRecovery = r.get<float>();
	const uint32_t prototypeCount = r.get<uint32_t>();
	if (prototypeCount > kMaxPrototypes) Reader::fail("implausible prototype count");
	for (uint32_t index = 0; index < prototypeCount; index++) {
		FoliageFilePrototype p;
		p.lod0Path = r.getString();
		if (p.lod0Path.empty()) {
			data.prototypes.push_back(std::move(p));
			continue;
		}
		p.name = r.getString();
		const uint32_t lodCount = r.get<uint32_t>();
		if (lodCount == 0 || lodCount > FOLIAGE_MAX_LODS) Reader::fail("implausible level count");
		for (uint32_t level = 0; level < lodCount; level++) {
			FoliageFileLod lod;
			lod.path = r.getString();
			lod.screenSize = r.get<float>();
			p.lods.push_back(std::move(lod));
		}
		p.generatedLods = r.get<uint32_t>();
		if (p.generatedLods > FOLIAGE_MAX_LODS) Reader::fail("implausible generated level count");
		p.vertexShader = r.getString();
		p.materialVertex = r.getString();
		p.materialFragment = r.getString();
		if (version >= 2) {
			FoliageFileMaterial& m = p.material;
			for (float* value : m.values()) *value = r.get<float>();
			for (Vector4& parameter : m.parameters) {
				for (int i = 0; i < 4; i++) parameter[i] = r.get<float>();
			}
			m.blendMode = r.get<uint8_t>();
			m.doubleSided = r.get<uint8_t>();
			if (m.blendMode > static_cast<uint8_t>(BlendMode::Additive)) {
				Reader::fail("unknown blend mode");
			}
		}
		p.densityStart = r.get<float>();
		p.densityEnd = r.get<float>();
		p.densityFloor = r.get<float>();
		p.densityFadeWidth = r.get<float>();
		p.crossfadeWidth = r.get<float>();
		p.maxDrawDistance = r.get<float>();
		p.impostorMode = r.get<uint8_t>();
		p.impostorFrameSize = r.get<uint32_t>();
		p.castShadows = r.get<uint8_t>();
		p.shadowDistance = r.get<float>();
		p.shadowLodBias = r.get<uint32_t>();
		p.swayAmplitude = r.get<float>();
		p.translucency = r.get<float>();
		p.interactionStrength = r.get<float>();
		p.collisionKind = r.get<uint8_t>();
		p.collisionRadius = r.get<float>();
		p.collisionHeight = r.get<float>();
		p.chunkSize = r.get<float>();
		p.nextId = r.get<uint32_t>();
		const uint32_t instanceCount = r.get<uint32_t>();
		if (instanceCount > kMaxInstances) Reader::fail("implausible instance count");
		p.instances.reserve(instanceCount);
		for (uint32_t i = 0; i < instanceCount; i++) {
			FoliageInstance instance;
			instance.position.x = r.get<float>();
			instance.position.y = r.get<float>();
			instance.position.z = r.get<float>();
			instance.rotation.x = r.get<float>();
			instance.rotation.y = r.get<float>();
			instance.rotation.z = r.get<float>();
			instance.rotation.w = r.get<float>();
			instance.scale = r.get<float>();
			instance.tint = r.get<float>();
			instance.id = r.get<uint32_t>();
			instance.rank =
					foliage::halfToFloat(foliage::floatToHalf(foliage::rankFromId(instance.id)));
			p.instances.push_back(instance);
		}
		data.prototypes.push_back(std::move(p));
	}
	r.expectEnd();
	return data;
}

}  // namespace bird::format
