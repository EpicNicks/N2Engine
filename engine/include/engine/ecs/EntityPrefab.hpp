#pragma once

#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"

namespace N2Engine
{
    class GameObject;
}

namespace N2Engine::ECS
{
    /// A tree of objects as the entities it becomes (docs/entities.html#objects), to make as many of as one likes
    class EntityPrefab
    {
    public:
        /// Something an object has that its entity has not
        using NoteLoss = std::function<void(const std::string &what, const GameObject &object)>;

        /// Of the root and everything under it that is active. The objects need no EntityObject; a component that is wrong on
        /// one is logged and left out.
        EntityPrefab(const std::shared_ptr<GameObject> &root, const NoteLoss &lost);

        /// What the root becomes. Change a copy of it for Spawn.
        [[nodiscard]] const EntityTemplate &Root() const { return _nodes.front().with; }
        /// How many entities one copy is
        [[nodiscard]] std::size_t Size() const { return _nodes.size(); }

        /// Makes `count` copies, all with `root` in the place of Root(), and gives their roots. With a Parent in `root` they
        /// are placed by it; when that cannot be, nothing is made.
        [[nodiscard]] std::expected<std::vector<Entity>, AttachProblem> Spawn(Entities &store, EntityTemplate root,
                                                                              std::size_t count = 1) const;

    private:
        struct Node
        {
            EntityTemplate with;
            std::size_t parent = 0; // before this one; the first has none
        };
        std::vector<Node> _nodes;
    };
}
