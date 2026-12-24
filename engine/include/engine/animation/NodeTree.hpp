#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace N2Engine
{
    class GameObject;
}

namespace N2Engine::Animation
{
    /// The names and the shape of a model's hierarchy, which its clips and skins share: how they find the objects of an
    /// instance. Model::GetNodes() in the same order.
    struct NodeTree
    {
        struct Node
        {
            /// The name Model::Instantiate gives the node's object
            std::string name;
            std::vector<std::size_t> children;
        };
        std::vector<Node> nodes;
        std::vector<std::size_t> roots;
    };

    /**
     * The object under `root` for each node, null where there is none: the roots are looked for among its children, and so on
     * down, by name. Among siblings of one name the first node is the first object.
     */
    [[nodiscard]] std::vector<GameObject *> FindObjects(const NodeTree &tree, const GameObject &root);
}
