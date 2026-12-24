#include "engine/ecs/EntityQueries.hpp"

#include <algorithm>
#include <cmath>

#include "engine/ecs/Entities.hpp"
#include "engine/ecs/Steering.hpp"

namespace N2Engine::ECS
{
    namespace
    {
        /// Calls `visit` with the handle, the Position and the radius of each entity that has `types`
        template <typename Visit>
        void EachOf(const Entities &entities, const std::span<const ComponentId> types, const bool needsBody, const Visit &visit)
        {
            const ComponentId position = IdOf<Position>();
            const ComponentId body = IdOf<Body>();
            std::vector<ComponentId> wanted{position};
            if (needsBody)
            {
                wanted.push_back(body);
            }
            for (const ComponentId type : types)
            {
                if (std::ranges::find(wanted, type) == wanted.end())
                {
                    wanted.push_back(type);
                }
            }
            for (const ChunkView &chunk : entities.Chunks(wanted, std::span(&body, needsBody ? 0 : 1)))
            {
                const auto positions = chunk.Read<Position>();
                const auto bodies = chunk.TryRead<Body>();
                for (std::size_t i = 0; i < chunk.Count(); ++i)
                {
                    visit(chunk.Handles()[i], positions[i], bodies.empty() ? 0.0f : std::max(bodies[i].radius, 0.0f));
                }
            }
        }
    }

    std::vector<NearEntity> Near(const Entities &entities, const Position &point, const float radius,
                                 const std::span<const ComponentId> types, const std::size_t most)
    {
        std::vector<NearEntity> found;
        if (most == 0)
        {
            return found;
        }
        EachOf(entities, types, false, [&](const Entity entity, const Position &at, const float size)
        {
            const float x = at.x - point.x;
            const float y = at.y - point.y;
            const float z = at.z - point.z;
            const float squared = x * x + y * y + z * z;
            const float reach = radius + size;
            if (reach >= 0.0f && squared <= reach * reach)
            {
                found.push_back({entity, std::sqrt(squared) - size});
            }
        });
        std::ranges::stable_sort(found, {}, &NearEntity::distance);
        if (found.size() > most)
        {
            found.resize(most);
        }
        return found;
    }

    std::optional<EntityRayHit> Raycast(const Entities &entities, const Position &from, const Position &direction,
                                        const float distance, const std::span<const ComponentId> types)
    {
        const float length = std::sqrt(direction.x * direction.x + direction.y * direction.y + direction.z * direction.z);
        if (!(length > 0.0f) || !std::isfinite(length))
        {
            return std::nullopt;
        }
        const Position way{direction.x / length, direction.y / length, direction.z / length};
        std::optional<EntityRayHit> hit;
        float nearest = distance;
        EachOf(entities, types, true, [&](const Entity entity, const Position &at, const float size)
        {
            const Position to{at.x - from.x, at.y - from.y, at.z - from.z};
            const float along = to.x * way.x + to.y * way.y + to.z * way.z;
            const float outside = to.x * to.x + to.y * to.y + to.z * to.z - size * size;
            if (!(outside > 0.0f) || along <= 0.0f)
            {
                return; // it starts in it, or goes away from it
            }
            // From the point of the ray that is nearest to the centre: exact also for a small one far away
            const Position aside{to.x - way.x * along, to.y - way.y * along, to.z - way.z * along};
            const float inside = size * size - (aside.x * aside.x + aside.y * aside.y + aside.z * aside.z);
            if (inside < 0.0f)
            {
                return;
            }
            const float at0 = std::max(along - std::sqrt(inside), 0.0f);
            if (at0 < nearest || (!hit && at0 <= nearest))
            {
                nearest = at0;
                hit = EntityRayHit{entity, at0, {from.x + way.x * at0, from.y + way.y * at0, from.z + way.z * at0}};
            }
        });
        return hit;
    }
}
