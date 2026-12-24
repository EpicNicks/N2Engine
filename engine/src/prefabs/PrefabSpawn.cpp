#include "engine/prefabs/PrefabSpawn.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <stdexcept>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include <math/UUID.hpp>
#include <nlohmann/json.hpp>

#include "engine/GameObject.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/network/NetworkClient.hpp"
#include "engine/network/NetworkServer.hpp"
#include "engine/prefabs/PrefabFile.hpp"
#include "engine/prefabs/PrefabManager.hpp"
#include "engine/prefabs/PrefabNesting.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/serialization/JsonLimits.hpp"

namespace N2Engine
{
    namespace
    {
        /// What an error message shows of a string a script passed (cut, so a long one does not flood the log)
        std::string Shown(const std::string &text)
        {
            constexpr std::size_t MaxShown = 200;
            return text.size() > MaxShown ? text.substr(0, MaxShown) + "..." : text;
        }

        [[noreturn]] void Fail(const std::string_view caller, const std::string &message)
        {
            throw std::runtime_error(std::format("{}: {}", caller, message));
        }

        /// What one walk over a prefab's root object finds, before anything is built
        struct PrefabScan
        {
            std::size_t objects = 0;
            std::size_t levels = 0;
            bool hasNetworkObject = false;
        };

        /// Counted with a stack on the heap (prefab data can nest as deep as the scene allows)
        PrefabScan Scan(const nlohmann::json &rootObject)
        {
            PrefabScan scan;
            std::vector<std::pair<const nlohmann::json *, std::size_t>> pending{{&rootObject, 1}};
            while (!pending.empty())
            {
                const auto [object, level] = pending.back();
                pending.pop_back();
                if (!object->is_object())
                {
                    continue;
                }
                ++scan.objects;
                scan.levels = std::max(scan.levels, level);
                if (const auto components = object->find("components");
                    components != object->end() && components->is_array())
                {
                    for (const nlohmann::json &component : *components)
                    {
                        if (component.is_object() && component.value("type", nlohmann::json()) == "NetworkObject")
                        {
                            scan.hasNetworkObject = true;
                        }
                    }
                }
                if (const auto children = object->find("children"); children != object->end() && children->is_array())
                {
                    for (const nlohmann::json &child : *children)
                    {
                        pending.emplace_back(&child, level + 1);
                    }
                }
            }
            return scan;
        }

        /// One warning per prefab per process when an instance came out with references cleared
        void WarnClearedOnce(const IO::AssetMetadata &meta, const std::size_t cleared)
        {
            static std::unordered_set<std::string> warned; // game thread only, as every Lua call
            if (cleared == 0 || !warned.insert(meta.uuid.ToString()).second)
            {
                return;
            }
            Logger::Warn(std::format("Prefab {}: {} reference(s) to objects outside the prefab were cleared when a "
                                     "script or plugin instantiated it (a prefab file cannot keep them: find them from the "
                                     "instance's script or assign them on the returned object). Said once per prefab.",
                                     meta.resourcePath.ToString(), cleared));
        }

        bool IsFinite(const Math::Vector3 &v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }
    }

    IO::AssetMetadata PrefabSpawn::Resolve(const std::string &pathOrUuid, const std::string_view caller)
    {
        const IO::AssetMetadata *meta = nullptr;
        if (const auto uuid = pathOrUuid.size() == 36 ? Math::UUID::FromString(pathOrUuid) : std::nullopt)
        {
            meta = IO::ResourceLoader::Instance().GetMetadata(*uuid);
        }
        else if (!pathOrUuid.empty())
        {
            // With stable UUIDs a path is only a key to look the UUID up by
            meta = IO::ResourceLoader::Instance().GetMetadata(IO::ResourcePath(pathOrUuid));
        }
        if (meta == nullptr)
        {
            Fail(caller, std::format("no prefab '{}'", Shown(pathOrUuid)));
        }
        if (meta->resourceType != PrefabFile::ResourceTypeName)
        {
            Fail(caller, std::format("'{}' is a {}, not a Prefab", Shown(pathOrUuid),
                                     meta->resourceType.empty() ? std::string("file") : meta->resourceType));
        }
        return *meta;
    }

