#include <cstdint>
#include <iostream>
#include <algorithm>
#include <cmath>
#include <cstring>

#include <math/Matrix.hpp>

#include "renderer/opengl/OpenGLRenderer.hpp"
#include "renderer/common/UserShader.hpp"
#include "renderer/common/UserShaderGl.hpp"
#include "renderer/opengl/OpenGLShader.hpp"
#include "renderer/opengl/OpenGLMesh.hpp"

using namespace Renderer::OpenGL;

OpenGLRenderer::OpenGLRenderer()
    : m_window(), m_width(0), m_height(0), m_standardUnlitShader(nullptr), m_standardLitShader(nullptr),
      m_viewMatrix{}, m_projectionMatrix{}, m_currentShader(0), m_wireframeEnabled(false), m_clearColor{}
{
    // Initialize matrices to identity
    memset(m_viewMatrix, 0, sizeof(m_viewMatrix));
    memset(m_projectionMatrix, 0, sizeof(m_projectionMatrix));

    // Set diagonal to 1 for identity matrices
    for (int i = 0; i < 4; ++i)
    {
        m_viewMatrix[i * 4 + i] = 1.0f;
        m_projectionMatrix[i * 4 + i] = 1.0f;
    }
}

OpenGLRenderer::~OpenGLRenderer()
{
    OpenGLRenderer::Shutdown();
}

void OpenGLRenderer::Clear(const float r, const float g, const float b, const float a)
{
    m_clearColor[0] = r;
    m_clearColor[1] = g;
    m_clearColor[2] = b;
    m_clearColor[3] = a;
}

namespace
{
    /// Whether `framebuffer` (0: the window's back buffer) stores sRGB-encoded colour, as the driver says. Asked
    /// once per target, not per frame. A target that can't answer (an error) counts as linear, and then the lit
    /// shader encodes its own output.
    bool TargetIsSrgb(const GLuint framebuffer)
    {
        for (int i = 0; i < 16 && glGetError() != GL_NO_ERROR; ++i)
        {
            // errors left by earlier calls are not this query's
        }
        GLint previous = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previous);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
        GLint encoding = GL_LINEAR;
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, framebuffer != 0 ? GL_COLOR_ATTACHMENT0 : GL_BACK_LEFT,
                                              GL_FRAMEBUFFER_ATTACHMENT_COLOR_ENCODING, &encoding);
        const bool answered = glGetError() == GL_NO_ERROR;
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previous));
        return answered && encoding == GL_SRGB;
    }
}

bool OpenGLRenderer::Initialize(const Common::Surface &surface, const uint32_t width, const uint32_t height)
{
    m_window = surface;
    m_width = width;
    m_height = height;

    // The window's context, current on this thread (the platform's operation: GLFW on the desktop, EGL on Android)
    if (!m_window.makeContextCurrent)
    {
        std::cerr << "The OpenGL renderer needs a window with an OpenGL context" << std::endl;
        return false;
    }
    m_window.makeContextCurrent();

    if (!gladLoadGL())
    {
        std::cerr << "Failed to initialize GLAD" << std::endl;
        return false;
    }

    std::cout << "OpenGL Version: " << glGetString(GL_VERSION) << std::endl;
    std::cout << "OpenGL Vendor: " << glGetString(GL_VENDOR) << std::endl;
    std::cout << "OpenGL Renderer: " << glGetString(GL_RENDERER) << std::endl;
    if (const GLubyte *const gpu = glGetString(GL_RENDERER))
    {
        m_gpuName = reinterpret_cast<const char *>(gpu);
    }

    // Set viewport
    glViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));

    // Enable depth testing
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);

    // Enable blending for transparency
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    CreateStandardShaders();
    if (const auto lit = m_shaderPrograms.find(m_standardLitShader); lit != m_shaderPrograms.end())
    {
        m_litShaderImpl = lit->second.get();
    }
    m_windowIsSrgb = TargetIsSrgb(0);

    return true;
}

void OpenGLRenderer::Shutdown()
{
    EndLifetime(); // everything below is freed, so holders must not use their handles again
    m_gpuTimer.Stop();
    DestroyOffscreenTarget();
    DestroyPostResources();
    if (m_instanceBuffer != 0)
    {
        glDeleteBuffers(1, &m_instanceBuffer);
        m_instanceBuffer = 0;
    }
    m_materials.clear(); // Destroy materials first
    m_meshes.clear(); // Then meshes
    m_textures.clear();
    m_shaderPrograms.clear();
    m_userShaders.clear();
    m_userTextureDefaults = {}; // freed with m_textures above
    // They were in m_shaderPrograms; don't leave them dangling
    m_standardUnlitShader = nullptr;
    m_standardLitShader = nullptr;
    m_standardTextShader = nullptr;
    m_litShaderImpl = nullptr;
}

void OpenGLRenderer::Resize(const uint32_t width, const uint32_t height)
{
    m_width = width;
    m_height = height;
    glViewport(0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height));
}

Renderer::Common::IShader* OpenGLRenderer::CreateShaderProgram(const char *vertexSource, const char *fragmentSource)
{
    auto shader = std::make_shared<OpenGLShader>();

    if (!shader->LoadFromStrings(vertexSource, fragmentSource))
    {
        std::cerr << "Failed to create shader program" << std::endl;
        return nullptr;
    }

    Common::IShader *ptr = shader.get();
    m_shaderPrograms[ptr] = shader;
    return ptr;
}

void OpenGLRenderer::UseShaderProgram(Common::IShader *shader)
{
    if (!shader)
    {
        return;
    }

    auto *openglShader = dynamic_cast<OpenGLShader*>(shader);
    if (!openglShader)
    {
        std::cerr << "Error: Non-OpenGL shader with OpenGLRenderer." << std::endl;
        return;
    }

    GLuint shaderId = openglShader->GetId();
    if (m_currentShader != shaderId)
    {
        openglShader->Bind();
        m_currentShader = shaderId;
    }
}

bool OpenGLRenderer::DestroyShaderProgram(Common::IShader *shader)
{
    if (!shader)
    {
        return false;
    }
    // The standard shaders are shared by every renderable and live as long as the renderer; Shutdown frees them
    if (shader == m_standardUnlitShader || shader == m_standardLitShader || shader == m_standardTextShader)
    {
        return true;
    }

    if (auto it = m_shaderPrograms.find(shader); it != m_shaderPrograms.end())
    {
        if (it->second->GetId() == m_currentShader)
        {
            m_currentShader = 0;
        }
        // A user shader's materials draw nothing from now on (DrawIndices looks the shader up here)
        m_userShaders.erase(shader);
        m_shaderPrograms.erase(it);
        return true;
    }
    return false;
}

bool OpenGLRenderer::IsValidShader(Common::IShader *shader) const
{
    if (!shader)
    {
        return false;
    }

    auto it = m_shaderPrograms.find(shader);
    return it != m_shaderPrograms.end() && it->second->IsValid();
}

void OpenGLRenderer::BeginFrame()
{
    ResetRenderCounters();
    m_gpuTimer.BeginFrame(Common::GpuPass::Opaque); // the clear is its first work
    // The frame's target: the offscreen one while SetRenderTargetSize is in effect, else the window. The
    // viewport is set every frame, as the two can differ in size.
    if (m_offscreenFramebuffer != 0)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, m_offscreenFramebuffer);
        glViewport(0, 0, static_cast<GLsizei>(m_offscreenWidth), static_cast<GLsizei>(m_offscreenHeight));
    }
    else
    {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glViewport(0, 0, static_cast<GLsizei>(m_width), static_cast<GLsizei>(m_height));
    }

    // glClear only clears depth where depth writes are enabled, and the last draw of the previous frame
    // may have turned them off (a Transparent-queue draw)
    glDepthMask(GL_TRUE);
    // The clear and every pass but the lit shader's write colours as they are (see DrawIndices)
    glDisable(GL_FRAMEBUFFER_SRGB);
    m_framebufferSrgbOn = false;
    m_framebufferIsSrgb = m_offscreenFramebuffer != 0 ? m_offscreenIsSrgb : m_windowIsSrgb;
    glClearColor(m_clearColor[0], m_clearColor[1], m_clearColor[2], m_clearColor[3]);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Start every frame from the default state, set in full: GL state may have been changed since the
    // last draw by code that doesn't go through DrawMesh
    m_appliedStateValid = false;
    ApplyRenderState(Common::RenderState{});

    // Set wireframe mode
    if (m_wireframeEnabled)
    {
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    }
    else
    {
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }
}

void OpenGLRenderer::EndFrame()
{
    PublishRenderCounters();
    m_gpuTimer.EndFrame();
    // Whatever the last draw left on, readback and Present must not run with the sRGB encode enabled
    if (m_framebufferSrgbOn)
    {
        glDisable(GL_FRAMEBUFFER_SRGB);
        m_framebufferSrgbOn = false;
    }
}

bool OpenGLRenderer::SetVSync(const bool enabled)
{
    if (!m_window.setSwapInterval)
    {
        return false;
    }
    m_window.setSwapInterval(enabled ? 1 : 0);
    return true;
}

void OpenGLRenderer::Present()
{
    if (m_window.swapBuffers)
    {
        m_window.swapBuffers();
    }
}

