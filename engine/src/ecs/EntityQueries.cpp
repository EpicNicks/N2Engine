#include "engine/ecs/EntityQueries.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <optional>

#include "engine/ecs/Entities.hpp"
#include "engine/ecs/Steering.hpp"

namespace N2Engine::ECS
{
    ComponentDesc BodyShape::Describe()
    {
        return {.name = "BodyShape",
                .fields = {{"kind", FieldKind::Int, offsetof(BodyShape, kind)},
                           {"halfExtents", FieldKind::Vector3, offsetof(BodyShape, halfExtents)},
                           {"radius", FieldKind::Float, offsetof(BodyShape, radius)},
                           {"height", FieldKind::Float, offsetof(BodyShape, height)},
                           {"offset", FieldKind::Vector3, offsetof(BodyShape, offset)}}};
    }

    // Plain arithmetic and square roots throughout, which are the same on every machine
    namespace
    {
        using Three = BodyShape::Three;

        Three operator-(const Three &a, const Three &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
        float Dot(const Three &a, const Three &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        Three Cross(const Three &a, const Three &b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
        Three ThreeOf(const Position &p) { return {p.x, p.y, p.z}; }
        /// 0 also for what is not a number
        float Size(const float value) { return value > 0.0f ? value : 0.0f; }

        /// The direction `v` in the axes of what is turned by `turn`, of whatever length that is; one of length 0 turns nothing
        Three Unturned(const Rotation &turn, const Three &v)
        {
            const Three axis{turn.x, turn.y, turn.z};
            const float squared = Dot(axis, axis) + turn.w * turn.w;
            if (!(squared > 0.0f))
            {
                return v;
            }
            const float two = 2.0f / squared;
            const Three once = Cross(v, axis);
            const Three twice = Cross(once, axis);
            return {v.x + two * (turn.w * once.x + twice.x), v.y + two * (turn.w * once.y + twice.y),
                    v.z + two * (turn.w * once.z + twice.z)};
        }

        /// Half of the straight part of a capsule
        float StraightOf(const BodyShape &shape) { return Size(Size(shape.height) * 0.5f - Size(shape.radius)); }

        /// How far a point, in the shape's own axes from its middle, is from its edge; below 0 inside. Not a number, which is
        /// near nothing, for a place that is none.
        float DistanceTo(const BodyShape &shape, const Three &point)
        {
            if (!std::isfinite(point.x + point.y + point.z))
            {
                return std::numeric_limits<float>::quiet_NaN();
            }
            if (shape.kind == static_cast<std::int32_t>(BodyShapeKind::Capsule))
            {
                const float straight = StraightOf(shape);
                const Three to{point.x, point.y - std::clamp(point.y, -straight, straight), point.z};
                return std::sqrt(Dot(to, to)) - Size(shape.radius);
            }
            const Three past{std::abs(point.x) - Size(shape.halfExtents.x), std::abs(point.y) - Size(shape.halfExtents.y),
                             std::abs(point.z) - Size(shape.halfExtents.z)};
            const Three outside{Size(past.x), Size(past.y), Size(past.z)};
            return std::sqrt(Dot(outside, outside)) + std::min(std::max({past.x, past.y, past.z}), 0.0f);
        }

        /// How far a ray goes until it meets a ball. `to`: from its start to the middle. `way`: of length 1. None when it starts
        /// in the ball, or goes away from it.
        std::optional<float> MeetsBall(const Three &to, const Three &way, const float size)
        {
            const float along = Dot(to, way);
            if (!(Dot(to, to) - size * size > 0.0f) || along <= 0.0f)
            {
                return std::nullopt;
            }
            // From the point of the ray that is nearest to the centre: exact also for a small one far away
            const Three aside{to.x - way.x * along, to.y - way.y * along, to.z - way.z * along};
            const float inside = size * size - Dot(aside, aside);
            if (inside < 0.0f)
            {
                return std::nullopt;
            }
            return std::max(along - std::sqrt(inside), 0.0f);
        }

        std::optional<float> MeetsBox(const Three &from, const Three &way, const Three &half)
        {
            float in = 0.0f;
            float out = std::numeric_limits<float>::infinity();
            for (const auto &[start, step, size] : {std::array{from.x, way.x, half.x}, std::array{from.y, way.y, half.y},
                                                    std::array{from.z, way.z, half.z}})
            {
                if (step == 0.0f)
                {
                    if (std::abs(start) > size)
                    {
                        return std::nullopt;
                    }
                    continue;
                }
                const float one = (-size - start) / step;
                const float other = (size - start) / step;
                in = std::max(in, std::min(one, other));
                out = std::min(out, std::max(one, other));
            }
            return in <= out ? std::optional(in) : std::nullopt;
        }

        std::optional<float> MeetsCapsule(const Three &from, const Three &way, const float straight, const float radius)
        {
            std::optional<float> nearest;
            const auto take = [&nearest](const std::optional<float> at)
            {
                if (at && (!nearest || *at < *nearest))
                {
                    nearest = at;
                }
            };
            // The round ends, and the side between them; where it goes into the side through an end, it met the end before
            take(MeetsBall({-from.x, straight - from.y, -from.z}, way, radius));
            take(MeetsBall({-from.x, -straight - from.y, -from.z}, way, radius));
            const float across = way.x * way.x + way.z * way.z;
            if (across > 0.0f)
            {
                const float along = -(from.x * way.x + from.z * way.z) / across;
                const float x = from.x + way.x * along;
                const float z = from.z + way.z * along;
                const float inside = radius * radius - (x * x + z * z);
                if (inside >= 0.0f)
                {
                    const float at = along - std::sqrt(inside / across);
                    if (at >= 0.0f && std::abs(from.y + way.y * at) <= straight)
                    {
                        take(at);
                    }
                }
            }
            return nearest;
        }

        /// How far a ray goes until it meets the shape, in the shape's own axes from its middle; none when it starts in it
        std::optional<float> Meets(const BodyShape &shape, const Three &from, const Three &way)
        {
            if (!(DistanceTo(shape, from) > 0.0f))
            {
                return std::nullopt; // (also when that is not a number)
            }
            if (shape.kind == static_cast<std::int32_t>(BodyShapeKind::Capsule))
            {
                return MeetsCapsule(from, way, StraightOf(shape), Size(shape.radius));
            }
            return MeetsBox(from, way, {Size(shape.halfExtents.x), Size(shape.halfExtents.y), Size(shape.halfExtents.z)});
        }

        /// One of the entities asked about: a shape, or a ball of `radius` without one
        struct Asked
        {
            Entity entity;
            Three at;
            float radius = 0.0f;
            const BodyShape *shape = nullptr;
            const Rotation *turn = nullptr;

            /// A direction in the shape's own axes
            [[nodiscard]] Three Own(const Three &v) const { return turn != nullptr ? Unturned(*turn, v) : v; }
            /// A place in them, from the shape's middle
            [[nodiscard]] Three OwnPlace(const Three &p) const { return Own(p - at) - shape->offset; }
        };

        /// Calls `visit` with each entity that has `types`
        template <typename Visit>
        void EachOf(const Entities &entities, const std::span<const ComponentId> types, const bool needsBody, const Visit &visit)
        {
            const ComponentId position = IdOf<Position>();
            const std::array more{IdOf<Body>(), IdOf<BodyShape>(), IdOf<Rotation>()};
            std::vector<ComponentId> wanted{position};
            for (const ComponentId type : types)
            {
                if (std::ranges::find(wanted, type) == wanted.end())
                {
                    wanted.push_back(type);
                }
            }
            for (const ChunkView &chunk : entities.Chunks(wanted, more))
            {
                const auto positions = chunk.Read<Position>();
                const auto bodies = chunk.TryRead<Body>();
                const auto shapes = chunk.TryRead<BodyShape>();
                if (shapes.empty())
                {
                    if (bodies.empty() && needsBody)
                    {
                        continue;
                    }
                    for (std::size_t i = 0; i < chunk.Count(); ++i)
                    {
                        visit(Asked{chunk.Handles()[i], ThreeOf(positions[i]), bodies.empty() ? 0.0f : std::max(bodies[i].radius, 0.0f)});
                    }
                    continue;
                }
                const auto turns = chunk.TryRead<Rotation>();
                for (std::size_t i = 0; i < chunk.Count(); ++i)
                {
                    visit(Asked{chunk.Handles()[i], ThreeOf(positions[i]), 0.0f, &shapes[i], turns.empty() ? nullptr : &turns[i]});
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
        EachOf(entities, types, false, [&](const Asked &one)
        {
            if (one.shape != nullptr)
            {
                const float distance = DistanceTo(*one.shape, one.OwnPlace(ThreeOf(point)));
                if (distance <= radius)
                {
                    found.push_back({one.entity, distance});
                }
                return;
            }
            const Three to = one.at - ThreeOf(point);
            const float squared = Dot(to, to);
            const float reach = radius + one.radius;
            if (reach >= 0.0f && squared <= reach * reach)
            {
                found.push_back({one.entity, std::sqrt(squared) - one.radius});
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
        const Three way{direction.x / length, direction.y / length, direction.z / length};
        std::optional<EntityRayHit> hit;
        float nearest = distance;
        EachOf(entities, types, true, [&](const Asked &one)
        {
            const std::optional<float> at = one.shape != nullptr ? Meets(*one.shape, one.OwnPlace(ThreeOf(from)), one.Own(way))
                                                                 : MeetsBall(one.at - ThreeOf(from), way, one.radius);
            if (at && (*at < nearest || (!hit && *at <= nearest)))
            {
                nearest = *at;
                hit = EntityRayHit{one.entity, *at, {from.x + way.x * *at, from.y + way.y * *at, from.z + way.z * *at}};
            }
        });
        return hit;
    }
}
