#include "engine/rendering/GpuCache.hpp"

#include <array>
#include <format>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>

#include <renderer/common/TextureOptions.hpp>

#include "engine/Logger.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/RenderSettings.hpp"
#include "engine/rendering/Shader.hpp"
#include "engine/rendering/Texture.hpp"
#include "engine/text/Font.hpp"

namespace N2Engine::Rendering
{
    namespace
    {
        using Renderer::Common::IMaterial;
        using Renderer::Common::IMesh;
        using Renderer::Common::IRenderer;
        using Renderer::Common::IShader;
        using Renderer::Common::ITexture;

        struct Entry
        {
            std::shared_ptr<const void> source;          // keeps the source's address (half the key) valid
            std::weak_ptr<const void> rendererLifetime;  // expired once the renderer that made it is gone
            void *resource = nullptr;
            std::size_t users = 0;
            std::uint64_t uploadedVersion = 0; // Mesh: the mesh version the GPU copy holds
            std::vector<GpuCache::Handle> dependencies; // Material: its shares of its textures' entries
        };

        // (renderer, source, kind, version): the version is a Material's, 0 for the other kinds
        using Key = std::tuple<const IRenderer *, const void *, GpuCache::ResourceKind, std::uint64_t>;

        std::map<Key, Entry> &Entries()
        {
            // Leaked on purpose: a component kept alive by Lua can be destroyed after function-local statics
            static auto *entries = new std::map<Key, Entry>();
            return *entries;
        }

        bool SameOwner(const std::weak_ptr<const void> &a, const std::weak_ptr<const void> &b)
        {
            return !a.owner_before(b) && !b.owner_before(a);
        }

        void Destroy(IRenderer &renderer, const GpuCache::ResourceKind kind, void *resource)
        {
            switch (kind)
            {
            case GpuCache::ResourceKind::Texture:
                renderer.DestroyTexture(static_cast<ITexture *>(resource));
                break;
            case GpuCache::ResourceKind::Mesh:
                renderer.DestroyMesh(static_cast<IMesh *>(resource));
                break;
            case GpuCache::ResourceKind::Material:
                renderer.DestroyMaterial(static_cast<IMaterial *>(resource));
                break;
            case GpuCache::ResourceKind::Shader:
                renderer.DestroyShaderProgram(static_cast<IShader *>(resource));
                break;
            }
        }
    }

    // ===== Handle =====

    GpuCache::Handle::Handle(IRenderer *renderer, std::weak_ptr<const void> rendererLifetime, const ResourceKind kind,
                             const void *source, const std::uint64_t version, void *resource)
        : _renderer(renderer), _rendererLifetime(std::move(rendererLifetime)), _kind(kind), _source(source),
          _version(version), _resource(resource)
    {
    }

    GpuCache::Handle::~Handle()
    {
        Release(false);
    }

    GpuCache::Handle::Handle(Handle &&other) noexcept
        : _renderer(std::exchange(other._renderer, nullptr)), _rendererLifetime(std::move(other._rendererLifetime)),
          _kind(other._kind), _source(std::exchange(other._source, nullptr)),
          _version(std::exchange(other._version, 0)), _resource(std::exchange(other._resource, nullptr))
    {
        other._rendererLifetime.reset();
    }

    GpuCache::Handle &GpuCache::Handle::operator=(Handle &&other) noexcept
    {
        if (this != &other)
        {
            Release(true);
            _renderer = std::exchange(other._renderer, nullptr);
            _rendererLifetime = std::move(other._rendererLifetime);
            other._rendererLifetime.reset();
            _kind = other._kind;
            _source = std::exchange(other._source, nullptr);
            _version = std::exchange(other._version, 0);
            _resource = std::exchange(other._resource, nullptr);
        }
        return *this;
    }

    ITexture *GpuCache::Handle::GetTexture() const
    {
        return _kind == ResourceKind::Texture ? static_cast<ITexture *>(_resource) : nullptr;
    }

    IMesh *GpuCache::Handle::GetMesh() const
    {
        return _kind == ResourceKind::Mesh ? static_cast<IMesh *>(_resource) : nullptr;
    }

