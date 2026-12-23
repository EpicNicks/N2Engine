#include "engine/rendering/Crowd.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <stdexcept>

#include <renderer/common/RenderState.hpp>

#include "engine/GameObject.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/jobs/WorkerPool.hpp"
#include "engine/serialization/MathSerialization.hpp"

namespace N2Engine::Rendering
{
    namespace
    {
        constexpr float kIdentity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

        /// Number `index` of the stream `seed`, in [-1, 1): splitmix64, whose results are the same on every machine
        float Random(const std::uint64_t seed, const std::uint64_t index)
        {
            std::uint64_t z = seed * 0xD1342543DE82EF95ull + (index + 1) * 0x9E3779B97F4A7C15ull;
            z = (z ^ z >> 30) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ z >> 27) * 0x94D049BB133111EBull;
            z ^= z >> 31;
            return static_cast<float>(z >> 40) / static_cast<float>(1u << 23) - 1.0f; // 24 bits: exact in a float
        }

        bool IsFinite(const Math::Vector3 &v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        /// Around some points; none at first
        struct Box
        {
            float low[3] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                            std::numeric_limits<float>::max()};
            float high[3] = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                             std::numeric_limits<float>::lowest()};

            void Add(const std::size_t axis, const float from, const float to)
            {
                low[axis] = std::min(low[axis], from);
                high[axis] = std::max(high[axis], to);
            }
        };

        std::optional<BoundingBox> Around(const std::vector<Box> &boxes)
        {
            Box all;
            for (const Box &box : boxes)
            {
                for (std::size_t axis = 0; axis < 3; ++axis)
                {
                    all.Add(axis, box.low[axis], box.high[axis]);
                }
            }
            if (all.low[0] > all.high[0])
            {
                return std::nullopt;
            }
            return BoundingBox(Math::Vector3(all.low[0], all.low[1], all.low[2]),
                               Math::Vector3(all.high[0], all.high[1], all.high[2]));
        }
    }

    Crowd::Crowd(GameObject &gameObject) : IRenderable(gameObject)
    {
        _gameObject.CreatePositionable();
        RegisterMember(NAMEOF(_startCount), _startCount).Range(0.0, kMaxCountLimit).Tooltip("Made when the scene starts");
        RegisterMember(NAMEOF(_maxCount), _maxCount).Range(0.0, kMaxCountLimit).Tooltip("Spawn makes no more than this many at once");
        RegisterMember(NAMEOF(_area), _area).Tooltip("Half the size of the box they start in");
        RegisterMember(NAMEOF(_velocity), _velocity).Tooltip("Units a second");
        RegisterMember(NAMEOF(_velocitySpread), _velocitySpread).Tooltip("At random, up to this much more or less");
        RegisterMember(NAMEOF(_lifetime), _lifetime).Range(0.0, 1'000'000.0).Tooltip("Seconds; 0 for ever");
        RegisterMember(NAMEOF(_components), _components).Tooltip("More entity components, by name, with commas between them");
        RegisterMember(NAMEOF(_seed), _seed).Tooltip("Another number gives another crowd");
        RegisterAssetRef(NAMEOF(_mesh), _mesh);
        RegisterAssetRefList(NAMEOF(_materials), _materials);
        RegisterMember(NAMEOF(_faceVelocity), _faceVelocity).Tooltip("With a mesh: its front (+Z) goes the way it moves");
        RegisterAssetRef(NAMEOF(_texture), _texture);
        RegisterMember(NAMEOF(_color), _color);
        RegisterMember(NAMEOF(_size), _size).Tooltip("Width and height of a sprite");
        RegisterMember(NAMEOF(_facing), _facing);
        RegisterMember(NAMEOF(_blendMode), _blendMode);
        RegisterMember(NAMEOF(_sortingOrder), _sortingOrder);
    }

    Crowd::~Crowd()
    {
        // Freed without OnDestroy (its object never joined a scene), it may outlive its renderer, so that is not called
        ReleaseRenderResources(false);
    }

    std::string Crowd::GetTypeName() const
    {
        return NAMEOF(Crowd);
    }

    // ---------------------------------------------------------------- entities

    void Crowd::OnAttach()
    {
        Scene *const scene = GetGameObject().GetScene();
        if (scene == nullptr)
        {
            return;
        }
        ECS::Entities &store = scene->GetOrCreateEntities();
        _link.Add(store, *this);
        if (_group.Store() != &store && !store.StartsSources())
        {
            StartEntities();
        }
    }

    void Crowd::StartEntities()
    {
        Scene *const scene = GetGameObject().GetScene();
        if (scene == nullptr)
        {
            return;
        }
        ECS::Entities &store = scene->GetOrCreateEntities();
        _group.MoveTo(store);
        if (const Positionable *const place = GetGameObject().GetPositionable())
        {
            Make(store, *place, _startCount, {}, nullptr);
        }
    }

    void Crowd::OnDestroy()
    {
        _link.Remove();
        _group.Reset();
        CleanupRenderResources(_renderer);
        CleanupRenderResources(_meshResources.GetRenderer());
    }

    void Crowd::Clear()
    {
        if (ECS::Entities *const store = _group.Store())
        {
            store->ClearGroup(_group.Number());
        }
    }

    void Crowd::SetComponent(const ECS::ComponentId type, const std::span<const std::byte> value)
    {
        const ECS::ComponentDesc &desc = ECS::ComponentTypes::Get(type);
        if (type == ECS::IdOf<ECS::Position>() || type == ECS::IdOf<ECS::Velocity>() || type == ECS::IdOf<ECS::Lifetime>())
        {
            throw std::invalid_argument(std::format("a Crowd sets '{}' from its own settings", desc.name));
        }
        if (value.size() != desc.size)
        {
            throw std::invalid_argument(std::format("entity component '{}' has {} bytes, not {}", desc.name, desc.size,
                                                    value.size()));
        }
        _values[type].assign(value.begin(), value.end());
    }

    std::vector<std::byte> Crowd::GetComponent(const ECS::ComponentId type) const
    {
        const auto found = _values.find(type);
        return found != _values.end() ? found->second : ECS::ComponentTypes::Get(type).defaults;
    }

    ECS::EntityTemplate Crowd::MakeTemplate()
    {
        ECS::EntityTemplate result;
        std::string unknown;
        for (std::size_t begin = 0; begin < _components.size();)
        {
            const std::size_t end = std::min(_components.find(',', begin), _components.size());
            std::string_view name = std::string_view(_components).substr(begin, end - begin);
            begin = end + 1;
            while (!name.empty() && name.front() == ' ')
            {
                name.remove_prefix(1);
            }
            while (!name.empty() && name.back() == ' ')
            {
                name.remove_suffix(1);
            }
            if (name.empty())
            {
                continue;
            }
            if (const ECS::ComponentId type = ECS::ComponentTypes::Find(name); type.IsValid())
            {
                result.With(type);
            }
            else
            {
                unknown += std::format("{}'{}'", unknown.empty() ? "" : ", ", name);
            }
        }
        if (!unknown.empty() && _warnedComponents != _components)
        {
            _warnedComponents = _components;
            Logger::Warn(std::format("Crowd on '{}': there is no entity component {} (is its native plugin loaded?)",
                                     GetGameObject().GetName(), unknown));
        }
        for (const auto &[type, value] : _values)
        {
            result.With(type, value);
        }
        result.With(ECS::Position{}).With(ECS::Velocity{});
        if (_lifetime > 0.0f)
        {
            result.With(ECS::Lifetime{_lifetime});
        }
        return result;
    }

    std::size_t Crowd::Spawn(const int count, const std::optional<Math::Vector3> &at, std::vector<ECS::Entity> *created)
    {
        Scene *const scene = GetGameObject().GetScene();
        const Positionable *const place = GetGameObject().GetPositionable();
        if (count <= 0 || scene == nullptr || place == nullptr)
        {
            return 0;
        }
        ECS::Entities &store = scene->GetOrCreateEntities();
        if (_group.Store() != &store)
        {
            StartEntities();
        }
        return Make(store, *place, count, at, created);
    }

    std::size_t Crowd::Make(ECS::Entities &store, const Positionable &place, const int count,
                            const std::optional<Math::Vector3> &at, std::vector<ECS::Entity> *created)
    {
        if (count <= 0)
        {
            return 0;
        }
        const std::size_t limit = static_cast<std::size_t>(std::clamp(_maxCount, 0, kMaxCountLimit));
        const std::size_t there = _group.Count();
        const std::size_t making = there < limit ? std::min(static_cast<std::size_t>(count), limit - there) : 0;
        if (making == 0)
        {
            return 0;
        }

        std::vector<ECS::Entity> made;
        made.reserve(making);
        store.Create(MakeTemplate(), making, &made, _group.Number());

        const Math::Vector3 centre = at.value_or(place.GetPosition());
        const Math::Quaternion turn = place.GetRotation();
        const auto seed = static_cast<std::uint64_t>(static_cast<std::uint32_t>(_seed));
        std::uint64_t &everMade = _group.Counter();
        for (const ECS::Entity entity : made)
        {
            const std::uint64_t first = everMade++ * 6;
            const auto random = [&](const std::uint64_t i) { return Random(seed, first + i); };
            const Math::Vector3 from =
                centre + turn * Math::Vector3(_area.x * random(0), _area.y * random(1), _area.z * random(2));
            const Math::Vector3 going = turn * Math::Vector3(_velocity.x + _velocitySpread.x * random(3),
                                                             _velocity.y + _velocitySpread.y * random(4),
                                                             _velocity.z + _velocitySpread.z * random(5));
            *store.Get<ECS::Position>(entity) = {from.x, from.y, from.z};
            *store.Get<ECS::Velocity>(entity) = {going.x, going.y, going.z};
        }
        if (created != nullptr)
        {
            created->insert(created->end(), made.begin(), made.end());
        }
        return making;
    }

    // ---------------------------------------------------------------- the picture

    void Crowd::BuildQuads(Renderer::Common::MeshData &mesh, const CameraBasis &camera)
    {
        const ECS::Entities *const store = _group.Store();
        std::vector<ECS::ChunkView> chunks;
        if (store != nullptr)
        {
            const std::array reads{ECS::IdOf<ECS::Position>()};
            const std::array optional{ECS::IdOf<ECS::Scale>(), ECS::IdOf<ECS::Tint>()};
            chunks = store->Chunks(reads, optional, _group.Number());
        }
        // Where each chunk's quads begin
        std::vector<std::size_t> first(chunks.size());
        std::size_t count = 0;
        for (std::size_t i = 0; i < chunks.size(); ++i)
        {
            first[i] = count;
            count += chunks[i].Count();
        }

        mesh.vertices.resize(count * 4);
        // The indices depend on the count alone: only new quads need theirs written
        const std::size_t oldQuads = mesh.indices.size() / 6;
        mesh.indices.resize(count * 6);
        for (std::size_t quad = oldQuads; quad < count; ++quad)
        {
            const auto base = static_cast<std::uint32_t>(quad * 4);
            const std::array<std::uint32_t, 6> corners{base, base + 1, base + 2, base, base + 2, base + 3};
            std::ranges::copy(corners, mesh.indices.begin() + static_cast<std::ptrdiff_t>(quad * 6));
        }

        Math::Vector3 right = camera.right;
        Math::Vector3 up = camera.up;
        Math::Vector3 normal = camera.forward * -1.0f;
        if (_facing == CrowdFacing::Ground)
        {
            right = Math::Vector3(1.0f, 0.0f, 0.0f);
            up = Math::Vector3(0.0f, 0.0f, -1.0f);
            normal = Math::Vector3(0.0f, 1.0f, 0.0f);
        }
        else if (_facing == CrowdFacing::Upright)
        {
            // The camera's right without its vertical part
            const float length = std::sqrt(camera.right.x * camera.right.x + camera.right.z * camera.right.z);
            right = length > 1e-6f ? Math::Vector3(camera.right.x / length, 0.0f, camera.right.z / length)
                                   : Math::Vector3(1.0f, 0.0f, 0.0f);
            up = Math::Vector3(0.0f, 1.0f, 0.0f);
            normal = right.Cross(up);
        }

        std::vector<Box> boxes(chunks.size());
        const float halfWidth = 0.5f * _size.x;
        const float halfHeight = 0.5f * _size.y;
        Jobs::WorkerPool::Shared().ParallelFor(chunks.size(), 1, [&](const Jobs::JobRange &range)
        {
            const ECS::ChunkView &chunk = chunks[range.chunk];
            const auto positions = chunk.Read<ECS::Position>();
            const auto scales = chunk.TryRead<ECS::Scale>();
            const auto tints = chunk.TryRead<ECS::Tint>();
            Box box;
            Renderer::Common::Vertex *vertex = mesh.vertices.data() + first[range.chunk] * 4;
            for (std::size_t i = 0; i < positions.size(); ++i)
            {
                Math::Vector3 at(positions[i].x, positions[i].y, positions[i].z);
                float x = halfWidth * (scales.empty() ? 1.0f : scales[i].x);
                float y = halfHeight * (scales.empty() ? 1.0f : scales[i].y);
                if (!IsFinite(at) || !std::isfinite(x) || !std::isfinite(y))
                {
                    // Nothing to see, and nothing that spoils the box or the renderer's arithmetic
                    at = Math::Vector3::Zero;
                    x = y = 0.0f;
                }
                const ECS::Tint tint = tints.empty() ? ECS::Tint{} : tints[i];
                static constexpr float kX[4] = {-1.0f, 1.0f, 1.0f, -1.0f};
                static constexpr float kY[4] = {-1.0f, -1.0f, 1.0f, 1.0f};
                for (std::size_t corner = 0; corner < 4; ++corner, ++vertex)
                {
                    const float across = kX[corner] * x;
                    const float along = kY[corner] * y;
                    vertex->position[0] = at.x + right.x * across + up.x * along;
                    vertex->position[1] = at.y + right.y * across + up.y * along;
                    vertex->position[2] = at.z + right.z * across + up.z * along;
                    vertex->normal[0] = normal.x;
                    vertex->normal[1] = normal.y;
                    vertex->normal[2] = normal.z;
                    vertex->texCoord[0] = kX[corner] > 0.0f ? 1.0f : 0.0f;
                    vertex->texCoord[1] = kY[corner] > 0.0f ? 1.0f : 0.0f;
                    vertex->color[0] = _color.r * tint.r;
                    vertex->color[1] = _color.g * tint.g;
                    vertex->color[2] = _color.b * tint.b;
                    vertex->color[3] = _color.a * tint.a;
                    std::memset(vertex->tangent, 0, sizeof(vertex->tangent));
                    if (x != 0.0f || y != 0.0f)
                    {
                        for (std::size_t axis = 0; axis < 3; ++axis)
                        {
                            box.Add(axis, vertex->position[axis], vertex->position[axis]);
                        }
                    }
                }
            }
            boxes[range.chunk] = box;
        });

        _bounds = Around(boxes);
    }

    std::size_t Crowd::BuildInstances(std::vector<Renderer::Common::MeshInstance> &instances)
    {
        using Renderer::Common::MeshInstance;
        const ECS::Entities *const store = _group.Store();
        std::vector<ECS::ChunkView> chunks;
        if (store != nullptr)
        {
            const std::array reads{ECS::IdOf<ECS::Position>()};
            const std::array optional{ECS::IdOf<ECS::Rotation>(), ECS::IdOf<ECS::Scale>(), ECS::IdOf<ECS::Velocity>(),
                                      ECS::IdOf<ECS::Tint>()};
            chunks = store->Chunks(reads, optional, _group.Number());
        }
        std::vector<std::size_t> first(chunks.size());
        std::size_t count = 0;
        for (std::size_t i = 0; i < chunks.size(); ++i)
        {
            first[i] = count;
            count += chunks[i].Count();
        }
        instances.resize(count);

        const BoundingBox meshBounds = _mesh ? _mesh->GetBounds() : BoundingBox(Math::Vector3::Zero, Math::Vector3::Zero);
        const float centre[3] = {0.5f * (meshBounds.min.x + meshBounds.max.x), 0.5f * (meshBounds.min.y + meshBounds.max.y),
                                 0.5f * (meshBounds.min.z + meshBounds.max.z)};
        const float half[3] = {0.5f * (meshBounds.max.x - meshBounds.min.x), 0.5f * (meshBounds.max.y - meshBounds.min.y),
                               0.5f * (meshBounds.max.z - meshBounds.min.z)};
        std::vector<Box> boxes(chunks.size());
        std::vector<char> mirrors(chunks.size(), 0); // whether a chunk has one whose scale mirrors
        Jobs::WorkerPool::Shared().ParallelFor(chunks.size(), 1, [&](const Jobs::JobRange &range)
        {
            const ECS::ChunkView &chunk = chunks[range.chunk];
            const auto positions = chunk.Read<ECS::Position>();
            const auto rotations = chunk.TryRead<ECS::Rotation>();
            const auto scales = chunk.TryRead<ECS::Scale>();
            const auto velocities = _faceVelocity ? chunk.TryRead<ECS::Velocity>() : std::span<const ECS::Velocity>{};
            const auto tints = chunk.TryRead<ECS::Tint>();
            Box box;
            bool mirror = false;
            MeshInstance *instance = instances.data() + first[range.chunk];
            for (std::size_t i = 0; i < positions.size(); ++i, ++instance)
            {
                const ECS::Position &at = positions[i];
                const ECS::Scale scale = scales.empty() ? ECS::Scale{} : scales[i];
                ECS::Rotation q;
                if (!rotations.empty())
                {
                    q = rotations[i];
                }
                else if (!velocities.empty())
                {
                    // About +Y by the angle from +Z to the velocity: the half-angle from the cosine alone
                    const float x = velocities[i].x;
                    const float z = velocities[i].z;
                    if (const float length = std::sqrt(x * x + z * z); length > 1e-6f)
                    {
                        const float cosine = std::clamp(z / length, -1.0f, 1.0f);
                        q = {0.0f, std::copysign(std::sqrt(0.5f * (1.0f - cosine)), x), 0.0f,
                             std::sqrt(0.5f * (1.0f + cosine))};
                    }
                }
                // The rotation of q whatever its length, as systems let it drift
                const float square = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
                const float s = square > 0.0f ? 2.0f / square : 0.0f;
                const float rotation[9] = {
                    1.0f - s * (q.y * q.y + q.z * q.z), s * (q.x * q.y - q.z * q.w), s * (q.x * q.z + q.y * q.w),
                    s * (q.x * q.y + q.z * q.w), 1.0f - s * (q.x * q.x + q.z * q.z), s * (q.y * q.z - q.x * q.w),
                    s * (q.x * q.z - q.y * q.w), s * (q.y * q.z + q.x * q.w), 1.0f - s * (q.x * q.x + q.y * q.y)};
                const float scaling[3] = {scale.x, scale.y, scale.z};
                const float place[3] = {at.x, at.y, at.z};
                bool finite = true;
                for (std::size_t row = 0; row < 3; ++row)
                {
                    float *out = instance->model + row * 4;
                    for (std::size_t column = 0; column < 3; ++column)
                    {
                        out[column] = rotation[row * 3 + column] * scaling[column];
                        finite = finite && std::isfinite(out[column]);
                    }
                    out[3] = place[row];
                    finite = finite && std::isfinite(place[row]);
                }
                const ECS::Tint tint = tints.empty() ? ECS::Tint{} : tints[i];
                instance->color[0] = tint.r;
                instance->color[1] = tint.g;
                instance->color[2] = tint.b;
                instance->color[3] = tint.a;
                if (!finite)
                {
                    // Nothing to see, and nothing that spoils the box or the renderer's arithmetic
                    std::ranges::fill(instance->model, 0.0f);
                    continue;
                }
                mirror = mirror || scale.x * scale.y * scale.z < 0.0f;
                for (std::size_t row = 0; row < 3; ++row)
                {
                    const float *m = instance->model + row * 4;
                    const float middle = m[0] * centre[0] + m[1] * centre[1] + m[2] * centre[2] + m[3];
                    const float reach = std::abs(m[0]) * half[0] + std::abs(m[1]) * half[1] + std::abs(m[2]) * half[2];
                    box.Add(row, middle - reach, middle + reach);
                }
            }
            boxes[range.chunk] = box;
            mirrors[range.chunk] = mirror ? 1 : 0;
        });
        _bounds = Around(boxes);

        if (std::ranges::find(mirrors, 1) == mirrors.end())
        {
            return count;
        }
        const auto others = std::ranges::stable_partition(instances, [](const MeshInstance &instance)
        {
            const float *m = instance.model;
            return m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) +
                       m[2] * (m[4] * m[9] - m[5] * m[8]) >= 0.0f;
        });
        return count - others.size();
    }

    void Crowd::SetMaterial(const std::size_t index, std::shared_ptr<Material> material)
    {
        if (index >= _materials.size())
        {
            if (!material)
            {
                return; // already empty
            }
            _materials.resize(index + 1);
        }
        _materials[index] = std::move(material);
    }

    std::shared_ptr<Material> Crowd::GetMaterial(const std::size_t index) const
    {
        return index < _materials.size() ? _materials[index] : nullptr;
    }

    bool Crowd::DrawsInQueue(const RenderQueue queue) const
    {
        if (!_mesh)
        {
            return queue == (_blendMode == CrowdBlend::Cutout ? RenderQueue::Opaque : RenderQueue::Transparent);
        }
        for (std::size_t i = 0; i < _mesh->GetSubmeshCount(); ++i)
        {
            const std::shared_ptr<Material> own = GetMaterial(i);
            if (MeshDrawing::QueueFor(own ? *own : *Material::GetDefault()) == queue)
            {
                return true;
            }
        }
        return false;
    }

    RenderQueueKey Crowd::GetRenderQueue() const
    {
        if (_mesh)
        {
            const bool transparent = !DrawsInQueue(RenderQueue::Opaque) && DrawsInQueue(RenderQueue::Transparent);
            return {transparent ? RenderQueue::Transparent : RenderQueue::Opaque, _sortingOrder};
        }
        return {_blendMode == CrowdBlend::Cutout ? RenderQueue::Opaque : RenderQueue::Transparent, _sortingOrder};
    }

    void Crowd::Render(Renderer::Common::IRenderer *renderer)
    {
        using Renderer::Common::RenderState;
        for (const RenderQueue queue : {RenderQueue::Opaque, RenderQueue::Transparent})
        {
            if (DrawsInQueue(queue))
            {
                RenderInQueue(renderer, queue == RenderQueue::Opaque ? RenderState::Opaque() : RenderState::Transparent(),
                              queue);
            }
        }
    }

    void Crowd::RenderInQueue(Renderer::Common::IRenderer *renderer, const Renderer::Common::RenderState &state,
                              const RenderQueue queue)
    {
        if (renderer == nullptr)
        {
            return;
        }
        if (_group.Count() == 0)
        {
            _bounds.reset();
            return;
        }
        if (_mesh)
        {
            DrawMeshes(renderer, state, queue);
            return;
        }
        Renderer::Common::IShader *const shader = renderer->GetStandardUnlitShader();
        if (shader == nullptr)
        {
            WarnDraw("the renderer has no unlit shader");
            return;
        }
        BindRenderer(renderer);

        if (_texture.get() != _textureHandle.GetSource())
        {
            _textureHandle.Release(true);
            if (_texture)
            {
                _textureHandle = GpuCache::AcquireTexture(*renderer, _texture);
            }
            if (_material != nullptr)
            {
                _material->SetTexture(_textureHandle.GetTexture());
            }
        }
        if (_material == nullptr)
        {
            _material = renderer->CreateMaterial(shader, _textureHandle.GetTexture());
            if (_material == nullptr)
            {
                WarnDraw("the renderer cannot make its material");
                return;
            }
            _material->SetColor("uAlbedo", 1.0f, 1.0f, 1.0f, 1.0f); // the vertices carry the colour
        }
        _material->SetFloat("uAlphaCutoff", _blendMode == CrowdBlend::Cutout ? 0.5f : 0.01f);

        BuildQuads(_meshData, RenderCamera::Current());
        // In place, or made again where the renderer cannot
        if (_quads != nullptr && !renderer->UpdateMesh(_quads, _meshData))
        {
            renderer->DestroyMesh(_quads);
            _quads = nullptr;
        }
        if (_quads == nullptr)
        {
            _quads = renderer->CreateMesh(_meshData);
            if (_quads == nullptr)
            {
                WarnDraw("the renderer cannot make its mesh");
                return;
            }
        }

        Renderer::Common::RenderState drawState = state;
        drawState.cull = Renderer::Common::CullMode::None; // seen from behind too: a mirrored view, the ground from below
        drawState.additive = _blendMode == CrowdBlend::Additive;
        renderer->DrawMesh(_quads, kIdentity, _material, drawState);
    }

    void Crowd::DrawMeshes(Renderer::Common::IRenderer *renderer, const Renderer::Common::RenderState &state,
                           const RenderQueue queue)
    {
        const std::size_t upright = BuildInstances(_instances);
        const std::span<const Renderer::Common::MeshInstance> all = _instances;
        _meshResources.Bind(renderer);
        if (_meshResources.DrawInstanced(_mesh, _materials, Material::GetDefault(), all.first(upright),
                                         all.subspan(upright), _color, queue, state) == 0)
        {
            WarnDraw("the renderer cannot make its mesh or its materials");
        }
    }

    void Crowd::WarnDraw(const std::string_view why)
    {
        if (!_warnedDraw)
        {
            _warnedDraw = true;
            Logger::Warn(std::format("Crowd on '{}' is not drawn: {}", GetGameObject().GetName(), why));
        }
    }

    void Crowd::BindRenderer(Renderer::Common::IRenderer *renderer)
    {
        if (renderer == nullptr || (renderer == _renderer && !_rendererLifetime.expired()))
        {
            return;
        }
        ReleaseRenderResources(true);
        _renderer = renderer;
        _rendererLifetime = renderer->GetLifetimeToken();
    }

    void Crowd::ReleaseRenderResources(bool callRenderer)
    {
        // A renderer that is gone freed everything itself
        callRenderer = callRenderer && _renderer != nullptr && !_rendererLifetime.expired();
        if (callRenderer && _quads != nullptr)
        {
            _renderer->DestroyMesh(_quads);
        }
        if (callRenderer && _material != nullptr)
        {
            _renderer->DestroyMaterial(_material);
        }
        _textureHandle.Release(callRenderer);
        _quads = nullptr;
        _material = nullptr;
        _renderer = nullptr;
        _rendererLifetime.reset();
    }

    void Crowd::InitializeRenderResources(Renderer::Common::IRenderer *renderer)
    {
        BindRenderer(renderer);
    }

    void Crowd::CleanupRenderResources(Renderer::Common::IRenderer *renderer)
    {
        if (renderer != nullptr && renderer == _renderer)
        {
            ReleaseRenderResources(true);
        }
        if (renderer != nullptr && renderer == _meshResources.GetRenderer())
        {
            _meshResources.Release(true);
        }
    }
}
