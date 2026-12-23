// The world table's physics (n2plugin.h; docs/scripting-lua.html#native-physics): bodies and queries, on the engine's own
// Rigidbody and Physics::Raycast in 3D, and Rigidbody2D and Physics2DQueries in 2D

#include "PluginWorldInternal.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Layers.hpp"
#include "engine/physics/ICollider.hpp"
#include "engine/physics/Raycast.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics2d/Collider2D.hpp"
#include "engine/physics2d/Physics2DQueries.hpp"
#include "engine/physics2d/Rigidbody2D.hpp"
#include "engine/plugins/PluginWorld.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        using namespace Detail;

        // The header promises the default: every layer but Ignore Raycast
        static_assert(Layers::DefaultRaycastMask == 0xFFFFFFFBu);

        // ----- bodies -----

        int ResolveBodies(const char *function, const n2_object handle, const std::uint32_t dimensions,
                          Physics::Rigidbody *&body, Physics2D::Rigidbody2D *&body2d)
        {
            GameObject::Ptr object;
            if (const int code = Resolve(function, handle, object); code != N2_OK)
            {
                return code;
            }
            if (dimensions == N2_PHYSICS_3D)
            {
                body = object->GetComponent<Physics::Rigidbody>();
                return body != nullptr ? N2_OK : N2_NO_BODY;
            }
            if (dimensions == N2_PHYSICS_2D)
            {
                body2d = object->GetComponent<Physics2D::Rigidbody2D>();
                return body2d != nullptr ? N2_OK : N2_NO_BODY;
            }
            return N2_BAD_VALUE;
        }

        int PushBody(void *, const n2_object handle, const std::uint32_t dimensions, const std::uint32_t push,
                     const double *xyz)
        {
            Physics::Rigidbody *body = nullptr;
            Physics2D::Rigidbody2D *body2d = nullptr;
            if (const int code = ResolveBodies("push_body", handle, dimensions, body, body2d); code != N2_OK)
            {
                return code;
            }
            Math::Vector3 value;
            if (!ReadVector(xyz, value))
            {
                return N2_BAD_VALUE;
            }
            switch (push)
            {
            case N2_PUSH_FORCE:
                body != nullptr ? body->AddForce(value) : body2d->AddForce(Math::Vector2(value.x, value.y));
                return N2_OK;
            case N2_PUSH_IMPULSE:
                body != nullptr ? body->AddImpulse(value) : body2d->AddImpulse(Math::Vector2(value.x, value.y));
                return N2_OK;
            case N2_PUSH_TORQUE:
            case N2_PUSH_ANGULAR_IMPULSE:
                if (body2d == nullptr)
                {
                    return N2_BAD_VALUE;
                }
                push == N2_PUSH_TORQUE ? body2d->AddTorque(value.z) : body2d->AddAngularImpulse(value.z);
                return N2_OK;
            default:
                return N2_BAD_VALUE;
            }
        }

        void Give(const Math::Vector3 &value, double *xyz)
        {
            if (xyz != nullptr)
            {
                xyz[0] = value.x;
                xyz[1] = value.y;
                xyz[2] = value.z;
            }
        }

        int GetVelocity(void *, const n2_object handle, const std::uint32_t dimensions, double *linear, double *angular)
        {
            Physics::Rigidbody *body = nullptr;
            Physics2D::Rigidbody2D *body2d = nullptr;
            if (const int code = ResolveBodies("get_velocity", handle, dimensions, body, body2d); code != N2_OK)
            {
                return code;
            }
            if (body != nullptr)
            {
                Give(body->GetVelocity(), linear);
                Give(body->GetAngularVelocity(), angular);
                return N2_OK;
            }
            const Math::Vector2 velocity = body2d->GetLinearVelocity();
            Give(Math::Vector3(velocity.x, velocity.y, 0.0f), linear);
            Give(Math::Vector3(0.0f, 0.0f, body2d->GetAngularVelocity()), angular);
            return N2_OK;
        }

        int SetVelocity(void *, const n2_object handle, const std::uint32_t dimensions, const double *linear,
                        const double *angular)
        {
            Physics::Rigidbody *body = nullptr;
            Physics2D::Rigidbody2D *body2d = nullptr;
            if (const int code = ResolveBodies("set_velocity", handle, dimensions, body, body2d); code != N2_OK)
            {
                return code;
            }
            Math::Vector3 move;
            Math::Vector3 turn;
            // Both are read before either is set
            if ((linear != nullptr && !ReadVector(linear, move)) || (angular != nullptr && !ReadVector(angular, turn)))
            {
                return N2_BAD_VALUE;
            }
            if (linear != nullptr)
            {
                body != nullptr ? body->SetVelocity(move) : body2d->SetLinearVelocity(Math::Vector2(move.x, move.y));
            }
            if (angular != nullptr)
            {
                body != nullptr ? body->SetAngularVelocity(turn) : body2d->SetAngularVelocity(turn.z);
            }
            return N2_OK;
        }

        // ----- queries -----

        /// A query's numbers, read and checked once
        struct Query
        {
            n2_query asked{};
            Math::Vector3 origin;
            Math::Vector3 end;
            Math::Vector3 direction;
            Math::Vector3 halfExtents;
            Math::Quaternion rotation = Math::Quaternion::Identity;
            float radius = 0.0f;
            float angle = 0.0f;
            float maxDistance = std::numeric_limits<float>::infinity();
            std::uint32_t mask = Layers::DefaultRaycastMask;
            Physics::QueryTriggers triggers = Physics::QueryTriggers::Collide;
            bool all = false;
        };

        bool ReadQuery(const n2_query *asked, const n2_hit *hits, const std::uint32_t capacity, const std::uint32_t *found,
                       Query &query)
        {
            if (asked == nullptr || found == nullptr || (capacity > 0 && hits == nullptr) ||
                asked->struct_size < sizeof(n2_query) || asked->hit_size < sizeof(n2_hit) ||
                asked->hit_size % alignof(n2_hit) != 0 ||
                (asked->dimensions != N2_PHYSICS_2D && asked->dimensions != N2_PHYSICS_3D) ||
                (asked->flags & ~(N2_QUERY_ALL | N2_QUERY_IGNORE_TRIGGERS)) != 0)
            {
                return false;
            }
            query.asked = *asked;
            if (!ReadVector(asked->origin, query.origin) || !ReadVector(asked->end, query.end) ||
                !ReadVector(asked->direction, query.direction) || !ReadVector(asked->half_extents, query.halfExtents) ||
                !FitsAFloat(asked->radius) || !FitsAFloat(asked->angle) || std::isnan(asked->max_distance) ||
                asked->max_distance < 0.0)
            {
                return false;
            }
            const double *turn = asked->rotation;
            if ((turn[0] != 0.0 || turn[1] != 0.0 || turn[2] != 0.0 || turn[3] != 0.0) &&
                !ReadRotation(turn, query.rotation))
            {
                return false;
            }
            query.radius = static_cast<float>(asked->radius);
            query.angle = static_cast<float>(asked->angle);
            // The backends clamp a long one, infinity included (Physics::QueryRules)
            if (asked->max_distance > 0.0 && FitsAFloat(asked->max_distance))
            {
                query.maxDistance = static_cast<float>(asked->max_distance);
            }
            if (asked->layer_mask != 0)
            {
                query.mask = asked->layer_mask;
            }
            query.all = (asked->flags & N2_QUERY_ALL) != 0;
            if ((asked->flags & N2_QUERY_IGNORE_TRIGGERS) != 0)
            {
                query.triggers = Physics::QueryTriggers::Ignore;
            }
            return true;
        }

        void GiveTarget(GameObject *object, Component *collider, n2_hit &out)
        {
            out.object = object != nullptr ? HandleOf(*object) : 0;
            out.collider = collider != nullptr ? HandleOf(*collider) : 0;
        }

        void GiveHit(const Physics::RaycastHit &hit, n2_hit &out)
        {
            GiveTarget(hit.gameObject, hit.collider, out);
            Give(hit.point, out.point);
            Give(hit.normal, out.normal);
            out.distance = hit.distance;
        }

        void GiveHit(const Physics2D::RaycastHit2D &hit, n2_hit &out)
        {
            GiveTarget(hit.gameObject, hit.collider, out);
            Give(Math::Vector3(hit.point.x, hit.point.y, 0.0f), out.point);
            Give(Math::Vector3(hit.normal.x, hit.normal.y, 0.0f), out.normal);
            out.distance = hit.distance;
        }

        void GiveHit(const Physics::OverlapHit &hit, n2_hit &out) { GiveTarget(hit.gameObject, hit.collider, out); }
        void GiveHit(const Physics2D::OverlapHit2D &hit, n2_hit &out) { GiveTarget(hit.gameObject, hit.collider, out); }

        /// The caller's hits lie hit_size bytes apart: a plugin built with a later header has longer ones
        template <typename Hits>
        void GiveAll(const Hits &from, const Query &query, n2_hit *hits, const std::uint32_t capacity, std::uint32_t *found)
        {
            const std::size_t count = std::min<std::size_t>(from.size(), capacity);
            for (std::size_t i = 0; i < count; ++i)
            {
                n2_hit hit{};
                GiveHit(from[i], hit);
                std::memcpy(reinterpret_cast<unsigned char *>(hits) + i * query.asked.hit_size, &hit, sizeof(hit));
            }
            *found = static_cast<std::uint32_t>(std::min<std::size_t>(from.size(), UINT32_MAX));
        }

        int Cast3D(const Query &query, std::vector<Physics::RaycastHit> &hits)
        {
            Physics::RaycastHit hit;
            bool found = false;
            switch (query.asked.shape)
            {
            case N2_SHAPE_RAY:
                if (query.all)
                {
                    Physics::Raycast::All(query.origin, query.direction, hits, query.maxDistance, query.mask, query.triggers);
                    return N2_OK;
                }
                found = Physics::Raycast::Single(query.origin, query.direction, hit, query.maxDistance, query.mask,
                                                 query.triggers);
                break;
            case N2_SHAPE_SPHERE:
                if (query.triggers == Physics::QueryTriggers::Ignore)
                {
                    return N2_BAD_VALUE;
                }
                found = Physics::Raycast::SphereCast(query.origin, query.radius, query.direction, hit, query.maxDistance,
                                                     query.mask);
                break;
            case N2_SHAPE_CAPSULE:
                found = Physics::Raycast::CapsuleCast(query.origin, query.end, query.radius, query.direction, hit,
                                                      query.maxDistance, query.mask, query.triggers);
                break;
            default:
                return N2_BAD_VALUE;
            }
            if (found)
            {
                hits.push_back(hit);
            }
            return N2_OK;
        }

        int Cast2D(const Query &query, std::vector<Physics2D::RaycastHit2D> &hits)
        {
            const Math::Vector2 origin(query.origin.x, query.origin.y);
            const Math::Vector2 direction(query.direction.x, query.direction.y);
            Physics2D::RaycastHit2D hit;
            bool found = false;
            switch (query.asked.shape)
            {
            case N2_SHAPE_RAY:
                if (query.all)
                {
                    Physics2D::RaycastAll(origin, direction, hits, query.maxDistance, query.mask, query.triggers);
                    return N2_OK;
                }
                found = Physics2D::Raycast(origin, direction, hit, query.maxDistance, query.mask, query.triggers);
                break;
            case N2_SHAPE_SPHERE:
                found = Physics2D::CircleCast(origin, query.radius, direction, hit, query.maxDistance, query.mask,
                                              query.triggers);
                break;
            case N2_SHAPE_BOX:
                found = Physics2D::BoxCast(origin, Math::Vector2(query.halfExtents.x, query.halfExtents.y), query.angle,
                                           direction, hit, query.maxDistance, query.mask, query.triggers);
                break;
            default:
                return N2_BAD_VALUE;
            }
            if (found)
            {
                hits.push_back(hit);
            }
            return N2_OK;
        }

        int Cast(void *, const n2_query *asked, n2_hit *hits, const std::uint32_t capacity, std::uint32_t *found)
        {
            if (const int now = Now("cast"); now != N2_OK)
            {
                return now;
            }
            Query query;
            if (!ReadQuery(asked, hits, capacity, found, query) || (query.all && query.asked.shape != N2_SHAPE_RAY))
            {
                return N2_BAD_VALUE;
            }
            return Guarded("cast", [&]
            {
                // Kept between calls (main thread only): a plugin may cast many times a frame
                if (query.asked.dimensions == N2_PHYSICS_3D)
                {
                    static std::vector<Physics::RaycastHit> results;
                    results.clear();
                    const int code = Cast3D(query, results);
                    if (code == N2_OK)
                    {
                        GiveAll(results, query, hits, capacity, found);
                    }
                    return code;
                }
                static std::vector<Physics2D::RaycastHit2D> results;
                results.clear();
                const int code = Cast2D(query, results);
                if (code == N2_OK)
                {
                    GiveAll(results, query, hits, capacity, found);
                }
                return code;
            });
        }

        int Overlap(void *, const n2_query *asked, n2_hit *hits, const std::uint32_t capacity, std::uint32_t *found)
        {
            if (const int now = Now("overlap"); now != N2_OK)
            {
                return now;
            }
            Query query;
            if (!ReadQuery(asked, hits, capacity, found, query) || query.all)
            {
                return N2_BAD_VALUE;
            }
            return Guarded("overlap", [&]
            {
                if (query.asked.dimensions == N2_PHYSICS_3D)
                {
                    static std::vector<Physics::OverlapHit> results;
                    results.clear();
                    switch (query.asked.shape)
                    {
                    case N2_SHAPE_SPHERE:
                        Physics::Overlap::Sphere(query.origin, query.radius, results, query.mask, query.triggers);
                        break;
                    case N2_SHAPE_BOX:
                        Physics::Overlap::Box(query.origin, query.halfExtents, query.rotation, results, query.mask,
                                              query.triggers);
                        break;
                    case N2_SHAPE_CAPSULE:
                        Physics::Overlap::Capsule(query.origin, query.end, query.radius, results, query.mask,
                                                  query.triggers);
                        break;
                    default:
                        return N2_BAD_VALUE;
                    }
                    GiveAll(results, query, hits, capacity, found);
                    return N2_OK;
                }
                static std::vector<Physics2D::OverlapHit2D> results;
                results.clear();
                const Math::Vector2 centre(query.origin.x, query.origin.y);
                switch (query.asked.shape)
                {
                case N2_SHAPE_SPHERE:
                    Physics2D::OverlapCircle(centre, query.radius, results, query.mask, query.triggers);
                    break;
                case N2_SHAPE_BOX:
                    Physics2D::OverlapBox(centre, Math::Vector2(query.halfExtents.x, query.halfExtents.y), query.angle,
                                          results, query.mask, query.triggers);
                    break;
                default:
                    return N2_BAD_VALUE;
                }
                GiveAll(results, query, hits, capacity, found);
                return N2_OK;
            });
        }

        int GetLayerMask(void *, const char *name, std::uint32_t *mask)
        {
            if (const int now = Now("get_layer_mask"); now != N2_OK)
            {
                return now;
            }
            std::string wanted;
            if (mask == nullptr || !ReadName(name, wanted) || wanted.empty())
            {
                return N2_BAD_VALUE;
            }
            const int layer = Layers::NameToLayer(wanted);
            if (!Layers::IsValid(layer))
            {
                return N2_BAD_VALUE;
            }
            *mask = Layers::MaskOf(layer);
            return N2_OK;
        }
    }

    void Detail::AddPhysics(n2_world &world)
    {
        world.push_body = &PushBody;
        world.get_velocity = &GetVelocity;
        world.set_velocity = &SetVelocity;
        world.cast = &Cast;
        world.overlap = &Overlap;
        world.get_layer_mask = &GetLayerMask;
    }
}