Renderer::Common::IMesh* OpenGLRenderer::CreateMesh(const Common::MeshData &meshData)
{
    auto mesh = std::make_unique<OpenGLMesh>();

    if (!mesh->Initialize(meshData))
    {
        std::cerr << "Failed to create mesh" << std::endl;
        return nullptr;
    }

    auto [iter, inserted] = m_meshes.try_emplace(mesh.get(), std::move(mesh));
    return iter->first;
}

void OpenGLRenderer::DestroyMesh(Common::IMesh *mesh)
{
    if (!mesh)
        return;

    m_meshes.erase(mesh);
}

bool OpenGLRenderer::UpdateMesh(Common::IMesh *mesh, const Common::MeshData &meshData)
{
    if (!mesh)
    {
        return false;
    }

    const auto it = m_meshes.find(mesh);
    if (it == m_meshes.end())
    {
        return false;
    }
    return it->second->Update(meshData);
}

Renderer::Common::ITexture* OpenGLRenderer::CreateTexture(const uint8_t *data, const uint32_t width,
                                                          const uint32_t height,
                                                          const uint32_t channels)
{
    return CreateTexture(data, width, height, channels, Common::TextureOptions::Default());
}

Renderer::Common::ITexture* OpenGLRenderer::CreateTexture(const uint8_t *data, const uint32_t width,
                                                          const uint32_t height, const uint32_t channels,
                                                          const Common::TextureOptions &options)
{
    auto texture = std::make_unique<OpenGLTexture>();

    if (!texture->Initialize(data, width, height, channels, options))
    {
        std::cerr << "Failed to create texture" << std::endl;
        return nullptr;
    }

    auto [iter, inserted] = m_textures.try_emplace(texture.get(), std::move(texture));
    return iter->first;
}

void OpenGLRenderer::DestroyTexture(Common::ITexture *texture)
{
    if (!texture)
    {
        return;
    }
    std::erase(m_renderTextures, texture);
    m_textures.erase(texture);
}

Renderer::Common::IShader* OpenGLRenderer::CreateUserShader(const Common::UserShaderBlob &blob)
{
    const std::string label = blob.sourcePath.empty() ? blob.name : blob.sourcePath;
    // Everything a hostile blob can get wrong is checked before the driver sees a byte of it
    if (const std::string problem = Common::ValidateUserShaderBlob(blob, Common::UserShaderTarget::OpenGl); !problem.empty())
    {
        std::cerr << "CreateUserShader: '" << label << "' rejected: " << problem << std::endl;
        return nullptr;
    }
    if (m_userShaders.size() >= Common::kMaxUserShaders)
    {
        std::cerr << "CreateUserShader: '" << label << "' refused: " << Common::kMaxUserShaders
                  << " user shaders are already loaded" << std::endl;
        return nullptr;
    }
    std::shared_ptr<const Gpu::MaterialLayout> layout = Gpu::MaterialLayout::FromUserShader(blob);
    if (!layout)
    {
        return nullptr; // unreachable after the validation above
    }

    // The driver compiles the text; its log (printed by OpenGLShader) cites the author's lines through the #line directive the cook
    // wrote (source string number 1)
    auto shader = std::make_shared<OpenGLShader>();
    shader->SetQuiet(true);
    if (!shader->LoadFromStrings(blob.vertexGlsl.empty() ? std::string(Common::UserGl::VertexSource()) : blob.vertexGlsl, blob.fragmentGlsl))
    {
        std::cerr << "CreateUserShader: '" << label << "': the driver could not build the program (see the log above; lines are the "
                  << "author's, source string 1)" << std::endl;
        return nullptr;
    }
    EnsureUserTextureDefaults();

    Common::IShader *ptr = shader.get();
    m_shaderPrograms[ptr] = shader;
    m_userShaders[ptr] = UserShaderInfo{std::move(layout), blob.usesLighting, label};
    if (blob.usesLighting)
    {
        // The lighting set before this shader existed
        ApplyLightingToUserShaders();
    }
    return ptr;
}

Renderer::Common::IMaterial* OpenGLRenderer::CreateUserMaterial(Common::IShader *shader, Common::ITexture *texture)
{
    if (!shader)
    {
        return nullptr;
    }
    const auto info = m_userShaders.find(shader);
    const auto program = m_shaderPrograms.find(shader);
    if (info == m_userShaders.end() || program == m_shaderPrograms.end())
    {
        std::cerr << "CreateUserMaterial: the shader is not a live user shader of this renderer; returning null" << std::endl;
        return nullptr;
    }
    auto material = std::make_unique<OpenGLMaterial>(program->second, texture, info->second.layout);
    auto [iter, inserted] = m_materials.try_emplace(material.get(), std::move(material));
    return iter->first;
}

void OpenGLRenderer::EnsureUserTextureDefaults()
{
    if (m_userTextureDefaults[0] != nullptr)
    {
        return;
    }
    // What an unset texture slot reads: white, black, the flat tangent-space normal and transparent black (UserTextureDefault)
    const std::uint8_t pixels[4][4] = {{255, 255, 255, 255}, {0, 0, 0, 255}, {128, 128, 255, 255}, {0, 0, 0, 0}};
    Common::TextureOptions options;
    options.filter = Common::TextureFilter::Nearest;
    options.wrap = Common::TextureWrap::ClampToEdge;
    options.mipmaps = false;
    for (std::size_t i = 0; i < m_userTextureDefaults.size(); ++i)
    {
        m_userTextureDefaults[i] = static_cast<OpenGLTexture *>(CreateTexture(pixels[i], 1, 1, 4, options));
    }
}

Renderer::Common::IMaterial* OpenGLRenderer::CreateMaterial(Common::IShader* shader)
{
    return OpenGLRenderer::CreateMaterial(shader, nullptr);
}

Renderer::Common::IMaterial* OpenGLRenderer::CreateMaterial(Common::IShader *shader, Common::ITexture *texture)
{
    if (!shader)
    {
        std::cerr << "Null shader provided to CreateMaterial." << std::endl;
        return nullptr;
    }

    if (const auto *openglShader = dynamic_cast<OpenGLShader*>(shader); !openglShader)
    {
        std::cerr << "Error: Non-OpenGL shader in CreateMaterial." << std::endl;
        return nullptr;
    }

    // Ensure shader is managed by this renderer
    const auto shaderIt = m_shaderPrograms.find(shader);
    if (shaderIt == m_shaderPrograms.end())
    {
        std::cerr << "Shader not managed by this renderer." << std::endl;
        return nullptr;
    }

    auto material = std::make_unique<OpenGLMaterial>(shaderIt->second, texture);

    if (shader == m_standardLitShader)
    {
        // lit shader defaults
        material->SetFloat("uMetallic", 0.0f);
        material->SetFloat("uSmoothness", 0.5f);
        material->SetInt("uHasTexture", texture != nullptr ? 1 : 0);
        // Set on every material: a uniform keeps the last value any material gave the shared program
        material->SetFloat("uAlphaCutoff", 0.0f);
        // Likewise the extras: plain Blinn-Phong with no emissive, occlusion, normal or metallic-roughness input
        material->SetVec3("uEmissive", 0.0f, 0.0f, 0.0f);
        material->SetInt("uHasEmissiveTexture", 0);
        material->SetInt("uHasOcclusionTexture", 0);
        material->SetFloat("uOcclusionStrength", 1.0f);
        material->SetInt("uHasNormalTexture", 0);
        material->SetFloat("uNormalScale", 1.0f);
        material->SetInt("uPbr", 0);
        material->SetInt("uHasMetallicRoughnessTexture", 0);
    }
    else if (shader == m_standardUnlitShader)
    {
        material->SetInt("uHasTexture", texture != nullptr ? 1 : 0);
        material->SetFloat("uAlphaCutoff", 0.0f);
        // No colour effects (Common::ColorEffects). A GL uniform starts at 0, which for uSaturation would be grey
        material->SetFloat("uSaturation", 1.0f);
        material->SetVec4("uFlash", 0.0f, 0.0f, 0.0f, 0.0f);
    }
    else if (shader == m_standardTextShader)
    {
        // No effects: a uniform keeps the last value any material gave the shared program
        material->SetFloat("uOutline", 0.0f);
        material->SetVec4("uOutlineColor", 0.0f, 0.0f, 0.0f, 0.0f);
        material->SetFloat("uSoftness", 0.0f);
        material->SetVec4("uShadowColor", 0.0f, 0.0f, 0.0f, 0.0f);
        material->SetVec2("uShadowOffset", 0.0f, 0.0f);
        material->SetFloat("uShadowSoftness", 0.0f);
    }

    auto [iter, inserted] = m_materials.try_emplace(material.get(), std::move(material));
    return iter->first;
}

void OpenGLRenderer::DestroyMaterial(Common::IMaterial *material)
{
    if (!material)
    {
        return;
    }

    m_materials.erase(material);
}

void OpenGLRenderer::SetViewProjection(const float *view, const float *projection)
{
    if (view)
    {
        memcpy(m_viewMatrix, view, sizeof(m_viewMatrix));
    }
    if (projection)
    {
        memcpy(m_projectionMatrix, projection, sizeof(m_projectionMatrix));
    }
}

