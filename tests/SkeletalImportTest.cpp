#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <gtest/gtest.h>

#include <assimp/Importer.hpp>
#include <cmath>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>

#include "../src/animation/skeletal/SkeletalAnimator.h"
#include "../src/animation/skeletal/SkeletalAsset.h"
#include "SkeletalImport.h"

using namespace bird;

namespace {

/*
 * Minimal rigged glTF (generated, embedded buffer): an "Armature" node
 * holding a two-joint chain root -> tip (tip one unit up), a skinned
 * triangle, and a one-second "Swing" clip rotating root 90 degrees about Z.
 * Vertex 0 = (0,1,0) follows tip, 1 = (0,0,0) follows root, 2 = (1,0,0)
 * is split half/half.
 */
const char* const kRiggedTriangle =
	R"GLTF({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,3]}],"nodes":[{"name":"Armatu)GLTF"
	R"GLTF(re","children":[1]},{"name":"root","children":[2]},{"name":"tip","translation":[0,1,0]},)GLTF"
	R"GLTF({"name":"Mesh","mesh":0,"skin":0}],"meshes":[{"primitives":[{"attributes":{"POSITION":0,)GLTF"
	R"GLTF("JOINTS_0":2,"WEIGHTS_0":3},"indices":1}]}],"skins":[{"joints":[1,2],"inverseBindMatrice)GLTF"
	R"GLTF(s":4,"skeleton":1}],"animations":[{"name":"Swing","channels":[{"sampler":0,"target":{"no)GLTF"
	R"GLTF(de":1,"path":"rotation"}}],"samplers":[{"input":5,"output":6,"interpolation":"LINEAR"}]})GLTF"
	R"GLTF(],"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0)GLTF"
	R"GLTF(],"max":[1,1,0]},{"bufferView":1,"componentType":5123,"count":3,"type":"SCALAR"},{"buffe)GLTF"
	R"GLTF(rView":2,"componentType":5121,"count":3,"type":"VEC4"},{"bufferView":3,"componentType":5)GLTF"
	R"GLTF(126,"count":3,"type":"VEC4"},{"bufferView":4,"componentType":5126,"count":2,"type":"MAT4)GLTF"
	R"GLTF("},{"bufferView":5,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},{)GLTF"
	R"GLTF("bufferView":6,"componentType":5126,"count":2,"type":"VEC4"}],"bufferViews":[{"buffer":0)GLTF"
	R"GLTF(,"byteOffset":0,"byteLength":36,"target":34962},{"buffer":0,"byteOffset":36,"byteLength")GLTF"
	R"GLTF(:6,"target":34963},{"buffer":0,"byteOffset":44,"byteLength":12,"target":34962},{"buffer")GLTF"
	R"GLTF(:0,"byteOffset":56,"byteLength":48,"target":34962},{"buffer":0,"byteOffset":104,"byteLen)GLTF"
	R"GLTF(gth":128},{"buffer":0,"byteOffset":232,"byteLength":8},{"buffer":0,"byteOffset":240,"byt)GLTF"
	R"GLTF(eLength":32}],"buffers":[{"byteLength":272,"uri":"data:application/octet-stream;base64,A)GLTF"
	R"GLTF(AAAAAAAgD8AAAAAAAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAABAAIAAAABAAAAAAAAAAABAAAAAIA/AAAAAAAAA)GLTF"
	R"GLTF(AAAAAAAAACAPwAAAAAAAAAAAAAAAAAAAD8AAAA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAAAAAAAAAAgD8AAAAAA)GLTF"
	R"GLTF(AAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAAAAAAIA/AACAPwAAAAAAAAAAAAAAAAAAAAAAAIA/AAAAAAAAA)GLTF"
	R"GLTF(AAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAgL8AAAAAAACAPwAAAAAAAIA/AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAA8)GLTF"
	R"GLTF(wQ1P/MENT8="}]})GLTF";

const aiScene* importRig(Assimp::Importer& importer) {
	const std::string data(kRiggedTriangle);
	return importer.ReadFileFromMemory(
		data.data(), data.size(),
		aiProcess_Triangulate | aiProcess_JoinIdenticalVertices |
			aiProcess_LimitBoneWeights,
		"gltf");
}

Vector3 skin(const SkeletalAnimator& animator, const SkinStream& skin,
			 size_t vertex, Vector3 position) {
	Vector3 result(0.0f);
	for (int i = 0; i < 4; ++i) {
		const float w = skin.weights[vertex][i];
		if (w == 0.0f) continue;
		const Matrix3x4& m = animator.getSkinningPalette()[skin.joints[vertex][i]];
		result += w * Vector3(Vector4(position, 1.0f) * m);
	}
	return result;
}