    IMaterial *GpuCache::Handle::GetMaterial() const
    {
        return _kind == ResourceKind::Material ? static_cast<IMaterial *>(_resource) : nullptr;
    }

    IShader *GpuCache::Handle::GetShader() const
    {
        return _kind == ResourceKind::Shader ? static_cast<IShader *>(_resource) : nullptr;
    }

    bool GpuCache::Handle::Holds(const IRenderer *renderer) const
    {
        return _resource && renderer && renderer == _renderer && !_rendererLifetime.expired();
    }

    void GpuCache::Handle::Release(const bool callRenderer)
    {
        if (_source)
        {
            GpuCache::Release(_renderer, _rendererLifetime, _kind, _source, _version, callRenderer);
        }
        _renderer = nullptr;
        _rendererLifetime.reset();
        _source = nullptr;
        _version = 0;
        _resource = nullptr;
    }

    // ===== GpuCache =====

    GpuCache::Handle GpuCache::Acquire(IRenderer &renderer, const ResourceKind kind, const std::uint64_t version,
                                       std::shared_ptr<const void> source, const CreateFunction &create,
                                       const std::uint64_t uploadedVersion)
    {
        auto &entries = Entries();
        const Key key{&renderer, source.get(), kind, version};
        std::weak_ptr<const void> lifetime = renderer.GetLifetimeToken();
        if (const auto it = entries.find(key); it != entries.end())
        {
            if (SameOwner(it->second.rendererLifetime, lifetime))
            {
                ++it->second.users;
                return Handle(&renderer, std::move(lifetime), kind, source.get(), version, it->second.resource);
            }
            // Left by a destroyed renderer at the same address: its resource went with it. What the entry held of
            // another entry is let go after the erase (releasing it changes the map).
            std::vector<Handle> staleDependencies = std::move(it->second.dependencies);
            entries.erase(it);
            for (Handle &stale : staleDependencies)
            {
                stale.Release(false);
            }
        }

        std::vector<Handle> dependencies;
        void *resource = create(renderer, dependencies);
        if (!resource)
        {
            for (Handle &dependency : dependencies)
            {
                dependency.Release(true);
            }
            return {};
        }
        const void *sourceAddress = source.get();
        Entry entry;
        entry.source = std::move(source);
        entry.rendererLifetime = lifetime;
        entry.resource = resource;
        entry.users = 1;
        entry.uploadedVersion = uploadedVersion;
        entry.dependencies = std::move(dependencies);
        entries.emplace(key, std::move(entry));
        return Handle(&renderer, std::move(lifetime), kind, sourceAddress, version, resource);
    }

    void GpuCache::Release(IRenderer *renderer, const std::weak_ptr<const void> &rendererLifetime, const ResourceKind kind,
                           const void *source, const std::uint64_t version, const bool callRenderer)
    {
        auto &entries = Entries();
        const auto it = entries.find(Key{renderer, source, kind, version});
        // Not the caller's entry if a new renderer at the same address has made one since
        if (it == entries.end() || !SameOwner(it->second.rendererLifetime, rendererLifetime))
        {
            return;
        }
        if (--it->second.users > 0)
        {
            return;
        }
        if (callRenderer && renderer && !rendererLifetime.expired())
        {
            Destroy(*renderer, kind, it->second.resource);
        }
        // The entry's share of another entry (a material's texture) goes after the erase: releasing it changes
        // the map, and the texture must outlive the material that samples it
        std::vector<Handle> dependencies = std::move(it->second.dependencies);
        entries.erase(it);
        for (Handle &dependency : dependencies)
        {
            dependency.Release(callRenderer);
        }
    }