namespace
{
    /// Sets the lighting uniforms of the BOUND user program `shader` by `names` (UserGl::kUserLightingNames). The built-in lit shader's
    /// are set by UpdateSceneLighting below, in the form the parity test reads (VulkanShaderParityTests). `encodeOutput` is the value of the encode flag
    void SetLightingUniforms(Renderer::OpenGL::OpenGLShader &shader, const Renderer::Common::SceneLightingData &lighting,
                             const N2Engine::Math::Vector3 &cameraPosition,
                             const Renderer::Common::UserGl::LightingNames &names, const int encodeOutput)
    {
        using Renderer::Common::UserGl::LightMember;
        using Renderer::Common::SceneLightingData;
        shader.SetInt(names.encodeOutput, encodeOutput);

        // Set ambient
        shader.SetVec3(names.ambient, lighting.ambientColor.x, lighting.ambientColor.y, lighting.ambientColor.z);

        // Set camera position directly from parameter
        shader.SetVec3(names.cameraPos, cameraPosition.x, cameraPosition.y, cameraPosition.z);

        // Set directional lights
        const int numDirLights = std::min<int>(static_cast<int>(lighting.directionalLights.size()),
                                               SceneLightingData::MAX_DIRECTIONAL_LIGHTS);
        shader.SetInt(names.numDirectional, numDirLights);
        for (int i = 0; i < numDirLights; ++i)
        {
            const auto &light = lighting.directionalLights[i];
            shader.SetVec3(LightMember(names.directionalArray, i, "direction"), light.direction.x, light.direction.y,
                           light.direction.z);
            shader.SetVec3(LightMember(names.directionalArray, i, "color"), light.color.x, light.color.y, light.color.z);
            shader.SetFloat(LightMember(names.directionalArray, i, "intensity"), light.intensity);
        }

        // Set point lights
        const int numPointLights =
            std::min<int>(static_cast<int>(lighting.pointLights.size()), SceneLightingData::MAX_POINT_LIGHTS);
        shader.SetInt(names.numPoint, numPointLights);
        for (int i = 0; i < numPointLights; ++i)
        {
            const auto &light = lighting.pointLights[i];
            shader.SetVec3(LightMember(names.pointArray, i, "position"), light.position.x, light.position.y, light.position.z);
            shader.SetVec3(LightMember(names.pointArray, i, "color"), light.color.x, light.color.y, light.color.z);
            shader.SetFloat(LightMember(names.pointArray, i, "intensity"), light.intensity);
            shader.SetFloat(LightMember(names.pointArray, i, "range"), light.range);
            shader.SetFloat(LightMember(names.pointArray, i, "attenuation"), light.attenuation);
        }

        // Set spot lights
        // At most MAX_SPOT_LIGHTS of the list, as the software renderer takes them; one without an axis (a zero
        // direction) lights nothing and is left out, since normalising it would give NaN
        const int spotCandidates =
            std::min<int>(static_cast<int>(lighting.spotLights.size()), SceneLightingData::MAX_SPOT_LIGHTS);
        int numSpotLights = 0;
        for (int candidate = 0; candidate < spotCandidates; ++candidate)
        {
            const auto &light = lighting.spotLights[candidate];
            const float length = std::sqrt(light.direction.x * light.direction.x + light.direction.y * light.direction.y +
                                           light.direction.z * light.direction.z);
            if (!(length > 1e-6f))
            {
                continue;
            }
            const int i = numSpotLights++;
            shader.SetVec3(LightMember(names.spotArray, i, "position"), light.position.x, light.position.y, light.position.z);
            shader.SetVec3(LightMember(names.spotArray, i, "direction"), light.direction.x / length,
                           light.direction.y / length, light.direction.z / length);
            shader.SetVec3(LightMember(names.spotArray, i, "color"), light.color.x, light.color.y, light.color.z);
            shader.SetFloat(LightMember(names.spotArray, i, "intensity"), light.intensity);
            shader.SetFloat(LightMember(names.spotArray, i, "range"), light.range);
            shader.SetFloat(LightMember(names.spotArray, i, "cosInner"), std::cos(light.innerConeAngle));
            shader.SetFloat(LightMember(names.spotArray, i, "cosOuter"), std::cos(light.outerConeAngle));
        }
        shader.SetInt(names.numSpot, numSpotLights);
    }
}

void OpenGLRenderer::ApplyLightingToUserShaders()
{
    for (const auto &[ptr, info] : m_userShaders)
    {
        if (!info.usesLighting)
        {
            continue;
        }
        if (const auto it = m_shaderPrograms.find(ptr); it != m_shaderPrograms.end())
        {
            it->second->Bind();
            SetLightingUniforms(*it->second, m_currentLighting, m_cameraPosition, Common::UserGl::kUserLightingNames,
                                m_currentLighting.colorSpace == Common::ColorSpace::Linear ? 1 : 0);
        }
    }
}

void OpenGLRenderer::UpdateSceneLighting(
    const Common::SceneLightingData &lighting,
    const N2Engine::Math::Vector3 &cameraPosition)
{
    m_currentLighting = lighting;
    m_cameraPosition = cameraPosition;

    // The user shaders that ask for the lighting ("uses": ["lighting"]) get the same data under the contract's names. Nothing
    // encodes their output but themselves (the framebuffer's sRGB encode is on for the lit shader only), so their flag is 1
    // whenever linear lighting is on, as in the lighting block of the Vulkan and WebGPU backends
    ApplyLightingToUserShaders();

    // Update lit shader with lighting data
    if (!m_standardLitShader)
        return;

    auto shaderIt = m_shaderPrograms.find(m_standardLitShader);
    if (shaderIt == m_shaderPrograms.end())
        return;

    auto *shader = static_cast<OpenGLShader*>(shaderIt->second.get());
    shader->Bind();

    // Linear lighting: the lit result is encoded by the framebuffer (GL_FRAMEBUFFER_SRGB, set per draw), or by
    // the shader when the target isn't sRGB. Gamma lighting writes it as it is.
    shader->SetInt("uEncodeOutput",
                   lighting.colorSpace == Common::ColorSpace::Linear &&
                           (!m_framebufferIsSrgb || lighting.forceShaderEncode) ? 1 : 0);

    // Set ambient
    shader->SetVec3("uAmbientLight",
                    lighting.ambientColor.x,
                    lighting.ambientColor.y,
                    lighting.ambientColor.z);

    // Set camera position directly from parameter
    shader->SetVec3("uCameraPos",
                    cameraPosition.x,
                    cameraPosition.y,
                    cameraPosition.z);

    // Set directional lights
    const int numDirLights = std::min<int>(static_cast<int>(lighting.directionalLights.size()),
                                           Common::SceneLightingData::MAX_DIRECTIONAL_LIGHTS);
    shader->SetInt("uNumDirectionalLights", numDirLights);

    for (int i = 0; i < numDirLights; ++i)
    {
        const auto &light = lighting.directionalLights[i];
        std::string base = "uDirectionalLights[" + std::to_string(i) + "]";

        shader->SetVec3(base + ".direction",
                        light.direction.x, light.direction.y, light.direction.z);
        shader->SetVec3(base + ".color",
                        light.color.x, light.color.y, light.color.z);
        shader->SetFloat(base + ".intensity", light.intensity);
    }

    // Set point lights
    const int numPointLights = std::min<int>(static_cast<int>(lighting.pointLights.size()),
                                             Common::SceneLightingData::MAX_POINT_LIGHTS);
    shader->SetInt("uNumPointLights", numPointLights);

    for (int i = 0; i < numPointLights; ++i)
    {
        const auto &light = lighting.pointLights[i];
        std::string base = "uPointLights[" + std::to_string(i) + "]";

        shader->SetVec3(base + ".position",
                        light.position.x, light.position.y, light.position.z);
        shader->SetVec3(base + ".color",
                        light.color.x, light.color.y, light.color.z);
        shader->SetFloat(base + ".intensity", light.intensity);
        shader->SetFloat(base + ".range", light.range);
        shader->SetFloat(base + ".attenuation", light.attenuation);
    }

    // Set spot lights
    // At most MAX_SPOT_LIGHTS of the list, as the software renderer takes them; one without an axis (a zero
    // direction) lights nothing and is left out, since normalising it would give NaN
    const int spotCandidates = std::min<int>(static_cast<int>(lighting.spotLights.size()),
                                             Common::SceneLightingData::MAX_SPOT_LIGHTS);
    int numSpotLights = 0;
    for (int candidate = 0; candidate < spotCandidates; ++candidate)
    {
        const auto &light = lighting.spotLights[candidate];
        const float length = std::sqrt(light.direction.x * light.direction.x + light.direction.y * light.direction.y +
                                       light.direction.z * light.direction.z);
        if (!(length > 1e-6f))
        {
            continue;
        }
        const int i = numSpotLights++;
        std::string base = "uSpotLights[" + std::to_string(i) + "]";

        shader->SetVec3(base + ".position",
                        light.position.x, light.position.y, light.position.z);
        shader->SetVec3(base + ".direction",
                        light.direction.x / length, light.direction.y / length, light.direction.z / length);
        shader->SetVec3(base + ".color",
                        light.color.x, light.color.y, light.color.z);
        shader->SetFloat(base + ".intensity", light.intensity);
        shader->SetFloat(base + ".range", light.range);
        shader->SetFloat(base + ".cosInner", std::cos(light.innerConeAngle));
        shader->SetFloat(base + ".cosOuter", std::cos(light.outerConeAngle));
    }
    shader->SetInt("uNumSpotLights", numSpotLights);
}


