#pragma once

#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/serialization/ComponentSerializer.hpp"

namespace N2Engine::ECS
{
    /**
     * Turns its object, with everything under it, into entities of the scene's store when the scene runs
     * (docs/entities.html#objects). It happens in Scene::ProcessAttachQueue, before any of them gets OnAttach, and the
     * objects are gone then. While it is switched off, and in a scene opened for editing, it does nothing.
     */
    class EntityObject final : public SerializableComponent
    {
    public:
        explicit EntityObject(GameObject &gameObject);
        [[nodiscard]] std::string GetTypeName() const override { return "EntityObject"; }
        static constexpr bool IsSingleton = true;

        [[nodiscard]] const EntityObject *AsEntityObject() const override { return this; }

        /// The entity's components: an object with a value for each name, as SetFromJson takes it
        [[nodiscard]] const nlohmann::json &GetComponents() const { return _components; }
        void SetComponents(nlohmann::json components) { _components = std::move(components); }

    private:
        nlohmann::json _components = nlohmann::json::object();
    };
}