    GpuCache::Handle GpuCache::AcquireTexture(IRenderer &renderer, const std::shared_ptr<const Texture> &texture,
                                              const bool sRgb)
    {
        if (!texture || !texture->IsLoaded())
        {
            return {};
        }
        if (texture->IsRenderTarget())
        {
            // Its pixels are on the GPU: one render texture per renderer, never an sRGB copy (which a capture would not fill)
            return Acquire(renderer, ResourceKind::Texture, 0, texture,
                           [&texture](IRenderer &target, std::vector<Handle> &) -> void *
            {
                return target.CreateRenderTexture(texture->GetWidth(), texture->GetHeight());
            });
        }
        return Acquire(renderer, ResourceKind::Texture, sRgb ? 1 : 0, texture,
                       [&texture, sRgb](IRenderer &target, std::vector<Handle> &) -> void *
        {
            Renderer::Common::TextureOptions options = texture->GetTextureOptions();
            options.srgb = sRgb;
            return target.CreateTexture(texture->GetPixels().data(), texture->GetWidth(), texture->GetHeight(),
                                        Texture::GetChannels(), options);
        });
    }

    namespace
    {
        /// A lit material in linear lighting: its colour textures are sRGB textures
        bool UsesSrgbTextures(const Material &material)
        {
            // A user shader reads its textures as they are
            return material.GetShading() != ShadingModel::Unlit && !material.GetShader() &&
                   RenderSettings::GetColorSpace() == ColorSpace::Linear;
        }
    }

    std::uint64_t GpuCache::MaterialVersion(const Material &material)
    {
        constexpr std::uint64_t srgbBit = std::uint64_t{1} << 62;
        std::uint64_t version = material.GetGpuVersion() | (UsesSrgbTextures(material) ? srgbBit : 0);
        if (const auto &shader = material.GetShader())
        {
            // 30 bits of the shader's version above the material's own 32: a reloaded shader is a new GPU material
            version |= (shader->GetVersion() & 0x3FFFFFFFull) << 32;
        }
        return version;
    }

    namespace
    {
        /// A line for the log once per (shader, version, message): a shader that cannot be drawn is asked for on every material that
        /// uses it, and each ask would otherwise log
        void LogShaderProblemOnce(const Shader &shader, const std::string &message,
                                  const Logger::LogLevel level = Logger::LogLevel::Error)
        {
            static auto *logged = new std::set<std::pair<const void *, std::string>>(); // leaked on purpose, like the cache
            const std::string label = shader.GetSourcePath().empty() ? shader.GetName() : shader.GetSourcePath();
            const std::string line = std::format("Shader {}: {}", label, message);
            if (logged->insert({&shader, line + "#" + std::to_string(shader.GetVersion())}).second)
            {
                if (level == Logger::LogLevel::Warn)
                {
                    Logger::Warn(line);
                }
                else
                {
                    Logger::Error(line);
                }
            }
        }
    }

    GpuCache::Handle GpuCache::AcquireUserShader(IRenderer &renderer, const std::shared_ptr<const Shader> &shader)
    {
        if (!shader)
        {
            return {};
        }
        return Acquire(renderer, ResourceKind::Shader, shader->GetVersion(), shader,
                       [&shader](IRenderer &target, std::vector<Handle> &) -> void *
        {
            const auto userTarget = target.GetUserShaderTarget();
            if (!userTarget)
            {
                // A shader that declares a "fallback" says what to draw here, so this is expected; without one it is an error
                LogShaderProblemOnce(*shader,
                                     std::format("the {} cannot draw user shaders: materials that use it are drawn with the "
                                                 "built-in unlit shader instead",
                                                 target.GetRendererName()),
                                     shader->GetFallback().declared ? Logger::LogLevel::Warn : Logger::LogLevel::Error);
                return nullptr;
            }
            std::string error;
            const auto blob = shader->MakeBlob(*userTarget, error);
            if (!blob)
            {
                LogShaderProblemOnce(*shader, error + "; its materials are drawn with the fallback instead");
                return nullptr;
            }
            IShader *made = target.CreateUserShader(*blob);
            if (!made)
            {
                LogShaderProblemOnce(*shader, std::string("the renderer refused it (see the message above it); its materials are drawn "
                                                          "with the fallback instead"));
            }
            return made;
        });
    }