void OpenGLRenderer::ApplyRenderState(const Common::RenderState &state)
{
    // Only what differs from the last draw is sent to GL
    const bool all = !m_appliedStateValid;

    if (all || state.depthTest != m_appliedState.depthTest)
    {
        if (state.depthTest)
        {
            glEnable(GL_DEPTH_TEST);
        }
        else
        {
            glDisable(GL_DEPTH_TEST);
        }
    }
    if (all || state.depthWrite != m_appliedState.depthWrite)
    {
        glDepthMask(state.depthWrite ? GL_TRUE : GL_FALSE);
    }
    if (all || state.cull != m_appliedState.cull)
    {
        if (state.cull == Common::CullMode::None)
        {
            glDisable(GL_CULL_FACE);
        }
        else
        {
            glEnable(GL_CULL_FACE);
            glCullFace(state.cull == Common::CullMode::Front ? GL_FRONT : GL_BACK);
        }
    }
    if (all || state.blend != m_appliedState.blend || state.additive != m_appliedState.additive ||
        state.variant != m_appliedState.variant)
    {
        if (state.blend)
        {
            glEnable(GL_BLEND);
            const Common::BlendFunc func = Common::BlendFuncFor(state.additive, state.variant);
            const auto factor = [](const Common::BlendFactor f) -> GLenum {
                switch (f)
                {
                case Common::BlendFactor::Zero:
                    return GL_ZERO;
                case Common::BlendFactor::One:
                    return GL_ONE;
                case Common::BlendFactor::SrcAlpha:
                    return GL_SRC_ALPHA;
                case Common::BlendFactor::OneMinusSrcAlpha:
                    return GL_ONE_MINUS_SRC_ALPHA;
                case Common::BlendFactor::DstColor:
                    return GL_DST_COLOR;
                }
                return GL_ONE;
            };
            glBlendFuncSeparate(factor(func.srcColor), factor(func.dstColor), factor(func.srcAlpha), factor(func.dstAlpha));
        }
        else
        {
            glDisable(GL_BLEND);
        }
    }

    m_appliedState = state;
    m_appliedStateValid = true;
}

void OpenGLRenderer::DrawMesh(Common::IMesh *mesh, const float *modelMatrix, Common::IMaterial *material,
                              const Common::RenderState &state)
{
    if (!mesh)
    {
        return;
    }
    DrawIndices(mesh, modelMatrix, material, state, 0, mesh->GetIndexCount());
}

void OpenGLRenderer::DrawMesh(Common::IMesh *mesh, const float *modelMatrix, Common::IMaterial *material,
                              const Common::RenderState &state, const Common::IndexRange &range)
{
    if (!mesh || range.count == 0)
    {
        return;
    }
    // Only a range inside the index buffer is drawn
    const std::uint64_t end = static_cast<std::uint64_t>(range.first) + range.count;
    if (end > mesh->GetIndexCount())
    {
        return;
    }
    DrawIndices(mesh, modelMatrix, material, state, range.first, range.count);
}

void OpenGLRenderer::DrawMeshInstanced(Common::IMesh *mesh, const std::span<const Common::MeshInstance> instances,
                                       Common::IMaterial *material, const Common::RenderState &state,
                                       const Common::IndexRange &range)
{
    const auto *glMaterial = dynamic_cast<OpenGLMaterial *>(material);
    if (!mesh || !glMaterial || !glMaterial->GetShader() || instances.empty() || range.count == 0 ||
        static_cast<std::uint64_t>(range.first) + range.count > mesh->GetIndexCount())
    {
        return;
    }
    // (a user shader may be destroyed already, so it is not asked)
    if (glMaterial->IsUserShader() || glMaterial->GetShader()->GetCommonUniforms().instancedLoc == -1)
    {
        DrawOneByOne(mesh, instances, material, state, range);
        return;
    }
    static constexpr float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    DrawIndices(mesh, identity, material, state, range.first, range.count, instances);
}

void OpenGLRenderer::DrawIndices(Common::IMesh *mesh, const float *modelMatrix, Common::IMaterial *material,
                                 const Common::RenderState &state, const std::uint32_t firstIndex,
                                 const std::uint32_t indexCount, const std::span<const Common::MeshInstance> instances)
{
    if (!mesh || !mesh->IsValid() || !material || !modelMatrix || indexCount == 0)
    {
        return;
    }

    // implicitly safe cast to OpenGL-specific types created
    const auto *glMesh = dynamic_cast<OpenGLMesh*>(mesh);
    auto *glMaterial = dynamic_cast<OpenGLMaterial*>(material);
    if (!glMesh || !glMaterial)
    {
        return;
    }

    // The material of a destroyed user shader draws nothing
    if (glMaterial->IsUserShader() && m_userShaders.find(glMaterial->GetShader()) == m_userShaders.end())
    {
        return;
    }

    // Apply material (binds shader and sets material properties)
    glMaterial->Apply();

    // Get shader for setting standard uniforms
    const OpenGLShader *shader = glMaterial->GetShader();
    if (!shader)
    {
        return;
    }

    const ShaderUniforms &uniforms = shader->GetCommonUniforms();

    // Set transform uniforms
    if (uniforms.modelLoc != -1)
    {
        glUniformMatrix4fv(uniforms.modelLoc, 1, GL_TRUE, modelMatrix);
    }

    if (uniforms.viewLoc != -1)
    {
        glUniformMatrix4fv(uniforms.viewLoc, 1, GL_TRUE, m_viewMatrix);
    }

    if (uniforms.projectionLoc != -1)
    {
        glUniformMatrix4fv(uniforms.projectionLoc, 1, GL_TRUE, m_projectionMatrix);
    }

    if (glMaterial->IsUserShader())
    {
        BindUserTextures(*glMaterial);
    }

    // Bind texture if material has one
    else if (const OpenGLTexture *texture = glMaterial->GetTexture(); texture && texture->IsValid())
    {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture->GetHandle());

        if (uniforms.textureLoc != -1)
        {
            glUniform1i(uniforms.textureLoc, 0);
        }
    }

    // The lit shader's extra textures: emissive on unit 1, occlusion on unit 2, normal on unit 3, metallic-roughness
    // on unit 4 (their sampler uniforms are set by OpenGLMaterial::Apply, and the shader reads each only when its
    // uHas...Texture flag says so)
    bool boundExtraTexture = false;
    for (const auto which : {Common::AuxTexture::Emissive, Common::AuxTexture::Occlusion, Common::AuxTexture::Normal,
                             Common::AuxTexture::MetallicRoughness})
    {
        // (a user material's slots were bound by BindUserTextures above, against its own units)
        if (glMaterial->IsUserShader())
        {
            break;
        }
        if (const OpenGLTexture *texture = glMaterial->GetAuxOpenGLTexture(which); texture && texture->IsValid())
        {
            glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(OpenGLMaterial::AuxTextureUnit(which)));
            glBindTexture(GL_TEXTURE_2D, texture->GetHandle());
            boundExtraTexture = true;
        }
    }
    if (boundExtraTexture)
    {
        glActiveTexture(GL_TEXTURE0);
    }

    // Linear lighting: only the lit shader's output is encoded by the framebuffer; unlit, text and everything else
    // are drawn with the encode off, so they come out as authored in both colour spaces
    bool encodeOutput = false;
    if (m_currentLighting.colorSpace == Common::ColorSpace::Linear && m_framebufferIsSrgb &&
        !m_currentLighting.forceShaderEncode)
    {
        encodeOutput = static_cast<const void *>(shader) == m_litShaderImpl;
    }
    if (encodeOutput != m_framebufferSrgbOn)
    {
        if (encodeOutput)
        {
            glEnable(GL_FRAMEBUFFER_SRGB);
        }
        else
        {
            glDisable(GL_FRAMEBUFFER_SRGB);
        }
        m_framebufferSrgbOn = encodeOutput;
    }

    // The prefab stage's dim (RenderState::dim, raised to SetStageDim's value): a uniform of the built-in shaders; a
    // custom shader that doesn't declare uStageDim draws undimmed
    // The draw's state with the frame's dim and tint, made once for both
    const Common::RenderState applied = WithFrameModifiers(state);
    if (uniforms.stageDimLoc != -1)
    {
        glUniform1f(uniforms.stageDimLoc, applied.dim);
    }
    // The screen tint (RenderState::tint, or SetScreenTint's while one is set): the built-in shaders compare gl_FragCoord,
    // which counts rows up from the bottom of the target, with the circle in this frame's target pixels. A custom shader
    // that doesn't declare uTintSaturation is not tinted. An inactive tint is saturation 1, which the shaders skip
    if (uniforms.tintSaturationLoc != -1)
    {
        const bool offscreen = m_offscreenFramebuffer != 0;
        // The built-in shaders compare gl_FragCoord (rows up); a user shader's n2_FragCoord() counts rows down on every target,
        // so its circle is given that way (as the Vulkan and WebGPU per-draw blocks do)
        const Common::ScreenTintUniforms tint =
            applied.tint.ToUniforms(static_cast<float>(offscreen ? m_offscreenWidth : m_width),
                                    static_cast<float>(offscreen ? m_offscreenHeight : m_height),
                                    glMaterial->IsUserShader());
        glUniform1f(uniforms.tintSaturationLoc, tint.saturation);
        if (uniforms.tintInsideLoc != -1)
        {
            glUniform1i(uniforms.tintInsideLoc, tint.inside);
        }
        if (uniforms.tintCircleLoc != -1)
        {
            glUniform3f(uniforms.tintCircleLoc, tint.circle.centreX, tint.circle.centreY, tint.circle.radius);
        }
    }
    // A user program's n2_FragCoord() flips gl_FragCoord with the target's height
    if (uniforms.targetHeightLoc != -1)
    {
        glUniform1f(uniforms.targetHeightLoc, static_cast<float>(m_offscreenFramebuffer != 0 ? m_offscreenHeight : m_height));
    }
    // The lit shader tints in sRGB: it must know whether the framebuffer encodes its output (see uFramebufferEncodes)
    if (uniforms.framebufferEncodesLoc != -1)
    {
        glUniform1i(uniforms.framebufferEncodesLoc, encodeOutput ? 1 : 0);
    }

    // Draw mesh, with this draw's depth/cull/blend state
    ApplyRenderState(state);
    glBindVertexArray(glMesh->GetVAO());
    // The offset into the bound index buffer is in bytes
    const auto offset = static_cast<std::uintptr_t>(firstIndex) * sizeof(std::uint32_t);
    if (uniforms.instancedLoc != -1)
    {
        glUniform1i(uniforms.instancedLoc, instances.empty() ? 0 : 1);
    }
    if (instances.empty())
    {
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(indexCount), GL_UNSIGNED_INT,
                       reinterpret_cast<const void *>(offset));
        glBindVertexArray(0);
        NoteDraw(indexCount, glMesh->GetVertexCount());
        return;
    }

    if (m_instanceBuffer == 0)
    {
        glGenBuffers(1, &m_instanceBuffer);
    }
    // New storage each time: the driver keeps the old one until the draws that read it are done
    glBindBuffer(GL_ARRAY_BUFFER, m_instanceBuffer);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(instances.size_bytes()), instances.data(), GL_STREAM_DRAW);
    for (const Gpu::ShaderInterface::Attribute &attribute : Gpu::ShaderInterface::kInstanceAttributes)
    {
        glVertexAttribPointer(attribute.location, static_cast<GLint>(attribute.components), GL_FLOAT, GL_FALSE,
                              sizeof(Common::MeshInstance),
                              reinterpret_cast<const void *>(static_cast<std::uintptr_t>(attribute.offset)));
        glVertexAttribDivisor(attribute.location, 1);
        glEnableVertexAttribArray(attribute.location);
    }
    glDrawElementsInstanced(GL_TRIANGLES, static_cast<GLsizei>(indexCount), GL_UNSIGNED_INT,
                            reinterpret_cast<const void *>(offset), static_cast<GLsizei>(instances.size()));
    // The arrays belong to the mesh's vertex array object, whose other draws have no instances
    for (const Gpu::ShaderInterface::Attribute &attribute : Gpu::ShaderInterface::kInstanceAttributes)
    {
        glDisableVertexAttribArray(attribute.location);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    NoteDraw(indexCount, glMesh->GetVertexCount(), static_cast<std::uint32_t>(instances.size()));
}

