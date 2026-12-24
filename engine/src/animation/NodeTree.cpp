#include "engine/animation/NodeTree.hpp"

#include <string_view>
#include <unordered_map>
#include <utility>

#include "engine/GameObjectScene.hpp"

namespace N2Engine::Animation
{
    std::vector<GameObject *> FindObjects(const NodeTree &tree, const GameObject &root)
    {
        std::vector<GameObject *> objects(tree.nodes.size(), nullptr);
        // Down the tree and the objects together
        std::vector<std::pair<const std::vector<std::size_t> *, const GameObject *>> open = {{&tree.roots, &root}};
        while (!open.empty())
        {
            const auto [nodes, parent] = open.back();
            open.pop_back();
            const auto &children = parent->GetChildren();
            if (nodes->empty() || children.empty())
            {
                continue;
            }
            std::unordered_map<std::string_view, std::vector<GameObject *>> named;
            for (auto child = children.rbegin(); child != children.rend(); ++child)
            {
                named[(*child)->GetName()].push_back(child->get());
            }
            for (const std::size_t node : *nodes)
            {
                const auto found = named.find(tree.nodes[node].name);
                if (found == named.end() || found->second.empty())
                {
                    continue;
                }
                objects[node] = found->second.back();
                found->second.pop_back();
                open.emplace_back(&tree.nodes[node].children, objects[node]);
            }
        }
        return objects;
    }
}