    GpuCache::Handle GpuCache::AcquireFontAtlas(IRenderer &renderer, const std::shared_ptr<const Text::Font> &font)
    {
        if (!font || !font->IsLoaded())
        {
            return {};
        }
        return Acquire(renderer, ResourceKind::Texture, 0, font, [&font](IRenderer &target, std::vector<Handle> &) -> void *
        {
            const Text::FontAtlas &atlas = font->GetSdfFont().GetAtlas();
            if (atlas.GetWidth() <= 0 || atlas.GetHeight() <= 0 || atlas.GetPixels().empty())
            {
                return nullptr;
            }
            return target.CreateTexture(atlas.GetPixels().data(), static_cast<uint32_t>(atlas.GetWidth()),
                                        static_cast<uint32_t>(atlas.GetHeight()), 1,
                                        Renderer::Common::TextureOptions::SdfAtlas());
        });
    }

    GpuCache::Handle GpuCache::AcquireMesh(IRenderer &renderer, const std::shared_ptr<const Mesh> &mesh)
    {
        if (!mesh || mesh->GetVertices().empty() || mesh->GetIndices().empty())
        {
            return {};
        }
        Handle handle = Acquire(renderer, ResourceKind::Mesh, 0, mesh, [&mesh](IRenderer &target, std::vector<Handle> &) -> void *
        {
            return target.CreateMesh(mesh->GetMeshData());
        }, mesh->GetVersion());
        SyncMesh(handle);
        return handle;
    }

    bool GpuCache::SyncMesh(Handle &handle)
    {
        if (handle._kind != ResourceKind::Mesh || !handle._source || !handle._renderer ||
            handle._rendererLifetime.expired())
        {
            return false;
        }
        auto &entries = Entries();
        const auto it = entries.find(Key{handle._renderer, handle._source, ResourceKind::Mesh, 0});
        if (it == entries.end() || !SameOwner(it->second.rendererLifetime, handle._rendererLifetime))
        {
            return false;
        }
        Entry &entry = it->second;
        const auto *mesh = static_cast<const Mesh *>(entry.source.get());
        if (entry.uploadedVersion != mesh->GetVersion())
        {
            IRenderer &renderer = *handle._renderer;
            auto *current = static_cast<IMesh *>(entry.resource);
            bool uploaded = renderer.UpdateMesh(current, mesh->GetMeshData());
            if (!uploaded)
            {
                // A backend that can't update meshes gets a new one; if even that fails, the old one stays
                if (IMesh *replacement = renderer.CreateMesh(mesh->GetMeshData()))
                {
                    renderer.DestroyMesh(current);
                    entry.resource = replacement;
                    uploaded = true;
                }
            }
            // Only an upload that happened records the version: a failed one is tried again on the next sync, and
            // the GPU copy is never taken for the current geometry when it isn't
            if (uploaded)
            {
                entry.uploadedVersion = mesh->GetVersion();
            }
        }
        handle._resource = entry.resource;
        return handle._resource != nullptr;
    }