    std::shared_ptr<GameObject> PrefabSpawn::Build(const IO::AssetMetadata &meta, const std::string_view caller,
                                                   const std::size_t levelsAbove)
    {
        const std::string shown = meta.resourcePath.ToString();
        const auto prefab = IO::ResourceLoader::Instance().LoadByUUID<PrefabFile>(meta.uuid);
        if (!prefab)
        {
            Fail(caller, std::format("can't load prefab '{}' (see the log)", shown));
        }
        const nlohmann::json &data = prefab->GetData();
        const auto root = data.find("rootObject");
        if (root == data.end() || !root->is_object())
        {
            Fail(caller, std::format("prefab '{}' has no root object", shown));
        }

        // Prefab links inside it (nested prefabs) are expanded first, so the checks below count their objects
        nlohmann::json expandedRoot;
        const nlohmann::json *rootJson = &*root;
        if (PrefabNesting::ContainsLinks(*root))
        {
            expandedRoot = JsonLimits::IterativeCopy(*root);
            PrefabNesting::Expand(expandedRoot, std::string(caller).c_str());
            rootJson = &expandedRoot;
        }

        // Everything is checked before anything is built, so a refused spawn adds nothing
        const PrefabScan scan = Scan(*rootJson);
        if (scan.objects > MaxObjects)
        {
            Fail(caller, std::format("prefab '{}' has more than {} objects", shown, MaxObjects));
        }
        if (levelsAbove + scan.levels > JsonLimits::MaxHierarchyDepth)
        {
            Fail(caller, std::format("prefab '{}' would nest deeper than the {} levels a scene may have",
                                     shown, JsonLimits::MaxHierarchyDepth));
        }
        // A local copy of a networked object would not replicate, have no net id, and on a client diverge: refused
        // while a session runs (replicating spawns by prefab UUID is a later stage)
#if N2ENGINE_NETWORK_ENABLED
        if (scan.hasNetworkObject &&
            (Network::NetworkServer::Active() != nullptr || Network::NetworkClient::Active() != nullptr))
        {
            Fail(caller, std::format("prefab '{}' has a NetworkObject: use Network.Spawn (not available yet)", shown));
        }
#endif

        // Fresh UUIDs, references inside the prefab point at the copies, every other reference is cleared (no
        // resolver for the running scene: a stale UUID there could bind the wrong object)
        std::size_t cleared = 0;
        std::vector<GameObject::Ptr> roots = PrefabManager::InstantiatePrefabs({rootJson}, nullptr, &cleared);
        if (roots.empty() || !roots.front())
        {
            Fail(caller, std::format("can't instantiate '{}' (see the log)", shown));
        }
        const GameObject::Ptr instance = roots.front();
        instance->SetPrefabReference(meta.uuid);
        WarnClearedOnce(meta, cleared);
        return instance;
    }

    std::shared_ptr<GameObject> PrefabSpawn::Spawn(const IO::AssetMetadata &meta, const Placement &placement)
    {
        constexpr std::string_view caller = "Prefab.Instantiate";
        const auto &[parent, wantedScene, position, rotation] = placement;
        const std::string shown = meta.resourcePath.ToString();
        if (position && !IsFinite(*position))
        {
            Fail(caller, "the position has a value that isn't a finite number");
        }
        if (rotation && !(std::isfinite(rotation->GetW()) && std::isfinite(rotation->GetX()) &&
                          std::isfinite(rotation->GetY()) && std::isfinite(rotation->GetZ())))
        {
            Fail(caller, "the rotation has a value that isn't a finite number");
        }

        Scene *scene = nullptr;
        if (!parent)
        {
            scene = wantedScene != nullptr ? wantedScene : SceneManager::GetCurScene();
            if (scene == nullptr)
            {
                Fail(caller, "no scene is loaded to add the instance to");
            }
        }

        const GameObject::Ptr instance = Build(meta, caller, parent ? parent->GetHierarchyDepth() + 1 : 0);

        if (parent)
        {
            parent->AddChild(instance, false);
            if (instance->GetParent() != parent)
            {
                Fail(caller, std::format("the instance of '{}' could not be added to the parent", shown));
            }
        }
        else
        {
            scene->AddRootGameObject(instance);
        }

        // World values, once the parent is known; an object without a transform gets one to be placed with
        if (position || rotation)
        {
            if (instance->GetPositionable() == nullptr)
            {
                instance->CreatePositionable();
            }
            if (position)
            {
                instance->GetPositionable()->SetPosition(*position);
            }
            if (rotation)
            {
                instance->GetPositionable()->SetRotation(*rotation);
            }
        }

        return instance; // the parent or the scene owns it
    }
}
