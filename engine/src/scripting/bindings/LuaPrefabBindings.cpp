#include "engine/scripting/LuaPrefab.hpp"

#include <cstddef>
#include <format>
#include <optional>
#include <stdexcept>
#include <string>

#include <math/Quaternion.hpp>
#include <math/UUID.hpp>
#include <math/Vector3.hpp>
#include <sol/sol.hpp>

#include "engine/GameObject.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/prefabs/PrefabFile.hpp"
#include "engine/prefabs/PrefabSpawn.hpp"
#include "engine/scripting/LuaHandles.hpp"
#include "engine/scripting/LuaRuntime.hpp"

// Prefabs from Lua (editor protocol 1.25.0, orchestrator/proposals/prefab-references.md): the Prefab handle a
// `type = "Prefab"` field holds, handle:Instantiate(parent?, position?, rotation?) and Prefab.Instantiate(pathOrUuid, ...)

namespace N2Engine::Scripting
{
    namespace
    {
        const IO::AssetMetadata *MetadataOf(const Math::UUID &uuid)
        {
            return IO::ResourceLoader::Instance().GetMetadata(uuid);
        }

        /// The optional argument at `index`: absent or nil is none; anything else must be a T
        template <typename T>
        std::optional<T> Optional(const sol::variadic_args &args, const std::size_t index, const char *what)
        {
            if (index >= args.size())
            {
                return std::nullopt;
            }
            const sol::stack_proxy argument = args[index];
            if (argument.get_type() == sol::type::lua_nil || argument.get_type() == sol::type::none)
            {
                return std::nullopt;
            }
            if (!argument.is<T>())
            {
                throw std::runtime_error(std::format("Prefab.Instantiate: argument {} must be {} or nil", index + 1, what));
            }
            return argument.get<T>();
        }

        /// handle:Instantiate(parent?, position?, rotation?) and Prefab.Instantiate(pathOrUuid, parent?, position?, rotation?)
        GameObjectRef Instantiate(const sol::variadic_args &args)
        {
            if (args.size() == 0)
            {
                throw std::runtime_error("Prefab.Instantiate: expected a Prefab, a res:// path or a UUID");
            }
            const sol::stack_proxy target = args[0];
            IO::AssetMetadata prefab;
            if (target.is<PrefabHandle>())
            {
                prefab = PrefabSpawn::Resolve(target.get<PrefabHandle>().GetUUID().ToString());
            }
            else if (target.get_type() == sol::type::string)
            {
                prefab = PrefabSpawn::Resolve(target.get<std::string>());
            }
            else
            {
                throw std::runtime_error("Prefab.Instantiate: expected a Prefab, a res:// path or a UUID");
            }
            const std::optional<GameObjectRef> parent = Optional<GameObjectRef>(args, 1, "a GameObject");
            PrefabSpawn::Placement placement;
            placement.position = Optional<Math::Vector3>(args, 2, "a Vector3");
            placement.rotation = Optional<Math::Quaternion>(args, 3, "a Quaternion");
            if (parent)
            {
                placement.parent = parent->Pin();
            }
            return GameObjectRef(PrefabSpawn::Spawn(prefab, placement)); // the parent or the scene owns it
        }
    }

    bool PrefabHandle::IsValid() const
    {
        const IO::AssetMetadata *meta = MetadataOf(_uuid);
        return meta != nullptr && meta->resourceType == PrefabFile::ResourceTypeName;
    }

    std::string PrefabHandle::GetPath() const
    {
        const IO::AssetMetadata *meta = MetadataOf(_uuid);
        return meta != nullptr ? meta->resourcePath.ToString() : std::string{};
    }

    std::string PrefabHandle::GetName() const
    {
        const IO::AssetMetadata *meta = MetadataOf(_uuid);
        return meta != nullptr ? meta->resourcePath.GetStem() : std::string{};
    }

    namespace Bindings
    {
        void BindPrefab(LuaRuntime &runtime)
        {
            auto &lua = runtime.GetState();
            lua.new_usertype<PrefabHandle>(
                "Prefab",
                sol::no_constructor,
                sol::meta_function::equal_to, [](const PrefabHandle &a, const PrefabHandle &b) { return a == b; },
                sol::meta_function::to_string, [](const PrefabHandle &handle)
                {
                    const std::string path = handle.GetPath();
                    return std::format("Prefab({})", path.empty() ? handle.GetUUID().ToString() + ", missing" : path);
                },
                "valid", sol::readonly_property([](const PrefabHandle &handle) { return handle.IsValid(); }),
                "uuid", sol::readonly_property([](const PrefabHandle &handle) { return handle.GetUUID().ToString(); }),
                "path", sol::readonly_property([](const PrefabHandle &handle) { return handle.GetPath(); }),
                "name", sol::readonly_property([](const PrefabHandle &handle) { return handle.GetName(); }),
                "Instantiate", [](const sol::variadic_args args) { return Instantiate(args); });
        }
    }
}
