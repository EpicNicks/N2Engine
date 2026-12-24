#pragma once

// A renderer that keeps CPU-side resources and records every draw, for tests of what a renderable asks of it. No window or
// GPU is involved.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <span>
#include <vector>

#include <math/Vector3.hpp>
#include <renderer/common/RenderState.hpp>
#include <renderer/common/Renderer.hpp>
#include <renderer/software/SWMaterial.hpp>
#include <renderer/software/SWMesh.hpp>
#include <renderer/software/SWShader.hpp>
#include <renderer/software/SWTexture.hpp>

namespace RenderTests
{
    using namespace N2Engine;
    using Renderer::Common::IMaterial;
    using Renderer::Common::IMesh;
    using Renderer::Common::IShader;
    using Renderer::Common::ITexture;
    using Renderer::Common::MeshData;
    using Renderer::Common::RenderState;

    struct RecordedDraw
    {
        IMesh *mesh = nullptr;
        std::array<float, 16> model{};
        IMaterial *material = nullptr;
        RenderState state;
        std::size_t vertexCount = 0;
        std::vector<Renderer::Common::Vertex> vertices; // the mesh's contents when it was drawn
        std::vector<Renderer::Common::MeshInstance> instances; // of a DrawMeshInstanced, which leaves `model` zeros
        Renderer::Common::IndexRange range;                    // of a DrawMeshInstanced
    };

    class RecordingRenderer final : public Renderer::Common::IRenderer
    {
    public:
        bool supportsUpdateMesh = true;
        bool hasUnlitShader = true;

        std::vector<RecordedDraw> draws;
        int createMeshCalls = 0;
        int updateMeshCalls = 0;
        int destroyMeshCalls = 0;
        int createMaterialCalls = 0;
        int destroyMaterialCalls = 0;

        std::vector<std::unique_ptr<Renderer::Software::SWMesh>> meshes;
        std::vector<std::unique_ptr<Renderer::Software::SWMaterial>> materials;
        Renderer::Software::SWShader unlitShader{Renderer::Software::SWShaderType::Unlit};

        IMesh *CreateMesh(const MeshData &meshData) override
        {
            ++createMeshCalls;
            auto mesh = std::make_unique<Renderer::Software::SWMesh>();
            mesh->vertices = meshData.vertices;
            mesh->indices = meshData.indices;
            meshes.push_back(std::move(mesh));
            return meshes.back().get();
        }

        bool UpdateMesh(IMesh *mesh, const MeshData &meshData) override
        {
            if (!supportsUpdateMesh)
            {
                return false;
            }
            ++updateMeshCalls;
            auto *sw = Find(meshes, mesh);
            if (!sw || meshData.vertices.empty())
            {
                return false;
            }
            sw->vertices = meshData.vertices;
            sw->indices = meshData.indices;
            return true;
        }

        void DestroyMesh(IMesh *mesh) override
        {
            ++destroyMeshCalls;
            std::erase_if(meshes, [mesh](const auto &p) { return p.get() == mesh; });
        }

        ITexture *CreateTexture(const uint8_t *, uint32_t, uint32_t, uint32_t) override { return nullptr; }
        void DestroyTexture(ITexture *) override {}

        IMaterial *CreateMaterial(IShader *shader) override { return CreateMaterial(shader, nullptr); }

        IMaterial *CreateMaterial(IShader *shader, ITexture *texture) override
        {
            ++createMaterialCalls;
            materials.push_back(std::make_unique<Renderer::Software::SWMaterial>(shader, texture));
            return materials.back().get();
        }

        void DestroyMaterial(IMaterial *material) override
        {
            ++destroyMaterialCalls;
            std::erase_if(materials, [material](const auto &p) { return p.get() == material; });
        }

        using IRenderer::DrawMesh;
        void DrawMesh(IMesh *mesh, const float *modelMatrix, IMaterial *material, const RenderState &state) override
        {
            RecordedDraw draw;
            draw.mesh = mesh;
            std::copy_n(modelMatrix, 16, draw.model.begin());
            draw.material = material;
            draw.state = state;
            if (const auto *sw = Find(meshes, mesh))
            {
                draw.vertexCount = sw->vertices.size();
                draw.vertices = sw->vertices;
            }
            draws.push_back(std::move(draw));
        }

        void DrawMeshInstanced(IMesh *mesh, const std::span<const Renderer::Common::MeshInstance> instances,
                               IMaterial *material, const RenderState &state,
                               const Renderer::Common::IndexRange &range) override
        {
            RecordedDraw draw;
            draw.mesh = mesh;
            draw.material = material;
            draw.state = state;
            draw.instances.assign(instances.begin(), instances.end());
            draw.range = range;
            draws.push_back(std::move(draw));
        }

        void DrawObjects(const std::vector<Renderer::Common::RenderObject> &) override {}
        bool Initialize(const Renderer::Common::Surface &, uint32_t, uint32_t) override { return true; }
        void Shutdown() override {}
        void Resize(uint32_t, uint32_t) override {}
        void Clear(float, float, float, float) override {}
        void BeginFrame() override {}
        void EndFrame() override {}
        void Present() override {}
        IShader *CreateShaderProgram(const char *, const char *) override { return nullptr; }
        void UseShaderProgram(IShader *) override {}
        bool DestroyShaderProgram(IShader *) override { return false; }
        bool IsValidShader(IShader *) const override { return false; }
        void SetViewProjection(const float *, const float *) override {}
        void UpdateSceneLighting(const Renderer::Common::SceneLightingData &, const Math::Vector3 &) override {}
        void OnResize(int, int) override {}
        [[nodiscard]] IShader *GetStandardUnlitShader() const override
        {
            return hasUnlitShader ? const_cast<Renderer::Software::SWShader *>(&unlitShader) : nullptr;
        }
        [[nodiscard]] IShader *GetStandardLitShader() const override { return nullptr; }
        void ReadFramebuffer(std::uint8_t *, int, int) const override {}
        void SetWireframe(bool) override {}
        [[nodiscard]] const char *GetRendererName() const override { return "Recording"; }

    private:
        template <typename Owned, typename Base>
        static Owned *Find(const std::vector<std::unique_ptr<Owned>> &owned, Base *object)
        {
            const auto it = std::ranges::find_if(owned, [object](const auto &p) { return p.get() == object; });
            return it == owned.end() ? nullptr : it->get();
        }
    };
}