    GpuCache::Handle GpuCache::AcquireMaterial(IRenderer &renderer, const std::shared_ptr<const Material> &material)
    {
        if (!material)
        {
            return {};
        }
        const bool sRgbTextures = UsesSrgbTextures(*material);
        return Acquire(renderer, ResourceKind::Material, MaterialVersion(*material), material,
                       [&material, sRgbTextures](IRenderer &target, std::vector<Handle> &dependencies) -> void *
        {
            // A material with a user shader is, where the shader cannot be drawn, an unlit one (the fallback)
            const ShadingModel shading = material->GetShader() ? ShadingModel::Unlit : material->GetShading();
            // Lit and Pbr are both the standard lit shader (uPbr picks the model)
            IShader *shader = shading != ShadingModel::Unlit ? target.GetStandardLitShader() : target.GetStandardUnlitShader();
            if (!shader)
            {
                return nullptr;
            }
            // A texture the renderer can't create is left out. Each texture is a share of its own entry, held by
            // this material's entry (and so alive as long as the material that samples it).
            const auto acquire = [&](const std::shared_ptr<Texture> &source, const bool colour) -> ITexture *
            {
                if (!source)
                {
                    return nullptr;
                }
                // A colour texture marked sRGB, in linear lighting, is an sRGB texture (decoded when sampled)
                Handle handle = AcquireTexture(target, source, colour && sRgbTextures && source->GetSettings().srgb);
                ITexture *texture = handle.GetTexture();
                if (texture)
                {
                    dependencies.push_back(std::move(handle));
                }
                return texture;
            };
            if (const std::shared_ptr<Shader> &userShader = material->GetShader())
            {
                Handle shaderHandle = AcquireUserShader(target, userShader);
                if (IShader *gpuShader = shaderHandle.GetShader())
                {
                    // Each texture parameter into the slot the cook gave it (0 is the base texture); baseColorTexture takes the material's own
                    // base colour texture unless the .mat sets that parameter. User textures are read as they are (never sRGB-decoded)
                    std::array<ITexture *, Renderer::Common::kUserShaderTextureSlots> slots{};
                    for (const ShaderParam &param : userShader->GetParams())
                    {
                        if (!IsTextureParam(param.type) || param.slot < 0 ||
                            param.slot >= static_cast<int>(slots.size()))
                        {
                            continue;
                        }
                        std::shared_ptr<Texture> source;
                        const auto set = material->GetParams().find(param.name);
                        if (set != material->GetParams().end())
                        {
                            source = set->second.texture;
                        }
                        else if (param.name == "baseColorTexture")
                        {
                            source = material->GetBaseColorTexture();
                        }
                        slots[static_cast<std::size_t>(param.slot)] = acquire(source, false);
                    }
                    if (IMaterial *userMaterial = target.CreateUserMaterial(gpuShader, slots[0]))
                    {
                        for (std::size_t slot = 1; slot < slots.size(); ++slot)
                        {
                            if (slots[slot])
                            {
                                userMaterial->SetTextureSlot(static_cast<unsigned>(slot), slots[slot]);
                            }
                        }
                        // The material's entry holds the shader: released after the material, so the renderer's material goes first
                        dependencies.push_back(std::move(shaderHandle));
                        material->ApplyUniforms(*userMaterial);
                        return userMaterial;
                    }
                    shaderHandle.Release(true); // the shader was made for nothing
                }
                // Fall through: the unlit fallback
            }
            const bool magenta = material->GetShader() &&
                                 RenderSettings::GetUserShaderErrorStyle() == UserShaderErrorStyle::Magenta;
            ITexture *texture = magenta ? nullptr : acquire(material->GetBaseColorTexture(), true);
            IMaterial *created = target.CreateMaterial(shader, texture);
            if (created)
            {
                // Only the lit shader reads them
                if (shading != ShadingModel::Unlit)
                {
                    created->SetAuxTexture(Renderer::Common::AuxTexture::Emissive, acquire(material->GetEmissiveTexture(), true));
                    created->SetAuxTexture(Renderer::Common::AuxTexture::Occlusion, acquire(material->GetOcclusionTexture(), false));
                    // Data, not colour: never sRGB. The metallic-roughness texture is read by the Pbr shading only, so
                    // only a Pbr material uploads it (a shading change makes a new GPU material)
                    created->SetAuxTexture(Renderer::Common::AuxTexture::Normal, acquire(material->GetNormalTexture(), false));
                    created->SetAuxTexture(Renderer::Common::AuxTexture::MetallicRoughness,
                                           material->GetShading() == ShadingModel::Pbr
                                               ? acquire(material->GetMetallicRoughnessTexture(), false)
                                               : nullptr);
                }
                material->ApplyUniforms(*created);
            }
            return created;
        });
    }

    std::size_t GpuCache::GetEntryCount()
    {
        return Entries().size();
    }

    std::size_t GpuCache::GetUserCount(const IRenderer &renderer, const void *source, const ResourceKind kind,
                                       const std::uint64_t version)
    {
        const auto &entries = Entries();
        const auto it = entries.find(Key{&renderer, source, kind, version});
        if (it == entries.end() || !SameOwner(it->second.rendererLifetime, renderer.GetLifetimeToken()))
        {
            return 0;
        }
        return it->second.users;
    }
}