/** An FBX joint: a LimbNode with the given properties. */
std::string fbxJoint(int id, const std::string& name, const std::string& properties) {
	return "Model: " + std::to_string(id) + ", \"Model::" + name +
		   "\", \"LimbNode\" {\n Version: 232\n Properties70: {\n"
		   "P: \"RotationActive\", \"bool\", \"\", \"\",1\n" +
		   properties + " }\n}\n";
}

std::string fbxVector(const std::string& name, const std::string& value) {
	return "P: \"" + name + "\", \"Vector3D\", \"Vector\", \"\"," + value + "\n";
}

/**
 * A one-second animation of a rotation about Z between two keys, whose
 * tangents are flat. It occupies the IDs curve and curve + 1.
 */
std::string fbxTurn(int curve, const std::string& from, const std::string& to) {
	return "AnimationCurveNode: " + std::to_string(curve) +
		   ", \"AnimCurveNode::R\", \"\" {\n}\n"
		   "AnimationCurve: " + std::to_string(curve + 1) +
		   ", \"AnimCurve::\", \"\" {\n KeyTime: *2 {\n a: 0,46186158000\n }\n"
		   " KeyValueFloat: *2 {\n a: " + from + "," + to + "\n }\n"
		   " KeyAttrFlags: *1 {\n a: 1032\n }\n"
		   " KeyAttrDataFloat: *4 {\n a: 0,0,0,0\n }\n"
		   " KeyAttrRefCount: *1 {\n a: 2\n }\n}\n";
}

std::string fbxLink(int from, int to) {
	return "C: \"OO\"," + std::to_string(from) + "," + std::to_string(to) + "\n";
}

/** Connects a turn to its joint and to the animation layer 300. */
std::string fbxTurnLinks(int curve, int joint) {
	const std::string node = std::to_string(curve);
	return fbxLink(curve, 300) +
		   "C: \"OP\"," + node + "," + std::to_string(joint) + ", \"Lcl Rotation\"\n"
		   "C: \"OP\"," + std::to_string(curve + 1) + "," + node + ", \"d|Z\"\n";
}

SkeletalAsset importFbx(const std::string& objects, const std::string& connections) {
	const std::string fbx =
		"; FBX 7.4.0 project file\nFBXHeaderExtension: {\n FBXHeaderVersion: 1003\n"
		" FBXVersion: 7400\n}\nObjects: {\n" + objects +
		"AnimationStack: 200, \"AnimStack::Take\", \"\" {\n Properties70: {\n"
		"P: \"LocalStop\", \"KTime\", \"Time\", \"\",46186158000\n }\n}\n"
		"AnimationLayer: 300, \"AnimLayer::Base\", \"\" {\n}\n}\n"
		"Connections: {\n" + connections + fbxLink(300, 200) + "}\n";
	Assimp::Importer importer;
	const aiScene* scene =
		importer.ReadFileFromMemory(fbx.data(), fbx.size(), aiProcess_Triangulate, "fbx");
	if (!scene) throw std::runtime_error(importer.GetErrorString());
	return extractSkeletalAsset(*scene);
}

/** The local rotation of a joint about Z, in degrees, at a time in seconds. */
float turnAt(const SkeletalAsset& asset, const std::string& joint, float seconds) {
	SkeletalAnimator animator(asset.skeleton);
	animator.play(asset.clips.at(0), LoopMode::Once);
	animator.update(seconds);
	const Matrix4& m = animator.getModelMatrices().at(asset.skeleton->findJoint(joint));
	return glm::degrees(std::atan2(m[0].y, m[0].x));
}

}  // namespace

TEST(SkeletalImport, ExtractsSkeletonClipsAndSkinFromGltf) {
	Assimp::Importer importer;
	const aiScene* scene = importRig(importer);
	ASSERT_NE(scene, nullptr) << importer.GetErrorString();
	ASSERT_TRUE(sceneHasSkinning(*scene));

	const SkeletalAsset asset = extractSkeletalAsset(*scene);
	const Skeleton& skeleton = *asset.skeleton;
	const int32_t root = skeleton.findJoint("root");
	const int32_t tip = skeleton.findJoint("tip");
	ASSERT_GE(root, 0);
	ASSERT_GE(tip, 0);
	EXPECT_EQ(skeleton.getParent(tip), root);
	EXPECT_GE(skeleton.findJoint("Armature"), 0);  // container kept
	EXPECT_LT(skeleton.findJoint("Armature"), root);  // topological order

	ASSERT_EQ(asset.clips.size(), 1u);
	EXPECT_NEAR(asset.clips[0]->getDuration(), 1.0f, 1e-4f);
	ASSERT_EQ(asset.skins.size(), 1u);
	ASSERT_EQ(asset.skins[0].joints.size(), 3u);
	for (const auto& weights : asset.skins[0].weights) {
		EXPECT_NEAR(weights[0] + weights[1] + weights[2] + weights[3], 1.0f,
					1e-5f);
	}
}

