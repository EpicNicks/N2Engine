#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "engine/ecs/EntityTypes.hpp"

namespace N2Engine::ECS
{
    /// An entity store at one moment (Entities::Save). The bytes are packed, so saving into one that was used before
    /// allocates nothing.
    struct EntitiesSnapshot
    {
        /// The entities of one group with one set of components
        struct Kind
        {
            std::uint32_t group = 0;
            std::vector<ComponentId> types;
            std::size_t rows = 0;
        };
        struct Group
        {
            std::uint64_t serial = 0; ///< 0: the number is free
            std::uint64_t counter = 0;
        };

        /// In the store's order, those without entities too
        std::vector<Kind> kinds;
        /// Kind by kind and chunk by chunk (as many rows each as the store's chunks hold): the handles, then the array of
        /// each of the kind's types
        std::vector<std::byte> bytes;
        std::vector<std::uint32_t> generations; ///< of each slot
        std::vector<std::uint32_t> freeSlots;
        std::vector<Group> groups;

        /// Of one that came from another machine: a type is the number of its description here, not an id of this process
        bool describesTypes = false;
        std::vector<ComponentDesc> types;
    };
}
