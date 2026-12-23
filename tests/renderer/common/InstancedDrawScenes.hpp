#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <span>
#include <vector>

#include <math/Vector3.hpp>
#include <renderer/common/IMaterial.hpp>
#include <renderer/common/IMesh.hpp>
#include <renderer/common/IShader.hpp>
#include <renderer/common/RenderCounters.hpp>
#include <renderer/common/RenderState.hpp>
#include <renderer/common/RenderTypes.hpp>
#include <renderer/common/Renderer.hpp>
#include <renderer/common/SceneLighting.hpp>

// IRenderer::DrawMeshInstanced, for every backend that a test can run (software, Vulkan, WebGPU): the frame of one instanced
// draw is the frame of the same copies drawn one at a time, by the backend's own DrawMesh.

namespace InstancedDrawTesting
{
    using namespace Renderer::Common;

    inline constexpr int Size = 64;
    using Pixels = std::vector<std::uint8_t>; // Size x Size RGBA8, row 0 at the bottom

    /// One frame with identity view and projection
    inline Pixels FrameOf(IRenderer &renderer, const std::function<void()> &draws)
    {
        constexpr float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        renderer.BeginFrame();
        renderer.SetViewProjection(identity, identity);
        draws();
        renderer.EndFrame();
        renderer.Present(); // the software renderer's frame is ready once it is presented
        Pixels pixels(static_cast<std::size_t>(Size) * Size * 4);
        renderer.ReadFramebuffer(pixels.data(), Size, Size);
        return pixels;
    }

    /// Pixels with any colour
    inline int Covered(const Pixels &pixels)
    {
        int covered = 0;
        for (std::size_t i = 0; i < pixels.size(); i += 4)
        {
            covered += pixels[i] != 0 || pixels[i + 1] != 0 || pixels[i + 2] != 0 ? 1 : 0;
        }
        return covered;
    }

    /// No channel further apart than `tolerance`: a colour that is multiplied in another order may round the other way
    inline ::testing::AssertionResult Same(const Pixels &a, const Pixels &b, const int tolerance = 1)
    {
        for (std::size_t i = 0; i < a.size(); ++i)
        {
            if (std::abs(static_cast<int>(a[i]) - static_cast<int>(b[i])) > tolerance)
            {
                return ::testing::AssertionFailure()
                       << "pixel (" << i / 4 % Size << ", " << i / 4 / Size << ") channel " << i % 4 << ": "
                       << static_cast<int>(a[i]) << " and " << static_cast<int>(b[i]);
            }
        }
        return ::testing::AssertionSuccess();
    }

    /// Two triangles without any symmetry, so a transposed or mirrored matrix shows; the second is indices 3 to 5
    inline MeshData Shape()
    {
        MeshData data;
        data.vertices = {
            Vertex{{-0.2f, -0.2f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0, 0}, {1.0f, 0.5f, 0.5f, 1.0f}},
            Vertex{{0.2f, -0.2f, 0.0f}, {0.6f, 0.0f, 0.8f}, {1, 0}, {0.5f, 1.0f, 0.5f, 1.0f}},
            Vertex{{-0.2f, 0.1f, 0.0f}, {0.0f, 0.6f, 0.8f}, {0, 1}, {0.5f, 0.5f, 1.0f, 1.0f}},
            Vertex{{0.05f, 0.1f, 0.1f}, {0.0f, 0.0f, 1.0f}, {0, 0}, {1.0f, 1.0f, 1.0f, 1.0f}},
            Vertex{{0.25f, 0.1f, 0.1f}, {0.0f, 0.0f, 1.0f}, {1, 0}, {1.0f, 1.0f, 1.0f, 1.0f}},
            Vertex{{0.25f, 0.35f, 0.1f}, {0.0f, 0.0f, 1.0f}, {1, 1}, {1.0f, 1.0f, 1.0f, 1.0f}},
        };
        data.indices = {0, 1, 2, 3, 4, 5};
        return data;
    }

