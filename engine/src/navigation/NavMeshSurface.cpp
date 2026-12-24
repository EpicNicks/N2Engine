#include "engine/navigation/NavMeshSurface.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <span>

#include <math/Matrix.hpp>
#include <math/Quaternion.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/navigation/NavAgent.hpp"
#include "engine/physics/BoxCollider.hpp"
#include "engine/physics/CapsuleCollider.hpp"
#include "engine/physics/CharacterController.hpp"
#include "engine/physics/Rigidbody.hpp"
#include "engine/physics/SphereCollider.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshRenderer.hpp"

namespace N2Engine::AI
{
    namespace
    {
        using Math::Vector3;

        /// Main thread only, like the scene. Never destroyed: a process that ends without Application::Shutdown frees its
        /// last scene during static destruction, and the surfaces in it still take themselves off the list then
        std::vector<NavMeshSurface *> &Surfaces()
        {
            static auto *const surfaces = new std::vector<NavMeshSurface *>;
            return *surfaces;
        }

        bool Moves(const GameObject &object)
        {
            const auto *const body = object.GetComponent<Physics::Rigidbody>();
            return (body != nullptr && body->GetBodyType() != Physics::BodyType::Static) ||
                   object.HasComponent<Physics::CharacterController>() || object.HasComponent<NavAgent>();
        }

        class Collector
        {
        public:
            Collector(const NavMeshSurface &surface, NavMeshGeometry &geometry) : _surface(surface), _geometry(geometry)
            {
                const Positionable *const place = surface.GetGameObject().GetPositionable();
                const Vector3 centre = place != nullptr ? place->GetPosition() : Vector3(0, 0, 0);
                const auto bound = [](const float at, const float half, const float sign)
                { return half > 0 ? at + sign * half : sign * std::numeric_limits<float>::max(); };
                _low = Vector3(bound(centre.x, surface.area.x, -1), bound(centre.y, surface.area.y, -1), bound(centre.z, surface.area.z, -1));
                _high = Vector3(bound(centre.x, surface.area.x, 1), bound(centre.y, surface.area.y, 1), bound(centre.z, surface.area.z, 1));
            }

            void Object(GameObject &object)
            {
                if (!object.IsActiveInHierarchy() || Moves(object))
                {
                    return;
                }
                if (((static_cast<std::uint32_t>(_surface.layerMask) >> object.GetLayer()) & 1u) != 0)
                {
                    Parts(object);
                }
                for (const GameObject::Ptr &child : object.GetChildren())
                {
                    if (child)
                    {
                        Object(*child);
                    }
                }
            }

        private:
            void Parts(GameObject &object)
            {
                const Positionable *const place = object.GetPositionable();
                if (place == nullptr)
                {
                    return;
                }
                if (_surface.source != NavMeshSource::Colliders)
                {
                    object.ForEachComponent<Rendering::MeshRenderer>(
                        [&](const Rendering::MeshRenderer &renderer)
                        {
                            if (renderer.IsActive() && renderer.GetMesh())
                            {
                                Mesh(*renderer.GetMesh(), *place);
                            }
                        });
                }
                if (_surface.source != NavMeshSource::Meshes)
                {
                    object.ForEachComponent<Physics::ICollider>(
                        [&](const Physics::ICollider &collider)
                        {
                            if (collider.IsActive() && !collider.IsTrigger())
                            {
                                Collider(collider, *place);
                            }
                        });
                }
            }

            void Mesh(const Rendering::Mesh &mesh, const Positionable &place)
            {
                const auto &world = place.GetWorldMatrix();
                std::vector<Vector3> points;
                points.reserve(mesh.GetVertices().size());
                for (const auto &vertex : mesh.GetVertices())
                {
                    points.push_back(world.TransformPoint(Vector3(vertex.position[0], vertex.position[1], vertex.position[2])));
                }
                // A mirrored object's triangles wind the other way
                const Vector3 origin = world.TransformPoint({0, 0, 0});
                const Vector3 x = world.TransformPoint({1, 0, 0}) - origin;
                const Vector3 y = world.TransformPoint({0, 1, 0}) - origin;
                const Vector3 z = world.TransformPoint({0, 0, 1}) - origin;
                const float volume = x.x * (y.y * z.z - y.z * z.y) - x.y * (y.x * z.z - y.z * z.x) + x.z * (y.x * z.y - y.y * z.x);
                Add(points, mesh.GetIndices(), volume < 0);
            }

