#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>

#include "engine/io/AssetMetadata.hpp"

namespace N2Engine
{
    class GameObject;
    class Scene;

    /**
     * Instantiating a prefab from game code: what a script's Prefab.Instantiate and a native plugin's instantiate_prefab
     * share (docs/scripting-lua.html#prefab-references). Everything is checked before anything is built, so a refused
     * spawn adds nothing. Failures are std::runtime_error with a message that starts "Prefab.Instantiate: ".
     */
    namespace PrefabSpawn
    {
        /// The most objects one spawn builds (the editor's InstantiatePrefab and paste cap)
        inline constexpr std::size_t MaxObjects = 10000;

        /// The prefab asset a res:// path or a UUID names. Copied, because a spawn loads assets, which can move the index.
        /// `caller` begins the message of a failure.
        [[nodiscard]] IO::AssetMetadata Resolve(const std::string &pathOrUuid, std::string_view caller = "Prefab.Instantiate");

        /// The prefab's objects, new ones, in no scene: what Spawn places. `levelsAbove`: how deep they will be.
        [[nodiscard]] std::shared_ptr<GameObject> Build(const IO::AssetMetadata &prefab, std::string_view caller,
                                                        std::size_t levelsAbove = 0);

        struct Placement
        {
            /// The instance becomes its last child; without one it is a root of `scene`
            std::shared_ptr<GameObject> parent;
            /// Used without a parent. Null: the loaded scene.
            Scene *scene = nullptr;
            /// World values, applied once the parent is known. None: the prefab's own local ones.
            std::optional<Math::Vector3> position;
            std::optional<Math::Quaternion> rotation;
        };

        /// The instance's root, owned by its parent or scene. Its components attach with the scene's next attach pass, so no
        /// callback of theirs has run when this returns; its scripts' files have been loaded.
        std::shared_ptr<GameObject> Spawn(const IO::AssetMetadata &prefab, const Placement &placement);
    }
}
