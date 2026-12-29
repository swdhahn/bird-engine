# Corrects four faults in Assimp's FBX importer.
#
# Repeated names: Assimp identifies nodes, bones and animation channels by name,
# but Synty calls both thumbs "Thumb_01". The two shared one bone, which lost the
# second thumb's weights, and one channel, which mingled the curves of both. Every
# model now receives a unique name; see FBXModelNames.h.
#
# Several clusters per bone: Assimp also caches bones by name, so of two clusters
# that bind one joint only the first kept its weights. Cluster IDs keep both.
#
# Curves: Assimp joins keys with straight lines, though most curves are cubic and
# sparsely keyed. They are now evaluated and sampled; see FBXCurveSampling.h.
#
# Pre- and post-rotations: Assimp gives each a node of its own, which inflates a
# character of 50 joints beyond Bird's limit of 256. Both the hierarchy and the
# animation keys now fold them into the joint, unless the node has true pivots.
# FBX defines a rotation as Pre * R * Post^-1; the folding lacked the inverse.
#
# Usage: cmake -DASSIMP_SOURCE_DIR=<dir> -P assimp-fbx.cmake
# Applying the patch again has no effect.

set(FBX_DIR "${ASSIMP_SOURCE_DIR}/code/AssetLib/FBX")

function(replace_required FILE OLD NEW)
	file(READ "${FBX_DIR}/${FILE}" CONTENT)
	string(FIND "${CONTENT}" "${NEW}" ALREADY_REPLACED)
	if(NOT ALREADY_REPLACED EQUAL -1)
		return()
	endif()
	string(FIND "${CONTENT}" "${OLD}" POSITION)
	if(POSITION EQUAL -1)
		message(FATAL_ERROR "assimp-fbx: '${OLD}' not found in ${FILE}. "
							"Review this patch against the new Assimp version.")
	endif()
	string(REPLACE "${OLD}" "${NEW}" CONTENT "${CONTENT}")
	file(WRITE "${FBX_DIR}/${FILE}" "${CONTENT}")
endfunction()

file(COPY "${CMAKE_CURRENT_LIST_DIR}/FBXModelNames.h" "${CMAKE_CURRENT_LIST_DIR}/FBXCurveSampling.h"
	 DESTINATION "${FBX_DIR}")

# Repeated names.
replace_required(FBXConverter.h "#include \"FBXDocument.h\"" "#include \"FBXDocument.h\"
#include \"FBXModelNames.h\"")
replace_required(FBXConverter.h "    NodeNameCache mNodeNames;" "    NodeNameCache mNodeNames;
    const ModelNames mModelNames;")
replace_required(FBXConverter.cpp "        mNodeNames()," "        mNodeNames(),
        mModelNames(doc),")
replace_required(FBXConverter.cpp "std::string node_name = FixNodeName(model->Name());"
				 "std::string node_name = mModelNames.get(*model);")
replace_required(FBXConverter.cpp "const std::string &curName = FixNodeName(model->Name());"
				 "const std::string curName = mModelNames.get(*model);")
replace_required(FBXConverter.cpp "aiString bone_name = aiString(FixNodeName(deformer_name));"
				 "aiString bone_name = aiString(mModelNames.get(*cluster->TargetNode()));
    const std::string bone_key = std::to_string(cluster->ID());")

# Several clusters per bone.
replace_required(FBXConverter.cpp "bone_map.count(deformer_name)" "bone_map.count(bone_key)")
replace_required(FBXConverter.cpp "bone_map[deformer_name]" "bone_map[bone_key]")
replace_required(FBXConverter.cpp "aiBone *>(deformer_name, bone)" "aiBone *>(bone_key, bone)")

# Curves.
replace_required(FBXAnimation.cpp "#include \"FBXDocument.h\"" "#include \"FBXCurveSampling.h\"
#include \"FBXDocument.h\"")
replace_required(FBXAnimation.cpp "        ParseVectorDataArray(flags, *KeyAttrFlags);
    }" "        ParseVectorDataArray(flags, *KeyAttrFlags);
    }

    if (const Element *KeyAttrRefCount = sc[\"KeyAttrRefCount\"]) {
        std::vector<unsigned int> repetitions;
        ParseVectorDataArray(repetitions, *KeyAttrRefCount);
        CurveSampling::sampleCurve(keys, values, flags, attributes, repetitions);
    }")

# Pre- and post-rotations.
replace_required(FBXConverter.cpp "comp == TransformationComp_Scaling || comp == TransformationComp_Translation) {"
				 "comp == TransformationComp_Scaling || comp == TransformationComp_Translation ||
                comp == TransformationComp_PreRotation || comp == TransformationComp_PostRotation) {")
replace_required(FBXConverter.cpp "(1 << TransformationComp_Scaling) + (1 << TransformationComp_Rotation);"
				 "(1 << TransformationComp_Scaling) + (1 << TransformationComp_Rotation) +
            (1 << TransformationComp_PreRotation) + (1 << TransformationComp_PostRotation);")
replace_required(FBXConverter.cpp "if ((chainBits & chainMaskComplex) && doc.Settings().preservePivots) {"
				 "if (((chainBits & chainMaskComplex) || node_anim_chain_bits.count(name)) && doc.Settings().preservePivots) {")
replace_required(FBXConverter.cpp "// else, we can just multiply the matrices together"
				 "// else, we can just multiply the matrices together
    chain[TransformationComp_PostRotation].Inverse();")
replace_required(FBXConverter.cpp "const aiQuaternion postQuat = EulerToQuaternion(postRotation, Model::RotOrder_EulerXYZ);"
				 "aiQuaternion postQuat = EulerToQuaternion(postRotation, Model::RotOrder_EulerXYZ);
        postQuat.Conjugate();")