            /// Physics does not scale a collider with its object, so neither does this
            void Collider(const Physics::ICollider &collider, const Positionable &place)
            {
                std::vector<Vector3> points;
                std::vector<std::uint32_t> indices;
                const auto shape = [&](const Renderer::Common::MeshData &data, const auto &put)
                {
                    for (const auto &vertex : data.vertices)
                    {
                        points.push_back(put(Vector3(vertex.position[0], vertex.position[1], vertex.position[2])));
                    }
                    indices = data.indices;
                };
                if (const auto *const box = dynamic_cast<const Physics::BoxCollider *>(&collider))
                {
                    const Vector3 size = box->GetSize();
                    shape(Rendering::Mesh::MakeCube(),
                          [&](const Vector3 &at) { return Vector3(at.x * size.x, at.y * size.y, at.z * size.z); });
                }
                else if (const auto *const sphere = dynamic_cast<const Physics::SphereCollider *>(&collider))
                {
                    const float across = 2 * sphere->GetRadius();
                    shape(Rendering::Mesh::MakeSphere(), [&](const Vector3 &at) { return at * across; });
                }
                else if (const auto *const capsule = dynamic_cast<const Physics::CapsuleCollider *>(&collider))
                {
                    // A sphere pulled apart at its middle, along y
                    const float across = 2 * capsule->GetRadius();
                    const float half = std::max(capsule->GetHeight() * 0.5f - capsule->GetRadius(), 0.0f);
                    shape(Rendering::Mesh::MakeSphere(),
                          [&](const Vector3 &at)
                          { return Vector3(at.x * across, at.y * across + (at.y >= 0 ? half : -half), at.z * across); });
                }
                const Vector3 position = place.GetPosition();
                const Math::Quaternion rotation = place.GetRotation();
                const Vector3 offset = collider.GetOffset();
                for (Vector3 &at : points)
                {
                    at = position + rotation * (offset + at);
                }
                Add(points, indices, false);
            }

            /// Adds what is in the box; a triangle that is partly in it is cut
            void Add(const std::span<const Vector3> points, const std::span<const std::uint32_t> indices, const bool mirrored)
            {
                const auto first = static_cast<std::uint32_t>(_geometry.vertices.size());
                _geometry.vertices.insert(_geometry.vertices.end(), points.begin(), points.end());
                for (std::size_t i = 0; i + 2 < indices.size(); i += 3)
                {
                    const Vector3 &a = points[indices[i]];
                    const Vector3 &b = points[indices[i + 1]];
                    const Vector3 &c = points[indices[i + 2]];
                    if (std::max({a.x, b.x, c.x}) < _low.x || std::min({a.x, b.x, c.x}) > _high.x ||
                        std::max({a.y, b.y, c.y}) < _low.y || std::min({a.y, b.y, c.y}) > _high.y ||
                        std::max({a.z, b.z, c.z}) < _low.z || std::min({a.z, b.z, c.z}) > _high.z)
                    {
                        continue;
                    }
                    Clip({a, mirrored ? c : b, mirrored ? b : c}, first + indices[i], first + indices[i + (mirrored ? 2 : 1)],
                         first + indices[i + (mirrored ? 1 : 2)]);
                }
            }

            /// Adds the part of a triangle that is in the box
            void Clip(const std::array<Vector3, 3> &corners, const std::uint32_t a, const std::uint32_t b, const std::uint32_t c)
            {
                const auto inside = [&](const Vector3 &at)
                {
                    return at.x >= _low.x && at.x <= _high.x && at.y >= _low.y && at.y <= _high.y && at.z >= _low.z &&
                           at.z <= _high.z;
                };
                if (std::ranges::all_of(corners, inside))
                {
                    _geometry.indices.insert(_geometry.indices.end(), {a, b, c});
                    return;
                }
                std::vector<Vector3> shape(corners.begin(), corners.end());
                const auto cut = [&](const auto &distance) // keeps what has a distance of 0 or more
                {
                    std::vector<Vector3> kept;
                    for (std::size_t i = 0; i < shape.size(); ++i)
                    {
                        const Vector3 &from = shape[i];
                        const Vector3 &to = shape[(i + 1) % shape.size()];
                        const float d0 = distance(from);
                        const float d1 = distance(to);
                        if (d0 >= 0)
                        {
                            kept.push_back(from);
                        }
                        if ((d0 < 0) != (d1 < 0))
                        {
                            kept.push_back(from + (to - from) * (d0 / (d0 - d1)));
                        }
                    }
                    shape = std::move(kept);
                };
                cut([&](const Vector3 &at) { return at.x - _low.x; });
                cut([&](const Vector3 &at) { return _high.x - at.x; });
                cut([&](const Vector3 &at) { return at.y - _low.y; });
                cut([&](const Vector3 &at) { return _high.y - at.y; });
                cut([&](const Vector3 &at) { return at.z - _low.z; });
                cut([&](const Vector3 &at) { return _high.z - at.z; });
                const auto first = static_cast<std::uint32_t>(_geometry.vertices.size());
                _geometry.vertices.insert(_geometry.vertices.end(), shape.begin(), shape.end());
                for (std::uint32_t i = 2; i < shape.size(); ++i)
                {
                    _geometry.indices.insert(_geometry.indices.end(), {first, first + i - 1, first + i});
                }
            }

            const NavMeshSurface &_surface;
            NavMeshGeometry &_geometry;
            Vector3 _low;
            Vector3 _high;
        };
    }