    /// Turned about z, scaled, moved and coloured; the third is mirrored
    inline std::vector<MeshInstance> Copies()
    {
        struct Copy
        {
            float angle, sx, sy, x, y, z;
            float color[4];
        };
        constexpr std::array<Copy, 4> copies{{{0.0f, 1.0f, 1.0f, -0.6f, -0.6f, 0.0f, {1.0f, 1.0f, 1.0f, 1.0f}},
                                              {0.7f, 1.5f, 0.75f, 0.5f, -0.5f, 0.2f, {1.0f, 0.5f, 0.25f, 1.0f}},
                                              {-1.1f, -1.0f, 1.2f, -0.5f, 0.5f, -0.3f, {0.25f, 1.0f, 0.5f, 1.0f}},
                                              {2.4f, 0.8f, 1.7f, 0.5f, 0.5f, 0.4f, {0.5f, 0.5f, 1.0f, 1.0f}}}};
        std::vector<MeshInstance> instances;
        for (const Copy &copy : copies)
        {
            const float c = std::cos(copy.angle);
            const float s = std::sin(copy.angle);
            MeshInstance instance{{c * copy.sx, -s * copy.sy, 0.0f, copy.x, s * copy.sx, c * copy.sy, 0.0f, copy.y, 0.0f, 0.0f,
                                   1.0f, copy.z},
                                  {}};
            std::ranges::copy(copy.color, instance.color);
            instances.push_back(instance);
        }
        return instances;
    }

    inline void Matrix(const MeshInstance &instance, float (&model)[16])
    {
        std::ranges::copy(instance.model, model);
        model[12] = model[13] = model[14] = 0.0f;
        model[15] = 1.0f;
    }