void OpenGLRenderer::BindUserTextures(const OpenGLMaterial &material)
{
    const Gpu::MaterialLayout *layout = material.UserLayout();
    if (layout == nullptr)
    {
        return;
    }
    // Slot 0 is the base colour texture (unit 0), slots 1-4 the AuxTexture slots (units 1-4). A texture the renderer no longer
    // has, or none, reads the default the manifest declares for the slot
    for (unsigned slot = 0; slot < layout->textureDeclared.size(); ++slot)
    {
        if (!layout->textureDeclared[slot])
        {
            continue;
        }
        const OpenGLTexture *texture = slot == 0 ? material.GetTexture()
                                                 : material.GetAuxOpenGLTexture(static_cast<Common::AuxTexture>(slot - 1));
        if (texture != nullptr && (m_textures.find(const_cast<OpenGLTexture *>(texture)) == m_textures.end() || !texture->IsValid()))
        {
            texture = nullptr;
        }
        if (texture == nullptr)
        {
            std::size_t which = 0;
            switch (layout->textureDefaults[slot])
            {
            case Common::UserTextureDefault::White: which = 0; break;
            case Common::UserTextureDefault::Black: which = 1; break;
            case Common::UserTextureDefault::Normal: which = 2; break;
            case Common::UserTextureDefault::None: which = 3; break;
            }
            texture = m_userTextureDefaults[which];
        }
        if (texture != nullptr)
        {
            glActiveTexture(GL_TEXTURE0 + slot);
            glBindTexture(GL_TEXTURE_2D, texture->GetHandle());
        }
    }
    glActiveTexture(GL_TEXTURE0);
}

void OpenGLRenderer::DrawObjects(const std::vector<Common::RenderObject> &objects)
{
    for (const auto &obj : objects)
    {
        DrawMesh(obj.mesh, obj.transform.model, obj.material, obj.state);
    }
}

void Renderer::OpenGL::OpenGLRenderer::OnResize(int width, int height)
{
    if (width == 0 || height == 0)
    {
        return;
    }

    glViewport(0, 0, width, height);

    m_width = static_cast<uint32_t>(width);
    m_height = static_cast<uint32_t>(height);
}

void OpenGLRenderer::SetWireframe(bool enabled)
{
    m_wireframeEnabled = enabled;
}

const char* OpenGLRenderer::GetRendererName() const
{
    return "OpenGL Renderer";
}

GLuint OpenGLRenderer::CompileShader(const char *source, GLenum shaderType)
{
    GLuint shader = glCreateShader(shaderType);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    if (!CheckCompileErrors(shader, shaderType == GL_VERTEX_SHADER ? "VERTEX" : "FRAGMENT"))
    {
        glDeleteShader(shader);
        return 0;
    }

    return shader;
}

GLuint OpenGLRenderer::LinkProgram(GLuint vertexShader, GLuint fragmentShader)
{
    GLuint program = glCreateProgram();
    glAttachShader(program, vertexShader);
    glAttachShader(program, fragmentShader);
    glLinkProgram(program);

    if (!CheckCompileErrors(program, "PROGRAM"))
    {
        glDeleteProgram(program);
        return 0;
    }

    return program;
}

bool OpenGLRenderer::CheckCompileErrors(GLuint shader, const std::string &type)
{
    GLint success;
    GLchar infoLog[1024];

    if (type != "PROGRAM")
    {
        glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
        if (!success)
        {
            glGetShaderInfoLog(shader, 1024, nullptr, infoLog);
            std::cerr << "Shader compilation error (" << type << "): " << infoLog << std::endl;
            return false;
        }
    }
    else
    {
        glGetProgramiv(shader, GL_LINK_STATUS, &success);
        if (!success)
        {
            glGetProgramInfoLog(shader, 1024, nullptr, infoLog);
            std::cerr << "Program linking error: " << infoLog << std::endl;
            return false;
        }
    }

    return true;
}

void OpenGLRenderer::SetMatrix4fv(const GLint location, const float *matrix)
{
    if (location != -1)
    {
        // GL_TRUE to pass Row-Major (Transposed compared to default) matrices
        glUniformMatrix4fv(location, 1, GL_TRUE, matrix);
    }
}

GLenum OpenGLRenderer::GetOpenGLFormat(const uint32_t channels)
{
    switch (channels)
    {
    case 1:
        return GL_RED;
    case 2:
        return GL_RG;
    case 3:
        return GL_RGB;
    case 4:
        return GL_RGBA;
    default:
        return GL_RGB;
    }
}

GLenum OpenGLRenderer::GetOpenGLInternalFormat(const uint32_t channels)
{
    switch (channels)
    {
    case 1:
        return GL_R8;
    case 2:
        return GL_RG8;
    case 3:
        return GL_RGB8;
    case 4:
        return GL_RGBA8;
    default:
        return GL_RGB8;
    }
}

// RenderState::tint (ScreenTint) in GLSL, joined into each built-in fragment shader (unlit, lit, text) as adjacent string
// literals, so the three share one copy: the saturation changed inside (uTintInside 1) or outside a circle on the screen.
// uTintCircle is the centre and radius in the target's pixels, rows up from the bottom as gl_FragCoord counts. Saturation
// 1 is no tint and costs one uniform branch
#define N2_GL_SCREEN_TINT R"(
        uniform float uTintSaturation;
        uniform int uTintInside;
        uniform vec3 uTintCircle;
        vec3 screenTinted(vec3 rgb) {
            if (uTintSaturation >= 1.0) {
                return rgb;
            }
            vec2 toCentre = gl_FragCoord.xy - uTintCircle.xy;
            bool inCircle = dot(toCentre, toCentre) <= uTintCircle.z * uTintCircle.z;
            if (inCircle != (uTintInside != 0)) {
                return rgb;
            }
            return mix(vec3(dot(rgb, vec3(0.299, 0.587, 0.114))), rgb, uTintSaturation);
        }
)"