    NavMeshSurface::NavMeshSurface(GameObject &gameObject) : SerializableComponent(gameObject)
    {
        _gameObject.CreatePositionable();

        RegisterMember(NAMEOF(agentRadius), agentRadius).Range(0.0, 100.0).Tooltip("Agents keep this far from walls and edges");
        RegisterMember(NAMEOF(agentHeight), agentHeight).Range(0.01, 1000.0).Tooltip("Where there is less room above, they do not go");
        RegisterMember(NAMEOF(maxSlope), maxSlope).Range(0.0, 85.0).Tooltip("The steepest ground they walk on, in degrees from flat");
        RegisterMember(NAMEOF(maxStep), maxStep).Range(0.0, 100.0).Tooltip("The tallest step they walk up");
        RegisterMember(NAMEOF(cellSize), cellSize).Range(0.0, 100.0)
            .Tooltip("How finely the ground is measured; 0 is a third of the radius, or more for a tall agent. Half of it takes about four times as long.");
        RegisterMember(NAMEOF(minArea), minArea).Range(0.0, 1.0e6).Tooltip("Pieces of ground smaller than this are left out, in square units");
        RegisterMember(NAMEOF(source), source).Tooltip("What counts as ground and walls. Objects that move never do.");
        RegisterMember(NAMEOF(layerMask), layerMask).Tooltip("The layers it takes, as a bit mask (-1 is every layer)");
        RegisterMember(NAMEOF(area), area).Tooltip("Half the size of the box around this object that is baked; 0 on an axis takes all");
        RegisterAssetRef("navMesh", _navMesh).Tooltip("The baked file. Without one the scene is baked when it starts.");
    }

    NavMeshSurface::~NavMeshSurface()
    {
        std::erase(Surfaces(), this);
    }

    void NavMeshSurface::OnAttach()
    {
        if (!_listed)
        {
            _listed = true;
            Surfaces().push_back(this);
        }
    }

    void NavMeshSurface::OnDestroy()
    {
        _listed = false;
        std::erase(Surfaces(), this);
    }

    void NavMeshSurface::OnFixedUpdate()
    {
        (void)GetMesh();
    }

    void NavMeshSurface::OnEditorFieldsChanged(const std::span<const std::string> /*changed*/)
    {
        _tried = false;
    }

    NavMeshSettings NavMeshSurface::GetSettings() const
    {
        return {.agentRadius = agentRadius, .agentHeight = agentHeight, .maxSlope = maxSlope, .maxStep = maxStep,
                .cellSize = cellSize, .minArea = minArea};
    }

    NavMeshGeometry NavMeshSurface::CollectGeometry() const
    {
        NavMeshGeometry geometry;
        if (const Scene *const scene = GetGameObject().GetScene())
        {
            Collector collector(*this, geometry);
            for (const GameObject::Ptr &root : scene->GetRootGameObjects())
            {
                if (root)
                {
                    collector.Object(*root);
                }
            }
        }
        return geometry;
    }

    std::expected<std::shared_ptr<NavMesh>, std::string> NavMeshSurface::BakeMesh() const
    {
        const NavMeshGeometry geometry = CollectGeometry();
        return NavMesh::Bake(geometry.vertices, geometry.indices, GetSettings(), Jobs::WorkerPool::Shared());
    }

    std::expected<void, std::string> NavMeshSurface::Bake()
    {
        _tried = true;
        auto mesh = BakeMesh();
        if (!mesh)
        {
            return std::unexpected(std::move(mesh.error()));
        }
        _baked = std::move(*mesh);
        return {};
    }

    std::shared_ptr<const NavMesh> NavMeshSurface::GetMesh()
    {
        if (!_baked && !_navMesh && !_tried)
        {
            if (const auto baked = Bake(); !baked)
            {
                Logger::Warn(std::format("NavMeshSurface of '{}': {}", GetGameObject().GetName(), baked.error()));
            }
        }
        return _baked ? _baked : _navMesh;
    }

    void NavMeshSurface::SetNavMesh(std::shared_ptr<NavMesh> mesh)
    {
        _navMesh = std::move(mesh);
        _baked.reset();
        _tried = false;
    }

    std::vector<NavMeshSurface *> NavMeshSurface::In(const Scene &scene)
    {
        std::vector<NavMeshSurface *> found;
        std::ranges::copy_if(Surfaces(), std::back_inserter(found),
                             [&](const NavMeshSurface *const surface)
                             {
                                 return surface->GetGameObject().GetScene() == &scene && surface->IsActive() &&
                                        surface->GetGameObject().IsActiveInHierarchy();
                             });
        return found;
    }

    std::shared_ptr<const NavMesh> MeshAt(const Scene &scene, const Vector3 &point, const float reach)
    {
        std::shared_ptr<const NavMesh> best;
        float least = std::numeric_limits<float>::max();
        const std::vector<NavMeshSurface *> surfaces = NavMeshSurface::In(scene);
        for (NavMeshSurface *const surface : surfaces)
        {
            auto mesh = surface->GetMesh();
            const auto near = mesh ? mesh->NearestPoint(point, reach) : std::nullopt;
            if (!near)
            {
                continue;
            }
            const float x = near->x - point.x;
            const float y = near->y - point.y;
            const float z = near->z - point.z;
            if (const float distance = x * x + y * y + z * z; distance < least)
            {
                least = distance;
                best = std::move(mesh);
            }
        }
        return best;
    }
}
