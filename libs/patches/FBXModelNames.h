#pragma once

// Added to Assimp by Bird's libs/patches/assimp-fbx.cmake.
//
// Assimp identifies nodes, bones and animation channels by name alone, but FBX
// names may repeat: Synty calls the thumbs of both hands "Thumb_01". This class
// gives every model a name of its own.

#include "FBXDocument.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Assimp {
namespace FBX {

/**
 * Unique names for the models of a document. The first model of a name keeps
 * that name; later ones become "<parent>/<name>". Joints take precedence over
 * models with geometry, so a mesh never costs a joint its name.
 */
class ModelNames {
public:
    explicit ModelNames(const Document &doc) {
        std::vector<Entry> entries;
        std::unordered_set<uint64_t> visited;
        collect(doc, 0, nullptr, entries, visited);
        for (const bool hasGeometry : { false, true }) {
            for (const Entry &entry : entries) {
                if (entry.model->GetGeometry().empty() != hasGeometry) assign(entry);
            }
        }
    }

    std::string get(const Model &model) const {
        const auto it = mNames.find(model.ID());
        return it == mNames.end() ? baseName(model) : it->second;
    }

private:
    struct Entry {
        const Model *model;
        const Model *parent;
    };

    static std::string baseName(const Model &model) {
        const std::string &name = model.Name();
        return name.compare(0, 7, "Model::") == 0 ? name.substr(7) : name;
    }

    /** Lists the models depth first, in the order of the node hierarchy. */
    static void collect(const Document &doc, uint64_t id, const Model *parent,
            std::vector<Entry> &entries, std::unordered_set<uint64_t> &visited) {
        for (const Connection *connection : doc.GetConnectionsByDestinationSequenced(id, "Model")) {
            if (!connection->PropertyName().empty()) continue;
            const Model *model = dynamic_cast<const Model *>(connection->SourceObject());
            if (!model || !visited.insert(model->ID()).second) continue;
            entries.push_back({ model, parent });
            collect(doc, model->ID(), model, entries, visited);
        }
    }

    void assign(const Entry &entry) {
        std::string name = baseName(*entry.model);
        const std::string prefix = (entry.parent ? get(*entry.parent) : "RootNode") + "/";
        while (!name.empty() && !mTaken.insert(name).second) name = prefix + name;
        mNames.emplace(entry.model->ID(), name);
    }

    std::unordered_map<uint64_t, std::string> mNames;
    std::unordered_set<std::string> mTaken;
};

} // namespace FBX
} // namespace Assimp