TEST(SkeletalImport, KeepsUnweightedJointsUnderTheRig) {
	// Adds "socket" under tip and "prop" (a mesh node) under socket; no
	// vertex is weighted to either, like Chest_Attachment on a character.
	std::string data(kRiggedTriangle);
	const std::string tipNode = R"({"name":"tip","translation":[0,1,0]})";
	const size_t at = data.find(tipNode);
	ASSERT_NE(at, std::string::npos);
	data.replace(at, tipNode.size(), R"({"name":"tip","translation":[0,1,0],"children":[4]})");
	const std::string meshNode = R"({"name":"Mesh","mesh":0,"skin":0})";
	const size_t meshAt = data.find(meshNode);
	ASSERT_NE(meshAt, std::string::npos);
	data.insert(meshAt + meshNode.size(),
			R"(,{"name":"socket","translation":[0,0.5,0],"children":[5]},)"
			R"({"name":"prop","mesh":0})");

	Assimp::Importer importer;
	const aiScene* scene = importer.ReadFileFromMemory(data.data(), data.size(),
			aiProcess_Triangulate | aiProcess_JoinIdenticalVertices | aiProcess_LimitBoneWeights,
			"gltf");
	ASSERT_NE(scene, nullptr) << importer.GetErrorString();
	const SkeletalAsset asset = extractSkeletalAsset(*scene);
	const Skeleton& skeleton = *asset.skeleton;
	const int32_t socket = skeleton.findJoint("socket");
	ASSERT_GE(socket, 0);
	EXPECT_EQ(skeleton.getParent(socket), skeleton.findJoint("tip"));
	EXPECT_NEAR(skeleton.getRestPose().joints[socket].translation.y, 0.5f, 1e-5f);
	EXPECT_EQ(skeleton.findJoint("prop"), -1);	// a mesh node is not a joint
}

TEST(SkeletalImport, AppliesFbxPreAndPostRotationsOnce) {
	// A joint whose animation begins at its rest pose, as exporters write it.
	const SkeletalAsset asset = importFbx(
		fbxJoint(100, "Joint",
				 fbxVector("PreRotation", "90,0,0") + fbxVector("PostRotation", "0,90,0") +
					 fbxVector("Lcl Translation", "1,2,3") + fbxVector("Lcl Rotation", "0,0,90")) +
			fbxTurn(400, "90", "0"),
		fbxLink(100, 0) + fbxTurnLinks(400, 100));
	const int32_t joint = asset.skeleton->findJoint("Joint");
	ASSERT_GE(joint, 0);
	ASSERT_EQ(asset.clips.size(), 1u);

	// FBX defines the rotation as Pre * R * Post^-1.
	const auto turn = [](Vector3 axis) { return glm::angleAxis(glm::radians(90.0f), axis); };
	const Quaternion expected =
		turn({1, 0, 0}) * turn({0, 0, 1}) * glm::inverse(turn({0, 1, 0}));
	const Quaternion rest = asset.skeleton->getRestPose().joints[joint].rotation;
	EXPECT_NEAR(std::abs(glm::dot(rest, expected)), 1.0f, 1e-4f);

	SkeletalAnimator animator(asset.skeleton);
	animator.play(asset.clips[0], LoopMode::Once);
	animator.update(0.0f);
	const Matrix4 animated = animator.getModelMatrices()[joint];
	const Vector3 tip = Vector3(animated * Vector4(0, 1, 0, 1));
	const Vector3 expectedTip = Vector3(1, 2, 3) + expected * Vector3(0, 1, 0);
	EXPECT_NEAR(glm::length(tip - expectedTip), 0.0f, 1e-3f);
}

TEST(SkeletalImport, FollowsCubicFbxCurves) {
	const SkeletalAsset asset =
		importFbx(fbxJoint(100, "Joint", "") + fbxTurn(400, "0", "90"),
				  fbxLink(100, 0) + fbxTurnLinks(400, 100));
	// Flat tangents ease in and out: 90 * (3t^2 - 2t^3), not 90t.
	for (const float t : {0.0f, 0.1f, 0.25f, 0.5f, 0.8f, 1.0f}) {
		EXPECT_NEAR(turnAt(asset, "Joint", t), 90.0f * t * t * (3.0f - 2.0f * t), 0.1f) << t;
	}
}

