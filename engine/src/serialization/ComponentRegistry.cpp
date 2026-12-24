#include "engine/serialization/ComponentRegistry.hpp"

#include <algorithm>
#include <format>

#include "engine/Component.hpp"
#include "engine/GameObject.hpp"
#include "engine/plugins/PluginComponent.hpp"

namespace N2Engine
{
    void ComponentRegistry::Register(const std::string &typeName, const CreateFunc &creator, const bool singleton)
    {
        _creators[typeName] = creator;
        if (singleton)
        {
            _singletons.insert(typeName);
        }
        else
        {
            _singletons.erase(typeName);
        }
        // A type registered again may have other fields
        _schemas.erase(typeName);
    }

    std::expected<Component *, std::string> ComponentRegistry::AddTo(GameObject &gameObject, const std::string &typeName)
    {
        if (!IsRegistered(typeName))
        {
            return std::unexpected(std::format("there is no component type '{}'", typeName));
        }
        if (typeName == "NetworkObject")
        {
            return std::unexpected("a NetworkObject cannot be added to an object while the game runs");
        }
        if (IsSingleton(typeName) &&
            std::ranges::any_of(gameObject.GetAllComponents(), [&typeName](const std::unique_ptr<Component> &component)
                                { return component->GetTypeName() == typeName; }))
        {
            return std::unexpected(std::format("'{}' already has a {}, and can have only one", gameObject.GetName(), typeName));
        }
        Component *const added = gameObject.AddComponent(Create(typeName, gameObject));
        if (added == nullptr)
        {
            return std::unexpected(std::format("the {} could not be made", typeName));
        }
        return added;
    }

    std::unique_ptr<Component> ComponentRegistry::CreateForData(const std::string &typeName, GameObject &gameObject)
    {
        if (std::unique_ptr<Component> component = Create(typeName, gameObject))
        {
            return component;
        }
        return Plugins::MakeMissingPluginComponent(typeName, gameObject);
    }

    bool ComponentRegistry::IsSingleton(const std::string &typeName) const
    {
        return _singletons.contains(typeName);
    }

    std::optional<ComponentSchema> ComponentRegistry::Describe(const std::string &typeName)
    {
        if (const auto cached = _schemas.find(typeName); cached != _schemas.end())
        {
            return cached->second;
        }
        const auto found = _creators.find(typeName);
        if (found == _creators.end())
        {
            return std::nullopt;
        }
        const CreateFunc creator = found->second;
        const bool singleton = _singletons.contains(typeName);

        ComponentSchema schema;
        schema.typeName = typeName;
        schema.singleton = singleton;
        {
            // The object is in no scene, so the component is never attached; the component goes first
            const std::shared_ptr<GameObject> holder = GameObject::Create("ComponentSchema");
            const std::unique_ptr<Component> instance = creator(*holder);
            if (instance == nullptr)
            {
                return std::nullopt;
            }
            schema.fields = instance->DescribeFields();
            schema.defaults = instance->Serialize();
        }
        // Random for every instance, and the registry has no use for it
        if (schema.defaults.is_object())
        {
            schema.defaults.erase("uuid");
            schema.defaults.erase("resourcePath");
        }

        _schemas[typeName] = schema;
        return schema;
    }
}