    /// The copies in one draw, and one at a time with a material each that has the copy's colour
    inline void ExpectSameAsSingleDraws(IRenderer &renderer, IShader *shader, const IndexRange &range, const char *what)
    {
        SCOPED_TRACE(what);
        ASSERT_NE(shader, nullptr);
        IMesh *const mesh = renderer.CreateMesh(Shape());
        ASSERT_NE(mesh, nullptr);
        const std::vector<MeshInstance> copies = Copies();
        SceneLightingData lighting;
        lighting.directionalLights.emplace_back();
        lighting.directionalLights[0].direction = N2Engine::Math::Vector3(-0.3f, -0.4f, -0.8f);
        lighting.directionalLights[0].intensity = 0.7f;
        const auto light = [&] { renderer.UpdateSceneLighting(lighting, N2Engine::Math::Vector3(0.0f, 0.0f, 5.0f)); };
        const auto material = [&](const float *color)
        {
            IMaterial *const made = renderer.CreateMaterial(shader);
            EXPECT_NE(made, nullptr);
            if (made != nullptr)
            {
                made->SetColor("uAlbedo", 1.0f * color[0], 0.8f * color[1], 0.6f * color[2], color[3]);
            }
            return made;
        };
        constexpr float white[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        IMaterial *const shared = material(white);
        std::vector<IMaterial *> own;
        for (const MeshInstance &copy : copies)
        {
            own.push_back(material(copy.color));
        }

        const RenderState state;
        const Pixels single = FrameOf(renderer, [&]
        {
            light();
            for (std::size_t i = 0; i < copies.size(); ++i)
            {
                float model[16];
                Matrix(copies[i], model);
                renderer.DrawMesh(mesh, model, own[i], state, range);
            }
        });
        const RenderCounters one = renderer.GetLastFrameCounters();
        const Pixels together = FrameOf(renderer, [&]
        {
            light();
            renderer.DrawMeshInstanced(mesh, copies, shared, state, range);
        });
        const RenderCounters all = renderer.GetLastFrameCounters();
        EXPECT_GT(Covered(single), 100) << "there is something to compare";
        EXPECT_TRUE(Same(together, single));
        EXPECT_EQ(all.triangles, one.triangles) << "every copy's triangles count";
        EXPECT_EQ(all.vertices, one.vertices);
        EXPECT_LE(all.drawCalls, one.drawCalls);

        // A draw of one mesh after it is not an instance of anything
        const Pixels after = FrameOf(renderer, [&]
        {
            light();
            renderer.DrawMeshInstanced(mesh, std::span(copies).first(1), shared, state, range);
            for (std::size_t i = 1; i < copies.size(); ++i)
            {
                float model[16];
                Matrix(copies[i], model);
                renderer.DrawMesh(mesh, model, own[i], state, range);
            }
        });
        EXPECT_TRUE(Same(after, single));

        for (IMaterial *const made : own)
        {
            renderer.DestroyMaterial(made);
        }
        renderer.DestroyMaterial(shared);
        renderer.DestroyMesh(mesh);
    }

    /// Everything above for the built-in shaders, a range, no copies at all, and more copies than the first buffer holds
    inline void ExpectInstancedDraws(IRenderer &renderer, const bool oneDrawCall)
    {
        constexpr IndexRange whole{0, 6}; // of both meshes: two triangles
        ExpectSameAsSingleDraws(renderer, renderer.GetStandardUnlitShader(), whole, "unlit");
        ExpectSameAsSingleDraws(renderer, renderer.GetStandardLitShader(), whole, "lit");
        ExpectSameAsSingleDraws(renderer, renderer.GetStandardUnlitShader(), IndexRange{0, 3}, "the first triangle");
        ExpectSameAsSingleDraws(renderer, renderer.GetStandardLitShader(), IndexRange{0, 3}, "the first triangle, lit");

        MeshData quad;
        constexpr float side = 2.0f / static_cast<float>(Size);
        quad.vertices = {Vertex{{0, 0, 0}, {0, 0, 1}, {0, 0}, {1, 1, 1, 1}}, Vertex{{side, 0, 0}, {0, 0, 1}, {1, 0}, {1, 1, 1, 1}},
                         Vertex{{side, side, 0}, {0, 0, 1}, {1, 1}, {1, 1, 1, 1}},
                         Vertex{{0, side, 0}, {0, 0, 1}, {0, 1}, {1, 1, 1, 1}}};
        quad.indices = {0, 1, 2, 0, 2, 3};
        IMesh *const mesh = renderer.CreateMesh(quad);
        IMaterial *const material = renderer.CreateMaterial(renderer.GetStandardUnlitShader());
        ASSERT_NE(mesh, nullptr);
        ASSERT_NE(material, nullptr);
        material->SetColor("uAlbedo", 1.0f, 1.0f, 1.0f, 1.0f);

        const Pixels nothing = FrameOf(renderer, [&]
        {
            renderer.DrawMeshInstanced(mesh, {}, material, RenderState{}, whole);
            renderer.DrawMeshInstanced(nullptr, Copies(), material, RenderState{}, whole);
            renderer.DrawMeshInstanced(mesh, Copies(), nullptr, RenderState{}, whole);
            renderer.DrawMeshInstanced(mesh, Copies(), material, RenderState{}, IndexRange{0, 0});
        });
        EXPECT_EQ(Covered(nothing), 0);
        EXPECT_EQ(renderer.GetLastFrameCounters().drawCalls, 0u);

        // A copy a pixel, four deep and the nearest last: 1 MiB, and each pixel shows its own copy
        std::vector<MeshInstance> many;
        for (int layer = 0; layer < 4; ++layer)
        {
            for (int y = 0; y < Size; ++y)
            {
                for (int x = 0; x < Size; ++x)
                {
                    const auto blue = layer == 3 ? 1.0f : 0.0f;
                    many.push_back({{1, 0, 0, static_cast<float>(x) * side - 1.0f, 0, 1, 0, static_cast<float>(y) * side - 1.0f,
                                     0, 0, 1, 0.5f - 0.25f * static_cast<float>(layer)},
                                    {static_cast<float>(x * 4) / 255.0f, static_cast<float>(y * 4) / 255.0f, blue, 1.0f}});
                }
            }
        }
        const Pixels grid = FrameOf(renderer, [&]
        {
            renderer.DrawMeshInstanced(mesh, many, material, RenderState{}, whole);
        });
        const RenderCounters counters = renderer.GetLastFrameCounters();
        EXPECT_EQ(counters.triangles, 2u * many.size());
        EXPECT_EQ(counters.drawCalls, oneDrawCall ? 1u : many.size());
        int wrong = 0;
        for (int y = 0; y < Size; ++y)
        {
            for (int x = 0; x < Size; ++x)
            {
                const std::uint8_t *const pixel = &grid[static_cast<std::size_t>(y * Size + x) * 4];
                wrong += std::abs(pixel[0] - x * 4) > 1 || std::abs(pixel[1] - y * 4) > 1 || pixel[2] != 255 ? 1 : 0;
            }
        }
        EXPECT_EQ(wrong, 0);
        renderer.DestroyMaterial(material);
        renderer.DestroyMesh(mesh);
    }
}