void OpenGLRenderer::CreateStandardShaders()
{
    // ================== UNLIT SHADER (Keep as-is) ==================
    const char *unlitVert = R"(
        #version 330 core
        layout (location = 0) in vec3 aPos;
        layout (location = 1) in vec3 aNormal;
        layout (location = 2) in vec2 aTexCoord;
        layout (location = 3) in vec4 aColor;

        // Common::MeshInstance, one an instance of an instanced draw: the model matrix's first three rows and a colour
        layout (location = 5) in vec4 iRow0;
        layout (location = 6) in vec4 iRow1;
        layout (location = 7) in vec4 iRow2;
        layout (location = 8) in vec4 iColor;

        uniform bool uInstanced;
        uniform mat4 uModel;
        uniform mat4 uView;
        uniform mat4 uProjection;

        out vec2 fragTexCoord;
        out vec4 fragColor;

        void main() {
            mat4 model = uInstanced ? transpose(mat4(iRow0, iRow1, iRow2, vec4(0.0, 0.0, 0.0, 1.0))) : uModel;
            gl_Position = uProjection * uView * model * vec4(aPos, 1.0);
            fragTexCoord = aTexCoord;
            fragColor = uInstanced ? aColor * iColor : aColor;
        }
    )";

    // uAlbedo x texture x vertex colour, alpha-tested against uAlphaCutoff (0 keeps every fragment)
    const char *unlitFrag = R"(
        #version 330 core

        uniform vec4 uAlbedo;
        uniform sampler2D uTexture;
        uniform bool uHasTexture;
        uniform float uAlphaCutoff;
        uniform float uSaturation;
        uniform vec4 uFlash;

        in vec2 fragTexCoord;
        in vec4 fragColor;
        out vec4 FragColor;

        // Common::ColorEffects: saturation (1 none, 0 grey; clamped at once, as the software renderer packs before the dim
        // and tint), then the flash colour mixed over by its alpha (0 none)
        vec3 colorEffected(vec3 rgb) {
            if (uSaturation != 1.0) {
                rgb = clamp(mix(vec3(dot(rgb, vec3(0.299, 0.587, 0.114))), rgb, uSaturation), 0.0, 1.0);
            }
            if (uFlash.a > 0.0) {
                rgb = mix(rgb, uFlash.rgb, min(uFlash.a, 1.0));
            }
            return rgb;
        }

        // RenderState::dim (RenderState::StageDimmed): the colour mixed towards a darkened grey of its own luminance
        uniform float uStageDim;
        vec3 stageDimmed(vec3 rgb) {
            return mix(rgb, vec3(dot(rgb, vec3(0.299, 0.587, 0.114)) * 0.45), uStageDim);
        }

)" N2_GL_SCREEN_TINT R"(

        void main() {
            vec4 color = uAlbedo;
            if (uHasTexture) {
                color *= texture(uTexture, fragTexCoord);
            }
            color *= fragColor;
            if (color.a < uAlphaCutoff) {
                discard;
            }
            FragColor = vec4(screenTinted(stageDimmed(colorEffected(color.rgb))), color.a);
        }
    )";

    m_standardUnlitShader = CreateShaderProgram(unlitVert, unlitFrag);

    // ================== LIT SHADER (REPLACE THIS ENTIRE SECTION) ==================
    const char *litVert = R"(
        #version 330 core
        layout (location = 0) in vec3 aPos;
        layout (location = 1) in vec3 aNormal;
        layout (location = 2) in vec2 aTexCoord;
        layout (location = 3) in vec4 aColor;
        layout (location = 4) in vec4 aTangent;

        // Common::MeshInstance, one an instance of an instanced draw: the model matrix's first three rows and a colour
        layout (location = 5) in vec4 iRow0;
        layout (location = 6) in vec4 iRow1;
        layout (location = 7) in vec4 iRow2;
        layout (location = 8) in vec4 iColor;

        uniform bool uInstanced;
        uniform mat4 uModel;
        uniform mat4 uView;
        uniform mat4 uProjection;

        out vec3 fragNormal;
        out vec3 fragWorldPos;
        out vec2 fragTexCoord;
        out vec4 fragColor;
        out vec4 fragTangent;

        void main() {
            mat4 model = uInstanced ? transpose(mat4(iRow0, iRow1, iRow2, vec4(0.0, 0.0, 0.0, 1.0))) : uModel;
            vec4 worldPos = model * vec4(aPos, 1.0);
            fragWorldPos = worldPos.xyz;

            // Transform normal to world space (proper method)
            mat3 normalMatrix = transpose(inverse(mat3(model)));
            fragNormal = normalize(normalMatrix * aNormal);

            // The tangent is a direction: it goes by the model matrix and is made unit length here, so a tiny model scale
            // can't shrink it below the fragment shader's test (a vertex with none, xyz = 0, stays 0). A mirroring model
            // matrix (negative determinant) flips the bitangent, so the handedness w too.
            vec3 worldTangent = mat3(model) * aTangent.xyz;
            float worldTangentLength = length(worldTangent);
            worldTangent = worldTangentLength > 0.0 ? worldTangent / worldTangentLength : vec3(0.0);
            fragTangent = vec4(worldTangent, aTangent.w * (determinant(mat3(model)) < 0.0 ? -1.0 : 1.0));

            fragTexCoord = aTexCoord;
            fragColor = uInstanced ? aColor * iColor : aColor;
            gl_Position = uProjection * uView * worldPos;
        }
    )";

    const char *litFrag = R"(
        #version 330 core

        // Material properties
        uniform vec4 uAlbedo;
        uniform sampler2D uTexture;
        uniform bool uHasTexture;
        uniform float uMetallic;
        uniform float uSmoothness;
        uniform float uAlphaCutoff;

        // Linear lighting: sRGB textures are SRGB8_ALPHA8 and decode themselves when sampled, and the framebuffer
        // encodes the result (GL_FRAMEBUFFER_SRGB). uEncodeOutput (set per frame by UpdateSceneLighting) is 1 only
        // when linear lighting is on and the target is not sRGB: then this shader encodes its own output.
        uniform int uEncodeOutput;

        // Emissive: added after lighting, unaffected by it. Occlusion: scales the ambient light by the texture's
        // red channel, mixed in by uOcclusionStrength (0 = none, 1 = full).
        uniform vec3 uEmissive;
        uniform sampler2D uEmissiveTexture;
        uniform bool uHasEmissiveTexture;
        uniform sampler2D uOcclusionTexture;
        uniform bool uHasOcclusionTexture;
        uniform float uOcclusionStrength;

        // Normal map (tangent space, green up): uNormalScale multiplies its x and y. A vertex without a tangent is
        // drawn with its own normal.
        uniform sampler2D uNormalTexture;
        uniform bool uHasNormalTexture;
        uniform float uNormalScale;

        // Metallic-roughness PBR instead of Blinn-Phong (uPbr = 1): uMetallic and 1 - uSmoothness (the roughness)
        // times the texture's blue and green channels. Lights give the same light as with Blinn-Phong for a white
        // dielectric; the ambient light is a uniform environment (no image based lighting).
        uniform int uPbr;
        uniform sampler2D uMetallicRoughnessTexture;
        uniform bool uHasMetallicRoughnessTexture;

        // Camera
        uniform vec3 uCameraPos;

        // Scene lighting
        uniform vec3 uAmbientLight;

        // Directional lights
        struct DirectionalLight {
            vec3 direction;
            vec3 color;
            float intensity;
        };
        uniform int uNumDirectionalLights;
        uniform DirectionalLight uDirectionalLights[2];

        // Point lights
        struct PointLight {
            vec3 position;
            vec3 color;
            float intensity;
            float range;
            float attenuation;
        };
        uniform int uNumPointLights;
        uniform PointLight uPointLights[8];

        // Spot lights
        struct SpotLight {
            vec3 position;
            vec3 direction;
            vec3 color;
            float intensity;
            float range;
            float cosInner;  // cos of the cone half-angles, set by UpdateSceneLighting
            float cosOuter;
        };
        uniform int uNumSpotLights;
        uniform SpotLight uSpotLights[4];

        in vec3 fragNormal;
        in vec3 fragWorldPos;
        in vec2 fragTexCoord;
        in vec4 fragColor;
        in vec4 fragTangent;

        out vec4 FragColor;

        // RenderState::dim (RenderState::StageDimmed): the colour mixed towards a darkened grey of its own luminance
        uniform float uStageDim;
        vec3 stageDimmed(vec3 rgb) {
            return mix(rgb, vec3(dot(rgb, vec3(0.299, 0.587, 0.114)) * 0.45), uStageDim);
        }

)" N2_GL_SCREEN_TINT R"(

        // ---- PBR (the software renderer's LightingMath.hpp, line for line) ----
        const float PI = 3.14159265358979323846;
        const float MIN_PERCEPTUAL_ROUGHNESS = 0.045;
        const float DIELECTRIC_F0 = 0.04;

        float ggxDistribution(float nDotH, float alpha) {
            float a2 = alpha * alpha;
            float d = nDotH * nDotH * (a2 - 1.0) + 1.0;
            return a2 / (PI * d * d);
        }

        float smithGgxVisibility(float nDotL, float nDotV, float alpha) {
            float a2 = alpha * alpha;
            float gv = nDotL * sqrt(nDotV * nDotV * (1.0 - a2) + a2);
            float gl = nDotV * sqrt(nDotL * nDotL * (1.0 - a2) + a2);
            return 0.5 / max(gv + gl, 0.00001);
        }

        float schlickWeight(float vDotH) {
            float m = clamp(1.0 - vDotH, 0.0, 1.0);
            float m2 = m * m;
            return m2 * m2 * m;
        }

        // One light's reply: (diffuse / pi + specular) * pi * NdotL * radiance, where radiance is the light's
        // colour x intensity (x attenuation x cone). L points at the light.
        vec3 pbrLight(vec3 N, vec3 V, vec3 L, vec3 radiance, vec3 baseColor, float metallic, float perceptualRoughness, vec3 f0) {
            float nDotL = dot(N, L);
            if (nDotL <= 0.0) {
                return vec3(0.0);
            }
            vec3 H = L + V;
            float h2 = dot(H, H);
            if (h2 < 0.000000000001) {
                return vec3(0.0);
            }
            H *= inversesqrt(h2);
            float nDotV = max(dot(N, V), 0.0001);
            float nDotH = max(dot(N, H), 0.0);
            float vDotH = max(dot(V, H), 0.0);
            float alpha = perceptualRoughness * perceptualRoughness;
            float w = schlickWeight(vDotH);
            vec3 F = f0 + (1.0 - f0) * w;
            float fd = DIELECTRIC_F0 + (1.0 - DIELECTRIC_F0) * w;
            vec3 diffuse = (1.0 - metallic) * (1.0 - fd) * baseColor;
            vec3 specular = F * (PI * ggxDistribution(nDotH, alpha) * smithGgxVisibility(nDotL, nDotV, alpha));
            return (diffuse + specular) * nDotL * radiance;
        }

        float calculateAttenuation(float distance, float range, float attenuation) {
            float d = distance / range;
            return 1.0 / (1.0 + attenuation * d * d);
        }

        // The sRGB encode (the software renderer's LinearToSrgb)
        vec3 linearToSrgb(vec3 c) {
            c = max(c, vec3(0.0));
            return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
        }
        // Its inverse, the sRGB decode
        vec3 srgbToLinear(vec3 c) {
            c = max(c, vec3(0.0));
            return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
        }
        // 1 when GL_FRAMEBUFFER_SRGB is on for this draw (linear lighting into an sRGB target): the framebuffer, not
        // this shader, encodes the output
        uniform int uFramebufferEncodes;

        void main() {
            // Base colour: uAlbedo x texture x vertex colour, alpha-tested against uAlphaCutoff
            vec4 albedo = uAlbedo;
            if (uHasTexture) {
                albedo *= texture(uTexture, fragTexCoord);
            }
            albedo *= fragColor;
            if (albedo.a < uAlphaCutoff) {
                discard;
            }

            vec3 N = normalize(fragNormal);
            if (uHasNormalTexture) {
                // The fetch is outside the branch below (a texture lookup in non-uniform control flow has undefined
                // derivatives, so undefined mip selection)
                vec3 m = texture(uNormalTexture, fragTexCoord).xyz * 2.0 - 1.0;
                // The tangent made perpendicular to the normal; none (zero) leaves the normal as it is. The vertex
                // stage made it unit length, so the test is relative.
                vec3 T = fragTangent.xyz - N * dot(N, fragTangent.xyz);
                float tangentLength2 = dot(T, T);
                if (tangentLength2 > 0.00000001) {
                    T *= inversesqrt(tangentLength2);
                    vec3 B = cross(N, T) * (fragTangent.w < 0.0 ? -1.0 : 1.0);
                    m.xy *= uNormalScale;
                    N = normalize(T * m.x + B * m.y + N * m.z);
                }
            }
            vec3 V = normalize(uCameraPos - fragWorldPos);

            // PBR surface: metallic and roughness (with the texture's blue and green), and the reflectance at normal
            // incidence. pbrSum collects the lights; unused with Blinn-Phong.
            float metallic = clamp(uMetallic, 0.0, 1.0);
            float roughnessTexture = 1.0;
            if (uPbr != 0 && uHasMetallicRoughnessTexture) {
                vec4 mr = texture(uMetallicRoughnessTexture, fragTexCoord);
                metallic *= mr.b;
                roughnessTexture = mr.g;
            }
            float perceptualRoughness = clamp((1.0 - uSmoothness) * roughnessTexture, MIN_PERCEPTUAL_ROUGHNESS, 1.0);
            vec3 f0 = mix(vec3(DIELECTRIC_F0), albedo.rgb, metallic);
            vec3 pbrSum = vec3(0.0);

            // Start with ambient, dimmed by the occlusion texture
            float occlusion = 1.0;
            if (uHasOcclusionTexture) {
                occlusion = 1.0 + uOcclusionStrength * (texture(uOcclusionTexture, fragTexCoord).r - 1.0);
            }
            vec3 lighting = uAmbientLight * occlusion;

            // Directional lights
            for (int i = 0; i < uNumDirectionalLights; i++) {
                vec3 L = normalize(-uDirectionalLights[i].direction);
                if (uPbr != 0) {
                    pbrSum += pbrLight(N, V, L, uDirectionalLights[i].color * uDirectionalLights[i].intensity,
                                       albedo.rgb, metallic, perceptualRoughness, f0);
                    continue;
                }
                float NdotL = max(dot(N, L), 0.0);

                // Diffuse
                vec3 diffuse = uDirectionalLights[i].color *
                              uDirectionalLights[i].intensity *
                              NdotL;

                // Specular (Blinn-Phong)
                vec3 H = normalize(L + V);
                float NdotH = max(dot(N, H), 0.0);
                float shininess = mix(4.0, 256.0, uSmoothness);
                float spec = pow(NdotH, shininess);
                vec3 specular = uDirectionalLights[i].color * spec * 0.3;

                lighting += diffuse + specular;
            }

            // Point lights
            for (int i = 0; i < uNumPointLights; i++) {
                vec3 lightToFrag = fragWorldPos - uPointLights[i].position;
                float distance = length(lightToFrag);

                if (distance > uPointLights[i].range)
                    continue;

                vec3 L = normalize(-lightToFrag);
                float NdotL = max(dot(N, L), 0.0);
                float attenuation = calculateAttenuation(
                    distance,
                    uPointLights[i].range,
                    uPointLights[i].attenuation
                );

                if (uPbr != 0) {
                    pbrSum += pbrLight(N, V, L, uPointLights[i].color * uPointLights[i].intensity * attenuation,
                                       albedo.rgb, metallic, perceptualRoughness, f0);
                    continue;
                }

                vec3 diffuse = uPointLights[i].color *
                              uPointLights[i].intensity *
                              NdotL *
                              attenuation;

                vec3 H = normalize(L + V);
                float NdotH = max(dot(N, H), 0.0);
                float shininess = mix(4.0, 256.0, uSmoothness);
                float spec = pow(NdotH, shininess);
                vec3 specular = uPointLights[i].color * spec * 0.3 * attenuation;

                lighting += diffuse + specular;
            }

            // Spot lights
            for (int i = 0; i < uNumSpotLights; i++) {
                vec3 lightToFrag = fragWorldPos - uSpotLights[i].position;
                float distance = length(lightToFrag);

                if (distance > uSpotLights[i].range)
                    continue;

                // At the light itself there is no direction (and normalize would give NaN): none
                vec3 L = distance > 0.000001 ? -lightToFrag / distance : vec3(0.0);

                // Cone: 1 inside the inner cone, 0 outside the outer, a ramp in the cosine between (the
                // software renderer's SpotConeFactor). The axis is a unit vector.
                float theta = dot(L, -uSpotLights[i].direction);
                float spotIntensity = clamp(
                    (theta - uSpotLights[i].cosOuter) / max(uSpotLights[i].cosInner - uSpotLights[i].cosOuter, 0.0001),
                    0.0,
                    1.0
                );

                if (spotIntensity == 0.0)
                    continue;

                float NdotL = max(dot(N, L), 0.0);
                float attenuation = calculateAttenuation(distance, uSpotLights[i].range, 1.0);

                if (uPbr != 0) {
                    pbrSum += pbrLight(N, V, L,
                                       uSpotLights[i].color * uSpotLights[i].intensity * attenuation * spotIntensity,
                                       albedo.rgb, metallic, perceptualRoughness, f0);
                    continue;
                }

                vec3 diffuse = uSpotLights[i].color *
                              uSpotLights[i].intensity *
                              NdotL *
                              attenuation *
                              spotIntensity;

                vec3 H = normalize(L + V);
                float NdotH = max(dot(N, H), 0.0);
                float shininess = mix(4.0, 256.0, uSmoothness);
                float spec = pow(NdotH, shininess);
                vec3 specular = uSpotLights[i].color * spec * 0.3 * attenuation * spotIntensity;

                lighting += diffuse + specular;
            }

            vec3 emissive = uEmissive;
            if (uHasEmissiveTexture) {
                emissive *= texture(uEmissiveTexture, fragTexCoord).rgb;
            }

            vec3 color = lighting * albedo.rgb + emissive;
            if (uPbr != 0) {
                // The ambient light as a uniform environment: its diffuse reply and its specular reply (the analytic
                // fit of the environment BRDF), both scaled by the occlusion; then the lights and the emissive
                float nDotV = max(dot(N, V), 0.0001);
                vec4 r = perceptualRoughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
                float a004 = min(r.x * r.x, exp2(-9.28 * nDotV)) * r.x + r.y;
                vec2 envAB = vec2(-1.04, 1.04) * a004 + r.zw;
                vec3 ambient = uAmbientLight * occlusion;
                vec3 specularReflectance = f0 * envAB.x + envAB.y;
                vec3 ambientDiffuse = ambient * (1.0 - metallic) * albedo.rgb * (1.0 - specularReflectance);
                vec3 ambientSpecular = ambient * specularReflectance;
                color = pbrSum + ambientDiffuse + ambientSpecular + emissive;
            }
            if (uEncodeOutput != 0) {
                color = linearToSrgb(color);
            }
            color = stageDimmed(color);
            // The screen tint works on the colour as it will be shown (sRGB), as every other draw and backend tints it.
            // When the framebuffer encodes this output (GL_FRAMEBUFFER_SRGB, uFramebufferEncodes set per draw), the
            // colour is still linear here: encode, tint, decode, so the framebuffer's encode gives the tinted sRGB
            if (uFramebufferEncodes != 0 && uTintSaturation < 1.0) {
                color = srgbToLinear(screenTinted(linearToSrgb(color)));
            } else {
                color = screenTinted(color);
            }
            FragColor = vec4(color, albedo.a);
        }
    )";

    m_standardLitShader = CreateShaderProgram(litVert, litFrag);

    // ================== SDF TEXT SHADER ==================
    // uTexture is a single-channel SDF atlas: the glyph edge is at 0.5 (128 in the atlas bytes), inside
    // is higher. The coverage ramps from 0 to 1 across about one screen pixel around the edge, measured
    // with fwidth, so text is antialiased at any size or distance without extra settings. The atlas is
    // read through .r, whatever the texture's swizzle.
    // Effects (outline, shadow, softness) are uniforms that are all 0 when off, and then the shader takes
    // exactly the path it took before effects existed. With them on, the outline (a second threshold
    // below 0.5) and the shadow (a second sample at a uv offset) are composited under the face. See
    // docs/text.html#effects.
    const char *textVert = R"(
        #version 330 core
        layout (location = 0) in vec3 aPos;
        layout (location = 1) in vec3 aNormal;
        layout (location = 2) in vec2 aTexCoord;
        layout (location = 3) in vec4 aColor;

        uniform mat4 uModel;
        uniform mat4 uView;
        uniform mat4 uProjection;

        out vec2 fragTexCoord;
        out vec4 fragColor;

        void main() {
            gl_Position = uProjection * uView * uModel * vec4(aPos, 1.0);
            fragTexCoord = aTexCoord;
            fragColor = aColor;
        }
    )";

    const char *textFrag = R"(
        #version 330 core

        uniform vec4 uAlbedo;
        uniform sampler2D uTexture;

        // Effects (TextDrawing::EffectUniforms), all 0 when off: distances are in atlas value units
        uniform float uOutline;         // the outline's outer edge is at 0.5 - uOutline
        uniform vec4 uOutlineColor;
        uniform float uSoftness;        // the edge ramp's half width, at least the antialiasing ramp's
        uniform vec4 uShadowColor;      // alpha 0: no shadow
        uniform vec2 uShadowOffset;     // in atlas uv: the shadow at uv is the shape at uv - uShadowOffset
        uniform float uShadowSoftness;

        in vec2 fragTexCoord;
        in vec4 fragColor;
        out vec4 FragColor;

        // RenderState::dim (RenderState::StageDimmed): the colour mixed towards a darkened grey of its own luminance
        uniform float uStageDim;
        vec3 stageDimmed(vec3 rgb) {
            return mix(rgb, vec3(dot(rgb, vec3(0.299, 0.587, 0.114)) * 0.45), uStageDim);
        }

)" N2_GL_SCREEN_TINT R"(

        // a over b, neither premultiplied
        vec4 over(vec4 a, vec4 b) {
            float alpha = a.a + b.a * (1.0 - a.a);
            if (alpha <= 0.0) {
                return vec4(0.0);
            }
            return vec4((a.rgb * a.a + b.rgb * b.a * (1.0 - a.a)) / alpha, alpha);
        }

        void main() {
            float sdf = texture(uTexture, fragTexCoord).r;
            // Half the change over one pixel each side: a ramp one pixel wide (or wider, with softness)
            float edgeWidth = max(max(0.5 * fwidth(sdf), 1e-4), uSoftness);
            float coverage = smoothstep(0.5 - edgeWidth, 0.5 + edgeWidth, sdf);

            vec4 color = uAlbedo * fragColor;
            float alpha = color.a * coverage;

            // Without effects this is the whole shader: the face colour, alpha-scaled by coverage
            vec4 result = vec4(color.rgb, alpha);
            if (uOutline > 0.0) {
                // The outline fills from its outer edge inwards, under the face
                float outlineEdge = 0.5 - uOutline;
                // The ramp's lower end never goes below 0, the distance at the quad's border: minified text
                // has a wide antialiasing ramp, which would otherwise give the whole quad some coverage
                float outlineCoverage = smoothstep(max(outlineEdge - edgeWidth, 0.0), outlineEdge + edgeWidth, sdf);
                result = over(result, vec4(uOutlineColor.rgb, uOutlineColor.a * fragColor.a * outlineCoverage));
            }
            if (uShadowColor.a > 0.0) {
                // The shadow is the face-plus-outline shape, moved, under both
                float shadowSdf = texture(uTexture, fragTexCoord - uShadowOffset).r;
                float shadowWidth = max(max(0.5 * fwidth(shadowSdf), 1e-4), uShadowSoftness);
                float shadowEdge = 0.5 - uOutline;
                float shadowCoverage = smoothstep(max(shadowEdge - shadowWidth, 0.0), shadowEdge + shadowWidth,
                                                  shadowSdf);
                result = over(result, vec4(uShadowColor.rgb, uShadowColor.a * fragColor.a * shadowCoverage));
            }

            if (result.a < 0.01) {
                discard;
            }
            FragColor = vec4(screenTinted(stageDimmed(result.rgb)), result.a);
        }
    )";

    m_standardTextShader = CreateShaderProgram(textVert, textFrag);

    if (!m_standardUnlitShader || !m_standardLitShader || !m_standardTextShader)
    {
        std::cerr << "Failed to create standard shaders!" << std::endl;
    }
}