TEST(SkeletalImport, KeepsFbxJointsThatShareANameApart) {
	// Two hands, each with a "Thumb" that has weights and an animation.
	const std::string identity = "a: 1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1\n }\n";
	const auto cluster = [&](int id, const std::string& vertex) {
		return "Deformer: " + std::to_string(id) +
			   ", \"SubDeformer::\", \"Cluster\" {\n Version: 100\n Indexes: *1 {\n a: " + vertex +
			   "\n }\n Weights: *1 {\n a: 1\n }\n Transform: *16 {\n " + identity +
			   " TransformLink: *16 {\n " + identity + "}\n";
	};
	const SkeletalAsset asset = importFbx(
		fbxJoint(100, "Left", "") + fbxJoint(101, "Right", "") + fbxJoint(102, "Thumb", "") +
			fbxJoint(103, "Thumb", "") + fbxTurn(400, "0", "30") + fbxTurn(410, "0", "-60") +
			"Model: 104, \"Model::Thumb\", \"Mesh\" {\n Version: 232\n}\n"
			"Geometry: 500, \"Geometry::\", \"Mesh\" {\n Vertices: *9 {\n a: 0,0,0,1,0,0,0,1,0\n }\n"
			" PolygonVertexIndex: *3 {\n a: 0,1,-3\n }\n}\n"
			"Deformer: 600, \"Deformer::\", \"Skin\" {\n}\n" +
			cluster(601, "0") + cluster(602, "1"),
		// The mesh comes first, yet must not claim the joints' name.
		fbxLink(104, 0) + fbxLink(100, 0) + fbxLink(101, 0) + fbxLink(102, 100) +
			fbxLink(103, 101) + fbxLink(500, 104) + fbxLink(600, 500) + fbxLink(601, 600) +
			fbxLink(602, 600) + fbxLink(102, 601) + fbxLink(103, 602) +
			fbxTurnLinks(400, 102) + fbxTurnLinks(410, 103));
	const Skeleton& skeleton = *asset.skeleton;
	const int32_t left = skeleton.findJoint("Thumb");
	const int32_t right = skeleton.findJoint("Right/Thumb");
	ASSERT_GE(left, 0);
	ASSERT_GE(right, 0);
	EXPECT_EQ(skeleton.getParent(left), skeleton.findJoint("Left"));
	EXPECT_EQ(skeleton.getParent(right), skeleton.findJoint("Right"));

	ASSERT_EQ(asset.skins.size(), 1u);
	EXPECT_EQ(asset.skins[0].joints[0][0], left);
	EXPECT_EQ(asset.skins[0].joints[1][0], right);
	EXPECT_FLOAT_EQ(asset.skins[0].weights[1][0], 1.0f);

	EXPECT_NEAR(turnAt(asset, "Thumb", 1.0f), 30.0f, 0.1f);
	EXPECT_NEAR(turnAt(asset, "Right/Thumb", 1.0f), -60.0f, 0.1f);
}

TEST(SkeletalImport, RoundTripsAndAnimatesTheSkinnedTriangle) {
	Assimp::Importer importer;
	const aiScene* scene = importRig(importer);
	ASSERT_NE(scene, nullptr) << importer.GetErrorString();

	std::stringstream file;
	writeSkeletalAsset(file, extractSkeletalAsset(*scene));
	const SkeletalAsset asset = readSkeletalAsset(file);

	const aiMesh& mesh = *scene->mMeshes[asset.skins[0].meshIndex];
	SkeletalAnimator animator(asset.skeleton);
	animator.play(asset.findClip("Swing"), LoopMode::Once);

	animator.update(0.0f);	// bind pose reproduces the mesh exactly
	for (unsigned v = 0; v < mesh.mNumVertices; ++v) {
		const Vector3 p(mesh.mVertices[v].x, mesh.mVertices[v].y,
						mesh.mVertices[v].z);
		const Vector3 s = skin(animator, asset.skins[0], v, p);
		EXPECT_NEAR(glm::distance(s, p), 0.0f, 1e-4f) << "vertex " << v;
	}

	animator.update(1.0f);	// root swung 90 degrees about Z
	for (unsigned v = 0; v < mesh.mNumVertices; ++v) {
		const Vector3 p(mesh.mVertices[v].x, mesh.mVertices[v].y,
						mesh.mVertices[v].z);
		const Vector3 expected(-p.y, p.x, p.z);	 // rigid 90 degree turn
		const Vector3 s = skin(animator, asset.skins[0], v, p);
		EXPECT_NEAR(glm::distance(s, expected), 0.0f, 1e-4f) << "vertex " << v;
	}
}

TEST(SkeletalAsset, RejectsCorruptFiles) {
	std::stringstream garbage("NOPE and some bytes");
	EXPECT_THROW(readSkeletalAsset(garbage), std::runtime_error);

	Assimp::Importer importer;
	const aiScene* scene = importRig(importer);
	ASSERT_NE(scene, nullptr);
	std::stringstream file;
	writeSkeletalAsset(file, extractSkeletalAsset(*scene));
	const std::string bytes = file.str();
	for (size_t cut : {size_t(5), bytes.size() / 2, bytes.size() - 1}) {
		std::stringstream truncated(bytes.substr(0, cut));
		EXPECT_THROW(readSkeletalAsset(truncated), std::runtime_error) << cut;
	}
}