Renderer::Common::IShader* OpenGLRenderer::GetStandardTextShader() const
{
    return m_standardTextShader;
}

Renderer::Common::IShader* OpenGLRenderer::GetStandardUnlitShader() const
{
    return m_standardUnlitShader;
}

Renderer::Common::IShader* OpenGLRenderer::GetStandardLitShader() const
{
    return m_standardLitShader;
}

void OpenGLRenderer::ReadFramebuffer(std::uint8_t *buffer, int width, int height) const
{
    if (!buffer || width <= 0 || height <= 0)
    {
        return;
    }
    // Read from where BeginFrame drew (0 is the window's). RGBA rows are a multiple of 4 bytes, so they are
    // packed tightly at the default alignment of 4, set here in case anything changed it.
    // GL_READ_FRAMEBUFFER is left bound to it: nothing else reads, and BeginFrame rebinds GL_FRAMEBUFFER (draw
    // and read) for the next frame.
    glBindFramebuffer(GL_READ_FRAMEBUFFER, m_offscreenFramebuffer);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, buffer);
}

bool OpenGLRenderer::SetRenderTargetSize(const uint32_t width, const uint32_t height)
{
    if (width == 0 || height == 0)
    {
        return false;
    }
    if (m_offscreenFramebuffer != 0 && width == m_offscreenWidth && height == m_offscreenHeight)
    {
        return true;
    }
    DestroyOffscreenTarget();

    const auto w = static_cast<GLsizei>(width);
    const auto h = static_cast<GLsizei>(height);
    glGenFramebuffers(1, &m_offscreenFramebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, m_offscreenFramebuffer);

    glGenRenderbuffers(1, &m_offscreenColor);
    glBindRenderbuffer(GL_RENDERBUFFER, m_offscreenColor);
    // sRGB storage, so that linear lighting can encode into it; with GL_FRAMEBUFFER_SRGB off (everything but the lit
    // shader in linear lighting) it stores and reads back the values as written, like RGBA8
    glRenderbufferStorage(GL_RENDERBUFFER, GL_SRGB8_ALPHA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, m_offscreenColor);

    glGenRenderbuffers(1, &m_offscreenDepth);
    glBindRenderbuffer(GL_RENDERBUFFER, m_offscreenDepth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_offscreenDepth);

    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE)
    {
        std::cerr << "OpenGL: the " << width << "x" << height << " offscreen target is incomplete (status 0x"
                  << std::hex << status << std::dec << "); rendering to the window instead" << std::endl;
        DestroyOffscreenTarget();
        return false;
    }
    m_offscreenWidth = width;
    m_offscreenHeight = height;
    m_offscreenIsSrgb = TargetIsSrgb(m_offscreenFramebuffer);
    return true;
}

void OpenGLRenderer::DestroyOffscreenTarget()
{
    // No GL calls when there is nothing to free: Shutdown runs this, maybe without GL ever loaded
    if (m_offscreenFramebuffer == 0 && m_offscreenColor == 0 && m_offscreenDepth == 0)
    {
        return;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (m_offscreenFramebuffer != 0)
    {
        glDeleteFramebuffers(1, &m_offscreenFramebuffer);
    }
    if (m_offscreenColor != 0)
    {
        glDeleteRenderbuffers(1, &m_offscreenColor);
    }
    if (m_offscreenDepth != 0)
    {
        glDeleteRenderbuffers(1, &m_offscreenDepth);
    }
    m_offscreenFramebuffer = 0;
    m_offscreenColor = 0;
    m_offscreenDepth = 0;
    m_offscreenWidth = 0;
    m_offscreenHeight = 0;
}

// Factory function
std::unique_ptr<Renderer::Common::IRenderer> Renderer::OpenGL::CreateOpenGLRenderer()
{
    return std::make_unique<OpenGLRenderer>();
}
