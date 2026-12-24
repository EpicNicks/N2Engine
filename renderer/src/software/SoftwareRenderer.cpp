#include <cstring>
#include <cmath>
#include <cstdint>
#include <algorithm>
#include <array>
#include <cassert>
#include <span>
#include <vector>

#include "renderer/common/LightingMath.hpp"
#include "renderer/software/SWMaterial.hpp"
#include "renderer/software/SWMesh.hpp"
#include "renderer/software/SWShader.hpp"
#include "renderer/software/SWTexture.hpp"
#include "renderer/software/SoftwareRenderer.hpp"
#include "renderer/software/DrawOrder.hpp"

using namespace Renderer;
using namespace Renderer::Common;
using namespace Renderer::Software;

// SetPixel is kept unchanged in case anything else calls it.
// ============================================================================

// ============================================================================
// Tunables
// ============================================================================
namespace
{
    // Face culling comes from each draw's RenderState::cull. GL convention:
    // front faces wind counter-clockwise. If your meshes suddenly disappear,
    // first try kFrontFaceCCW = false.
    constexpr bool kFrontFaceCCW  = true;

    // Geometry is clipped against |x| <= kGuardBand*w and |y| <= kGuardBand*w
    // in clip space so projected coordinates stay bounded. This keeps the
    // fixed-point rasterizer overflow-free without ever clipping anything
    // visible (on-screen geometry satisfies |x| <= w).
    constexpr float kGuardBand = 8.0f;
    constexpr float kMinW      = 1e-6f;

    // 28.4 subpixel fixed point.
    constexpr int     kSubBits = 4;
    constexpr int32_t kSubStep = 1 << kSubBits;  // 16
    constexpr int32_t kSubHalf = kSubStep >> 1;  // 8
}

// ============================================================================
// Per-draw shading state, resolved ONCE per draw call.
// The old path did string-keyed uniform lookups and dynamic_casts per PIXEL;
// that cost dominated the actual shading math.
// ============================================================================
namespace
{
    inline uint32_t PackRGBA(float r, float g, float b, float a)
    {
        auto to8 = [](float x) -> uint32_t
        {
            x = std::clamp(x, 0.f, 1.f);
            return (uint32_t)(x * 255.f + 0.5f);
        };
        return (to8(a) << 24) | (to8(b) << 16) | (to8(g) << 8) | to8(r);
    }

    // RenderState::dim applied to a packed pixel (the prefab stage's dimmed scene), then RenderState::tint (the screen
    // tint) when its circle selects the pixel whose centre is at (x, y): the same maths as the GPU shaders
    // (RenderState::StageDimmed, then ScreenTint::Saturated), on the colour the draw would write; alpha unchanged. A pixel
    // that neither changes is returned as it is
    inline uint32_t EffectsPacked(const uint32_t rgba, const float dim, const ScreenTint& tint,
                                  const ScreenTintPixels& circle, const float x, const float y)
    {
        const bool tinted = tint.IsActive() && tint.Covers(circle, x, y);
        if (dim <= 0.f && !tinted)
        {
            return rgba;
        }
        float r = float(rgba & 0xFFu) / 255.f;
        float g = float((rgba >> 8) & 0xFFu) / 255.f;
        float b = float((rgba >> 16) & 0xFFu) / 255.f;
        RenderState::StageDimmed(r, g, b, dim);
        if (tinted)
        {
            ScreenTint::Saturated(r, g, b, tint.saturation);
        }
        auto to8 = [](float x) -> uint32_t
        {
            x = std::clamp(x, 0.f, 1.f);
            return (uint32_t)(x * 255.f + 0.5f);
        };
        return (rgba & 0xFF000000u) | (to8(b) << 16) | (to8(g) << 8) | to8(r);
    }

    // Which pixel path a draw takes, chosen once per draw
    enum class ShadeKind : uint8_t
    {
        Flat,    // unlit, untextured, white vertex colours: one colour for the whole draw
        Unlit,   // unlit, textured or vertex-coloured
        Lit,     // Blinn-Phong
        Text     // alpha-tested SDF (SWShaderType::Text)
    };

    struct ResolvedMat
    {
        float aR = 1.f, aG = 1.f, aB = 1.f, aA = 1.f;
        float shininess = 130.f;
        float alphaCutoff = 0.f;          // unlit and lit: pixels with alpha below it are skipped
        const SWTexture* tex = nullptr;   // null if absent or invalid
        bool lit = false;
        bool text = false;
        // Lit only: emissive (added after lighting), the occlusion texture (scales the ambient light) and which
        // textures are sRGB colour (decoded in linear lighting)
        float emR = 0.f, emG = 0.f, emB = 0.f;
        bool hasEmissive = false;          // an emissive colour: otherwise (and without a texture) the add is skipped
        float occlusionStrength = 1.f;
        const SWTexture* emissiveTex = nullptr;
        const SWTexture* occlusionTex = nullptr;
        // Lit only: the normal map (and its scale), and the PBR model (uPbr) with its metallic and smoothness
        const SWTexture* normalTex = nullptr;
        float normalScale = 1.f;
        bool pbr = false;
        float metallic = 0.f;
        float smoothness = 0.5f;
        const SWTexture* metallicRoughnessTex = nullptr;
        // Unlit and lit multiply by the interpolated vertex colour. Off when every vertex of the mesh is white,
        // so such meshes (every built-in one) shade exactly as they did before vertex colour was read.
        bool vertexColor = false;
        // Unlit only: saturation and flash (Common::ColorEffects), applied to the shaded colour before the dim and tint.
        // colorFx is false at the defaults, so a draw without them shades exactly as before
        ColorEffects colorEffects{};
        bool colorFx = false;
        uint32_t flatColor = 0xFFFFFFFF;  // unlit + untextured: constant per draw (with colorEffects applied)
        // RenderState::dim of the draw (0: none), applied to every pixel it writes
        float dim = 0.f;
        // RenderState::tint of the draw, applied after the dim to the pixels its circle selects, with the circle in this
        // frame's pixels (rows up from the bottom, as the pixel loop counts py). ScreenTint{} (inactive) when none
        ScreenTint tint{};
        ScreenTintPixels tintCircle{};
        // The dim or the tint changes some pixel: decided once per draw, so a draw with neither (every draw but the
        // prefab stage's backdrop and a tinted scene) writes its colour as it is, with no per-pixel maths
        bool effects = false;

        // Text effects (text only). Off unless an outline or shadow is drawn, and then the text pixel path
        // is exactly the one without effects.
        bool textEffects = false;
        bool textOutline = false;         // an outline with width and a visible colour
        bool textShadow = false;          // a shadow with a visible colour
        float textOuterEdge = 0.5f;       // the outline's (and the shadow shape's) edge: 0.5 - uOutline
        float textOutlineA = 0.f, textShadowA = 0.f;
        uint32_t textOutlineColor = 0, textShadowColor = 0;
        float textShadowDU = 0.f, textShadowDV = 0.f; // the shadow is the shape at (u - DU, v - DV)

        [[nodiscard]] ShadeKind Kind() const
        {
            if (text) return ShadeKind::Text;
            if (lit)  return ShadeKind::Lit;
            return (tex || vertexColor) ? ShadeKind::Unlit : ShadeKind::Flat;
        }
    };

    // A shaded pixel before packing, so the alpha test sees the unrounded alpha (as OpenGL's discard does)
    struct PxColor
    {
        float r, g, b, a;
    };

    // Main thread, at DrawMesh: copies what the draw reads from the material, so the render thread never
    // touches the SWMaterial (see SWMaterialSnapshot)
    SWMaterialSnapshot SnapshotMaterial(const SWMaterial& mat)
    {
        static const std::string albedoKey = "uAlbedo";
        static const std::string smoothnessKey = "uSmoothness";
        static const std::string alphaCutoffKey = "uAlphaCutoff";
        SWMaterialSnapshot s;
        s.albedo = mat.GetVec4(albedoKey, {1, 1, 1, 1});
        s.smoothness = mat.GetFloat(smoothnessKey, 0.5f);
        s.alphaCutoff = mat.GetFloat(alphaCutoffKey, 0.0f);

        if (auto* t = dynamic_cast<const SWTexture*>(mat.GetTexture()); t && t->IsValid())
            s.texture = t;

        if (auto* lit = dynamic_cast<const SWShader*>(mat.GetShader()); lit && lit->GetType() == SWShaderType::Lit)
        {
            static const std::string emissiveKey = "uEmissive";
            static const std::string occlusionStrengthKey = "uOcclusionStrength";
            s.emissive = mat.GetVec4(emissiveKey, {0, 0, 0, 0});
            s.occlusionStrength = mat.GetFloat(occlusionStrengthKey, 1.0f);
            if (auto* e = dynamic_cast<const SWTexture*>(mat.GetAuxTexture(Common::AuxTexture::Emissive)); e && e->IsValid())
                s.emissiveTexture = e;
            if (auto* o = dynamic_cast<const SWTexture*>(mat.GetAuxTexture(Common::AuxTexture::Occlusion)); o && o->IsValid())
                s.occlusionTexture = o;
            static const std::string normalScaleKey = "uNormalScale";
            static const std::string pbrKey = "uPbr";
            static const std::string metallicKey = "uMetallic";
            s.normalScale = mat.GetFloat(normalScaleKey, 1.0f);
            s.pbr = mat.GetInt(pbrKey, 0) != 0;
            s.metallic = mat.GetFloat(metallicKey, 0.0f);
            if (auto* n = dynamic_cast<const SWTexture*>(mat.GetAuxTexture(Common::AuxTexture::Normal)); n && n->IsValid())
                s.normalTexture = n;
            if (auto* mr = dynamic_cast<const SWTexture*>(mat.GetAuxTexture(Common::AuxTexture::MetallicRoughness)); mr && mr->IsValid())
                s.metallicRoughnessTexture = mr;
        }

        if (auto* sh = dynamic_cast<const SWShader*>(mat.GetShader()))
            s.shader = sh->GetType();

        // The unlit colour effects: only the unlit shader reads them
        if (s.shader == SWShaderType::Unlit)
        {
            static const std::string saturationKey = "uSaturation";
            static const std::string flashKey = "uFlash";
            s.colorEffects.saturation = mat.GetFloat(saturationKey, 1.0f);
            s.colorEffects.flash = mat.GetVec4(flashKey, {0, 0, 0, 0});
        }

        // Text effects: only the text shader reads them, so other draws skip the lookups
        if (s.shader == SWShaderType::Text)
        {
            static const std::string outlineKey = "uOutline";
            static const std::string outlineColorKey = "uOutlineColor";
            static const std::string shadowColorKey = "uShadowColor";
            static const std::string shadowOffsetKey = "uShadowOffset";
            s.textOutline = mat.GetFloat(outlineKey, 0.0f);
            s.textOutlineColor = mat.GetVec4(outlineColorKey, {0, 0, 0, 0});
            s.textShadowColor = mat.GetVec4(shadowColorKey, {0, 0, 0, 0});
            const std::array<float, 4> shadowOffset = mat.GetVec4(shadowOffsetKey, {0, 0, 0, 0});
            s.textShadowOffset = {shadowOffset[0], shadowOffset[1]};
        }
        return s;
    }

    // Render thread, once per draw: everything the pixel loop needs, from the draw's snapshot
    ResolvedMat ResolveMaterial(const SWMaterialSnapshot& mat)
    {
        ResolvedMat r;
        r.aR = mat.albedo[0]; r.aG = mat.albedo[1]; r.aB = mat.albedo[2]; r.aA = mat.albedo[3];
        r.tex = mat.texture;
        r.lit = mat.shader == SWShaderType::Lit;
        r.text = mat.shader == SWShaderType::Text;
        r.shininess = 4.f + (256.f - 4.f) * mat.smoothness;   // matches mix(4, 256, smoothness)
        r.alphaCutoff = mat.alphaCutoff;
        if (r.lit)
        {
            r.emR = mat.emissive[0]; r.emG = mat.emissive[1]; r.emB = mat.emissive[2];
            r.emissiveTex = mat.emissiveTexture;
            r.occlusionTex = mat.occlusionTexture;
            r.occlusionStrength = mat.occlusionStrength;
            r.hasEmissive = r.emR != 0.f || r.emG != 0.f || r.emB != 0.f;
            r.normalTex = mat.normalTexture;
            r.normalScale = mat.normalScale;
            r.pbr = mat.pbr;
            r.metallic = std::clamp(mat.metallic, 0.f, 1.f);
            r.smoothness = mat.smoothness;
            // The metallic-roughness texture is read by the PBR model only (as on OpenGL, where the shader samples it
            // only with uPbr, and the engine gives it to Pbr materials only)
            r.metallicRoughnessTex = mat.pbr ? mat.metallicRoughnessTexture : nullptr;
        }
        // Defaults for lit and text materials (SnapshotMaterial reads them for unlit only), so colorFx stays off there
        r.colorEffects = mat.colorEffects;
        r.colorFx = !mat.colorEffects.IsDefault();
        float flatR = r.aR, flatG = r.aG, flatB = r.aB;
        if (r.colorFx)
        {
            r.colorEffects.Apply(flatR, flatG, flatB);
        }
        r.flatColor = PackRGBA(flatR, flatG, flatB, r.aA);

        if (r.text)
        {
            const auto &oc = mat.textOutlineColor;
            const auto &sc = mat.textShadowColor;
            r.textOutline = mat.textOutline > 0.f && oc[3] > 0.f;
            r.textShadow = sc[3] > 0.f;
            r.textEffects = r.textOutline || r.textShadow;
            r.textOuterEdge = 0.5f - std::max(mat.textOutline, 0.f);
            r.textOutlineA = oc[3];
            r.textShadowA = sc[3];
            r.textOutlineColor = PackRGBA(oc[0], oc[1], oc[2], oc[3]);
            r.textShadowColor = PackRGBA(sc[0], sc[1], sc[2], sc[3]);
            r.textShadowDU = mat.textShadowOffset[0];
            r.textShadowDV = mat.textShadowOffset[1];
        }
        return r;
    }

    // Lights pre-normalized / pre-squared ONCE per draw instead of per pixel.
    struct PrepDirLight   { float x, y, z, r, g, b, intensity; };
    struct PrepPointLight { float x, y, z, r, g, b, intensity, range2, invRange, atten; };
    // ax, ay, az: the unit axis the light shines along
    struct PrepSpotLight  { float x, y, z, ax, ay, az, r, g, b, intensity, range2, invRange, cosInner, cosOuter; };

    struct LitState
    {
        float ambR = 0.f, ambG = 0.f, ambB = 0.f;
        float camX = 0.f, camY = 0.f, camZ = 0.f;
        bool linear = false;   // linear lighting: sRGB textures decoded, the result encoded
        std::vector<PrepDirLight>   dirs;
        std::vector<PrepPointLight> points;
        std::vector<PrepSpotLight>  spots;
    };

    void PrepareLighting(const SceneLightingData& L, const N2Engine::Math::Vector3& cam, LitState& out)
    {
        out.ambR = L.ambientColor.x;
        out.ambG = L.ambientColor.y;
        out.ambB = L.ambientColor.z;
        out.camX = cam.x; out.camY = cam.y; out.camZ = cam.z;
        out.linear = L.colorSpace == ColorSpace::Linear;

        out.dirs.clear();
        out.dirs.reserve(L.directionalLights.size());
        for (const auto& dl : L.directionalLights)
        {
            float lx = -dl.direction.x, ly = -dl.direction.y, lz = -dl.direction.z;
            float len = std::sqrt(lx*lx + ly*ly + lz*lz);
            if (len > 1e-6f) { lx /= len; ly /= len; lz /= len; }
            out.dirs.push_back({lx, ly, lz, dl.color.x, dl.color.y, dl.color.z, dl.intensity});
        }

        out.points.clear();
        out.points.reserve(L.pointLights.size());
        for (const auto& pl : L.pointLights)
        {
            if (pl.range <= 0.f) continue;   // old code rejected every pixel anyway
            out.points.push_back({pl.position.x, pl.position.y, pl.position.z,
                                  pl.color.x, pl.color.y, pl.color.z,
                                  pl.intensity, pl.range * pl.range, 1.f / pl.range,
                                  pl.attenuation});
        }

        // At most MAX_SPOT_LIGHTS, in order, as the OpenGL shader's array holds
        out.spots.clear();
        const size_t spotCount = std::min<size_t>(L.spotLights.size(), SceneLightingData::MAX_SPOT_LIGHTS);
        for (size_t i = 0; i < spotCount; ++i)
        {
            const auto& sl = L.spotLights[i];
            if (sl.range <= 0.f) continue;   // nothing is within range
            float ax = sl.direction.x, ay = sl.direction.y, az = sl.direction.z;
            const float len = std::sqrt(ax*ax + ay*ay + az*az);
            if (!(len > 1e-6f)) continue;    // no axis, no cone
            ax /= len; ay /= len; az /= len;
            out.spots.push_back({sl.position.x, sl.position.y, sl.position.z, ax, ay, az,
                                 sl.color.x, sl.color.y, sl.color.z, sl.intensity,
                                 sl.range * sl.range, 1.f / sl.range,
                                 std::cos(sl.innerConeAngle), std::cos(sl.outerConeAngle)});
        }
    }

    // ------------------------------------------------------------------
    // Per-pixel shading. Same math as before, but everything variable was
    // hoisted into ResolvedMat / LitState, and pow() only runs when N·H > 0.
    // ------------------------------------------------------------------
    // `vc` is the interpolated vertex colour, read only when m.vertexColor is set
    inline PxColor ShadeUnlitPx(float u, float v, const PxColor& vc, const ResolvedMat& m)
    {
        float r = m.aR, g = m.aG, b = m.aB, a = m.aA;
        if (m.tex)
        {
            // Bilinear or nearest, as the texture's filter says (SWTexture::SampleFiltered)
            const uint32_t s = m.tex->SampleFiltered(u, v);
            constexpr float k = 1.f / 255.f;
            if (m.tex->options.srgb)
            {
                // As in the lit shader: an sRGB texture reads as linear light (and is drawn as such, unencoded)
                r = m.aR * SrgbByteToLinear((unsigned char)((s >>  0) & 0xFF));
                g = m.aG * SrgbByteToLinear((unsigned char)((s >>  8) & 0xFF));
                b = m.aB * SrgbByteToLinear((unsigned char)((s >> 16) & 0xFF));
            }
            else
            {
                // (albedo * texel) * k, the order the unlit shader always used, so its output is unchanged bit for bit
                r = m.aR * (float)((s >>  0) & 0xFF) * k;
                g = m.aG * (float)((s >>  8) & 0xFF) * k;
                b = m.aB * (float)((s >> 16) & 0xFF) * k;
            }
            a = m.aA * (float)((s >> 24) & 0xFF) * k;
        }
        if (m.vertexColor)
        {
            r *= vc.r; g *= vc.g; b *= vc.b; a *= vc.a;
        }
        if (m.colorFx)
        {
            m.colorEffects.Apply(r, g, b);
        }
        return PxColor{r, g, b, a};
    }

    // The interpolated world-space tangent (not unit length, zero for a vertex without one) and its handedness
    struct Tangent4 { float x, y, z, w; };

    inline PxColor ShadeLitPx(float wx, float wy, float wz,
                              float nx, float ny, float nz,
                              float u, float v, const PxColor& vc, const Tangent4& tangent,
                              const ResolvedMat& m, const LitState& L)
    {
        const float nlen = std::sqrt(nx*nx + ny*ny + nz*nz);
        if (nlen > 1e-6f) { const float inv = 1.f / nlen; nx *= inv; ny *= inv; nz *= inv; }

        if (m.normalTex)
        {
            // The OpenGL lit shader's normal map: the tangent made perpendicular to the normal (none, zero, leaves the
            // normal as it is), the bitangent cross(N, T) * handedness, and the texel (a data texture, red right, green
            // up) with x and y scaled by uNormalScale
            const float d = nx*tangent.x + ny*tangent.y + nz*tangent.z;
            float tx = tangent.x - nx*d, ty = tangent.y - ny*d, tz = tangent.z - nz*d;
            const float t2 = tx*tx + ty*ty + tz*tz;
            // The interpolated tangent is made of unit vectors (a vertex with none is zero), so this threshold is
            // relative: a tiny model scale doesn't switch normal mapping off
            if (t2 > 1e-8f)
            {
                const float inv = 1.f / std::sqrt(t2);
                tx *= inv; ty *= inv; tz *= inv;
                const float hand = tangent.w < 0.f ? -1.f : 1.f;
                const float bx = (ny*tz - nz*ty) * hand;
                const float by = (nz*tx - nx*tz) * hand;
                const float bz = (nx*ty - ny*tx) * hand;
                const uint32_t s = m.normalTex->SampleFiltered(u, v);
                constexpr float k = 1.f / 255.f;
                const float mx = ((float)((s >> 0) & 0xFF) * k * 2.f - 1.f) * m.normalScale;
                const float my = ((float)((s >> 8) & 0xFF) * k * 2.f - 1.f) * m.normalScale;
                const float mz = (float)((s >> 16) & 0xFF) * k * 2.f - 1.f;
                const float px = tx*mx + bx*my + nx*mz;
                const float py = ty*mx + by*my + ny*mz;
                const float pz = tz*mx + bz*my + nz*mz;
                const float plen = std::sqrt(px*px + py*py + pz*pz);
                if (plen > 1e-6f) { const float pinv = 1.f / plen; nx = px*pinv; ny = py*pinv; nz = pz*pinv; }
            }
        }

        float r = m.aR, g = m.aG, b = m.aB, a = m.aA;
        if (m.vertexColor)
        {
            r *= vc.r; g *= vc.g; b *= vc.b; a *= vc.a;
        }
        if (m.tex)
        {
            const uint32_t s = m.tex->SampleFiltered(u, v);
            constexpr float k = 1.f / 255.f;
            if (m.tex->options.srgb)
            {
                // An sRGB texture reads as linear light, in any colour space (as OpenGL's SRGB8_ALPHA8 does), but
                // here after filtering: OpenGL decodes the texels before it interpolates them. Alpha is not colour.
                r *= SrgbByteToLinear((unsigned char)((s >>  0) & 0xFF));
                g *= SrgbByteToLinear((unsigned char)((s >>  8) & 0xFF));
                b *= SrgbByteToLinear((unsigned char)((s >> 16) & 0xFF));
            }
            else
            {
                r *= (float)((s >>  0) & 0xFF) * k;
                g *= (float)((s >>  8) & 0xFF) * k;
                b *= (float)((s >> 16) & 0xFF) * k;
            }
            a *= (float)((s >> 24) & 0xFF) * k;
        }

        float vx = L.camX - wx, vy = L.camY - wy, vz = L.camZ - wz;
        const float vlen = std::sqrt(vx*vx + vy*vy + vz*vz);
        if (vlen > 1e-6f) { const float inv = 1.f / vlen; vx *= inv; vy *= inv; vz *= inv; }

        auto blinn = [&](float lx, float ly, float lz) -> float
        {
            const float hx = lx + vx, hy = ly + vy, hz = lz + vz;
            const float h2 = hx*hx + hy*hy + hz*hz;
            if (h2 < 1e-12f) return 0.f;
            float ndoth = nx*hx + ny*hy + nz*hz;
            if (ndoth <= 0.f) return 0.f;               // skip pow() when it can't contribute
            ndoth /= std::sqrt(h2);
            return std::pow(ndoth, m.shininess);
        };

        // Metallic-roughness PBR (uPbr): the surface, and the lights' sum (the ambient light and the emissive are added
        // after). The maths is LightingMath.hpp's, as the GLSL spells it. The base colour here is r, g, b.
        float metallic = 0.f, perceptualRoughness = 1.f, f0r = 0.f, f0g = 0.f, f0b = 0.f;
        float pbrR = 0.f, pbrG = 0.f, pbrB = 0.f;
        if (m.pbr)
        {
            metallic = m.metallic;
            float roughnessTexture = 1.f;
            if (m.metallicRoughnessTex)
            {
                const uint32_t s = m.metallicRoughnessTex->SampleFiltered(u, v);
                roughnessTexture = (float)((s >> 8) & 0xFF) * (1.f / 255.f);
                metallic *= (float)((s >> 16) & 0xFF) * (1.f / 255.f);
            }
            perceptualRoughness = PerceptualRoughness(m.smoothness, roughnessTexture);
            f0r = kDielectricF0 + (r - kDielectricF0) * metallic;
            f0g = kDielectricF0 + (g - kDielectricF0) * metallic;
            f0b = kDielectricF0 + (b - kDielectricF0) * metallic;
        }
        // One light's reply: (diffuse / pi + specular) * pi * NdotL * radiance. (lx, ly, lz) points at the light.
        const auto pbrLight = [&](float lx, float ly, float lz, float radR, float radG, float radB)
        {
            const float nDotL = nx*lx + ny*ly + nz*lz;
            if (nDotL <= 0.f) return;
            float hx = lx + vx, hy = ly + vy, hz = lz + vz;
            const float h2 = hx*hx + hy*hy + hz*hz;
            if (h2 < 1e-12f) return;
            const float hinv = 1.f / std::sqrt(h2);
            hx *= hinv; hy *= hinv; hz *= hinv;
            const float nDotV = std::max(nx*vx + ny*vy + nz*vz, 0.0001f);
            const float nDotH = std::max(nx*hx + ny*hy + nz*hz, 0.f);
            const float vDotH = std::max(vx*hx + vy*hy + vz*hz, 0.f);
            const float alpha = perceptualRoughness * perceptualRoughness;
            const float w = SchlickWeight(vDotH);
            const float fd = kDielectricF0 + (1.f - kDielectricF0) * w;
            const float diffuse = (1.f - metallic) * (1.f - fd);
            const float spec = kPi * GgxDistribution(nDotH, alpha) * SmithGgxVisibility(nDotL, nDotV, alpha);
            pbrR += (diffuse * r + (f0r + (1.f - f0r) * w) * spec) * nDotL * radR;
            pbrG += (diffuse * g + (f0g + (1.f - f0g) * w) * spec) * nDotL * radG;
            pbrB += (diffuse * b + (f0b + (1.f - f0b) * w) * spec) * nDotL * radB;
        };

        float lr = L.ambR, lg = L.ambG, lb = L.ambB;
        if (m.occlusionTex)
        {
            // The texture's red channel scales the ambient light: 1 + strength * (occlusion - 1)
            const float occlusion = (float)(m.occlusionTex->SampleFiltered(u, v) & 0xFF) * (1.f / 255.f);
            const float scale = 1.f + m.occlusionStrength * (occlusion - 1.f);
            lr *= scale; lg *= scale; lb *= scale;
        }

        for (const auto& d : L.dirs)
        {
            if (m.pbr) { pbrLight(d.x, d.y, d.z, d.r * d.intensity, d.g * d.intensity, d.b * d.intensity); continue; }
            const float ndotl = std::max(0.f, nx*d.x + ny*d.y + nz*d.z);
            // Kept from the original / GL shader: spec is NOT gated on N·L.
            const float c = ndotl * d.intensity + blinn(d.x, d.y, d.z) * 0.3f;
            lr += d.r * c; lg += d.g * c; lb += d.b * c;
        }

        for (const auto& p : L.points)
        {
            float lx = p.x - wx, ly = p.y - wy, lz = p.z - wz;
            const float d2 = lx*lx + ly*ly + lz*lz;
            if (d2 > p.range2) continue;                 // reject before the sqrt
            const float dist = std::sqrt(d2);
            if (dist > 1e-6f) { const float inv = 1.f / dist; lx *= inv; ly *= inv; lz *= inv; }

            const float ndotl = std::max(0.f, nx*lx + ny*ly + nz*lz);
            const float dr    = dist * p.invRange;
            const float atten = 1.f / (1.f + p.atten * dr * dr);
            if (m.pbr)
            {
                const float k = p.intensity * atten;
                pbrLight(lx, ly, lz, p.r * k, p.g * k, p.b * k);
                continue;
            }
            const float c = (ndotl * p.intensity + blinn(lx, ly, lz) * 0.3f) * atten;
            lr += p.r * c; lg += p.g * c; lb += p.b * c;
        }

        for (const auto& sp : L.spots)
        {
            float lx = sp.x - wx, ly = sp.y - wy, lz = sp.z - wz;
            const float d2 = lx*lx + ly*ly + lz*lz;
            if (d2 > sp.range2) continue;
            const float dist = std::sqrt(d2);
            if (dist > 1e-6f) { const float inv = 1.f / dist; lx *= inv; ly *= inv; lz *= inv; }

            // L points at the light, the axis away from it: the angle off the axis has cosine -(L . axis)
            const float cone = SpotConeFactorFromCosines(-(lx*sp.ax + ly*sp.ay + lz*sp.az), sp.cosInner, sp.cosOuter);
            if (cone == 0.f) continue;

            const float ndotl = std::max(0.f, nx*lx + ny*ly + nz*lz);
            const float dr    = dist * sp.invRange;
            const float atten = 1.f / (1.f + dr * dr);   // as the OpenGL shader's spot attenuation (factor 1)
            if (m.pbr)
            {
                const float k = sp.intensity * atten * cone;
                pbrLight(lx, ly, lz, sp.r * k, sp.g * k, sp.b * k);
                continue;
            }
            const float c = (ndotl * sp.intensity + blinn(lx, ly, lz) * 0.3f) * atten * cone;
            lr += sp.r * c; lg += sp.g * c; lb += sp.b * c;
        }

        float outR = lr * r, outG = lg * g, outB = lb * b;
        if (m.pbr)
        {
            // The ambient light (scaled by the occlusion, in lr, lg, lb: the lights above did not add to it) as a
            // uniform environment: its diffuse reply and its specular reply
            const float nDotV = std::max(nx*vx + ny*vy + nz*vz, 0.0001f);
            const EnvBrdf env = EnvironmentBrdf(perceptualRoughness, nDotV);
            const float diffuse = 1.f - metallic;
            const float specR = f0r * env.scale + env.bias, specG = f0g * env.scale + env.bias,
                        specB = f0b * env.scale + env.bias;
            // The diffuse part gets what the specular part did not reflect, 1 - specular
            outR = pbrR + lr * (diffuse * r * (1.f - specR) + specR);
            outG = pbrG + lg * (diffuse * g * (1.f - specG) + specG);
            outB = pbrB + lb * (diffuse * b * (1.f - specB) + specB);
        }
        if (m.hasEmissive || m.emissiveTex)
        {
            float er = m.emR, eg = m.emG, eb = m.emB;
            if (m.emissiveTex)
            {
                const uint32_t s = m.emissiveTex->SampleFiltered(u, v);
                constexpr float k = 1.f / 255.f;
                if (m.emissiveTex->options.srgb)
                {
                    er *= SrgbByteToLinear((unsigned char)((s >>  0) & 0xFF));
                    eg *= SrgbByteToLinear((unsigned char)((s >>  8) & 0xFF));
                    eb *= SrgbByteToLinear((unsigned char)((s >> 16) & 0xFF));
                }
                else
                {
                    er *= (float)((s >>  0) & 0xFF) * k;
                    eg *= (float)((s >>  8) & 0xFF) * k;
                    eb *= (float)((s >> 16) & 0xFF) * k;
                }
            }
            outR += er; outG += eg; outB += eb;
        }
        if (L.linear)
        {
            outR = LinearToSrgb(outR); outG = LinearToSrgb(outG); outB = LinearToSrgb(outB);
        }
        return PxColor{outR, outG, outB, a};
    }
}

// ============================================================================
// Clipping. Lerping in clip space (before the perspective divide) is exact,
// so clip-produced vertices need no special treatment. In addition to the
// near plane we clip against w >= kMinW and a screen-aligned guard band —
// this bounds projected coordinates (fixed-point safety) and removes the
// old invW = 0 degenerate fallback.
// ============================================================================
namespace
{
    struct ClipVertex
    {
        float c[4];   // clip-space position
        float wp[3];  // world-space position
        float wn[3];  // world-space normal
        float uv[2];  // texcoord
        float col[4]; // vertex colour
        float tan[4]; // world-space tangent xyz and handedness w (zeros unless the draw has a normal map)
    };

    inline ClipVertex LerpCV(const ClipVertex& a, const ClipVertex& b, float t)
    {
        ClipVertex r;
        for (int i = 0; i < 4; ++i) r.c[i]   = a.c[i]   + t * (b.c[i]   - a.c[i]);
        for (int i = 0; i < 3; ++i) r.wp[i]  = a.wp[i]  + t * (b.wp[i]  - a.wp[i]);
        for (int i = 0; i < 3; ++i) r.wn[i]  = a.wn[i]  + t * (b.wn[i]  - a.wn[i]);
        for (int i = 0; i < 2; ++i) r.uv[i]  = a.uv[i]  + t * (b.uv[i]  - a.uv[i]);
        for (int i = 0; i < 4; ++i) r.col[i] = a.col[i] + t * (b.col[i] - a.col[i]);
        for (int i = 0; i < 4; ++i) r.tan[i] = a.tan[i] + t * (b.tan[i] - a.tan[i]);
        return r;
    }

    enum : uint32_t
    {
        OC_W = 1, OC_NEAR = 2, OC_LEFT = 4, OC_RIGHT = 8, OC_BOTTOM = 16, OC_TOP = 32
    };

    inline uint32_t Outcode(const float c[4])
    {
        uint32_t oc = 0;
        const float w  = c[3];
        const float gw = kGuardBand * w;
        if (w < kMinW)      oc |= OC_W;
        if (c[2] + w < 0.f) oc |= OC_NEAR;
        if (c[0] < -gw)     oc |= OC_LEFT;
        if (c[0] >  gw)     oc |= OC_RIGHT;
        if (c[1] < -gw)     oc |= OC_BOTTOM;
        if (c[1] >  gw)     oc |= OC_TOP;
        return oc;
    }

    template <typename DistFn>
    int ClipEdge(const ClipVertex* in, int n, ClipVertex* out, DistFn&& dist)
    {
        int m = 0;
        for (int i = 0; i < n; ++i)
        {
            const ClipVertex& A = in[i];
            const ClipVertex& B = in[(i + 1) % n];
            const float da = dist(A), db = dist(B);
            const bool aIn = da >= 0.f, bIn = db >= 0.f;
            if (aIn) out[m++] = A;
            if (aIn != bIn) out[m++] = LerpCV(A, B, da / (da - db));
        }
        return m;
    }

    // Sutherland–Hodgman, but only against the planes some vertex actually
    // violates (ocUnion). Returns the clipped vertex count (0 if culled).
    int ClipTriangle(const ClipVertex tri[3], uint32_t ocUnion, ClipVertex* out)
    {
        ClipVertex buf[2][12];   // 3 verts + up to 1 per plane * 6 planes = 9 max
        buf[0][0] = tri[0]; buf[0][1] = tri[1]; buf[0][2] = tri[2];
        int n = 3, src = 0;

        auto pass = [&](uint32_t bit, auto&& dist)
        {
            if ((ocUnion & bit) && n >= 3)
            {
                n = ClipEdge(buf[src], n, buf[src ^ 1], dist);
                src ^= 1;
            }
        };
        pass(OC_W,      [](const ClipVertex& v) { return v.c[3] - kMinW; });
        pass(OC_NEAR,   [](const ClipVertex& v) { return v.c[2] + v.c[3]; });
        pass(OC_LEFT,   [](const ClipVertex& v) { return kGuardBand * v.c[3] + v.c[0]; });
        pass(OC_RIGHT,  [](const ClipVertex& v) { return kGuardBand * v.c[3] - v.c[0]; });
        pass(OC_BOTTOM, [](const ClipVertex& v) { return kGuardBand * v.c[3] + v.c[1]; });
        pass(OC_TOP,    [](const ClipVertex& v) { return kGuardBand * v.c[3] - v.c[1]; });

        if (n < 3) return 0;
        for (int i = 0; i < n; ++i) out[i] = buf[src][i];
        return n;
    }
}

// ============================================================================
// Rasterization.
//   * 28.4 fixed-point edge functions, evaluated incrementally (adds per
//     pixel instead of full barycentric recomputation), with a watertight
//     fill rule — shared edges own their boundary pixels exactly once.
//   * Early-Z: only depth is interpolated before the depth test; attributes
//     and shading run only for surviving pixels.
//   * Perspective-correct interpolation: A/w and 1/w are interpolated with
//     screen-space barycentrics and A recovered per pixel. The old affine
//     path made textures swim on perspective-heavy triangles. (NDC depth is
//     affine in screen space, so the depth path is unchanged and exact.)
// ============================================================================
namespace
{
    struct ScreenVert
    {
        int32_t fx, fy;            // 28.4 fixed-point window coordinates
        float z;                   // NDC z, used directly for depth
        float invW;
        float uw, vw;              // u/w, v/w
        float nxw, nyw, nzw;       // world normal / w
        float wxw, wyw, wzw;       // world position / w
        float crw, cgw, cbw, caw;  // vertex colour / w
        float txw, tyw, tzw, tww;  // world tangent xyz and handedness / w
    };

    inline ScreenVert Project(const ClipVertex& v, float halfW, float halfH)
    {
        const float invW = 1.f / v.c[3];   // w >= kMinW is guaranteed after clipping
        ScreenVert s;
        s.fx   = (int32_t)std::lround((v.c[0] * invW + 1.f) * halfW * (float)kSubStep);
        s.fy   = (int32_t)std::lround((v.c[1] * invW + 1.f) * halfH * (float)kSubStep);
        s.z    = v.c[2] * invW;
        s.invW = invW;
        s.uw  = v.uv[0] * invW;  s.vw  = v.uv[1] * invW;
        s.nxw = v.wn[0] * invW;  s.nyw = v.wn[1] * invW;  s.nzw = v.wn[2] * invW;
        s.wxw = v.wp[0] * invW;  s.wyw = v.wp[1] * invW;  s.wzw = v.wp[2] * invW;
        s.crw = v.col[0] * invW; s.cgw = v.col[1] * invW; s.cbw = v.col[2] * invW; s.caw = v.col[3] * invW;
        s.txw = v.tan[0] * invW; s.tyw = v.tan[1] * invW; s.tzw = v.tan[2] * invW; s.tww = v.tan[3] * invW;
        return s;
    }

    struct RasterTarget
    {
        uint32_t* color;
        float*    depth;
        int       width, height;
    };

    // The fixed-function part of a draw's RenderState. Blending only for a draw that opts in (RenderState::softwareBlend)
    struct RasterState
    {
        bool     depthTest;
        bool     depthWrite;   // already false when depthTest is off, as in OpenGL
        CullMode cull;
        bool     wireframe;
        bool     blend = false;   // blend with `blendFunc` instead of writing the colour over what is there
        BlendFunc blendFunc{};
    };

    // One blend factor (BlendFactor) for a channel: `dstChannel` is the target's own value of that channel (DstColor)
    inline float BlendFactorValue(const BlendFactor factor, const float srcA, const float dstChannel)
    {
        switch (factor)
        {
        case BlendFactor::Zero: return 0.f;
        case BlendFactor::One: return 1.f;
        case BlendFactor::SrcAlpha: return srcA;
        case BlendFactor::OneMinusSrcAlpha: return 1.f - srcA;
        case BlendFactor::DstColor: return dstChannel;
        }
        return 0.f;
    }

    // `src` blended over `dst` (both packed RGBA8) with `func`, equation ADD, as a GPU blends into an RGBA8 target: the factors in
    // 0..1, the result clamped and rounded to 8 bits. Plain alpha blending of a fully opaque or fully transparent pixel is exact
    inline uint32_t BlendPacked(const uint32_t src, const uint32_t dst, const BlendFunc& func)
    {
        const uint32_t srcA8 = src >> 24;
        if (func.srcColor == BlendFactor::SrcAlpha && func.dstColor == BlendFactor::OneMinusSrcAlpha &&
            func.srcAlpha == BlendFactor::SrcAlpha && func.dstAlpha == BlendFactor::OneMinusSrcAlpha)
        {
            if (srcA8 == 0u) return dst;
        }
        const float s[4] = { float(src & 0xFFu) / 255.f, float((src >> 8) & 0xFFu) / 255.f,
                             float((src >> 16) & 0xFFu) / 255.f, float(srcA8) / 255.f };
        const float d[4] = { float(dst & 0xFFu) / 255.f, float((dst >> 8) & 0xFFu) / 255.f,
                             float((dst >> 16) & 0xFFu) / 255.f, float(dst >> 24) / 255.f };
        float o[4];
        for (int c = 0; c < 3; ++c)
            o[c] = s[c] * BlendFactorValue(func.srcColor, s[3], d[c]) + d[c] * BlendFactorValue(func.dstColor, s[3], d[c]);
        o[3] = s[3] * BlendFactorValue(func.srcAlpha, s[3], d[3]) + d[3] * BlendFactorValue(func.dstAlpha, s[3], d[3]);
        return PackRGBA(o[0], o[1], o[2], o[3]);
    }

    struct WireEdge
    {
        double dx, dy, originX, originY, band;
        bool Covers(double x, double y) const
        {
            return std::abs(dx * (y - originY) - dy * (x - originX)) <= band;
        }
    };

    // A clipped convex polygon, before fan triangulation. A thin fan wedge may be narrower than the
    // one-pixel boundary band, so every fan tests ALL polygon edges, including ones on another wedge.
    struct WireBoundary
    {
        std::array<WireEdge, 12> edges;
        int count = 0;
        bool Covers(int px, int py) const
        {
            const double x = double(px) * kSubStep + kSubHalf;
            const double y = double(py) * kSubStep + kSubHalf;
            for (int i = 0; i < count; ++i)
                if (edges[i].Covers(x, y)) return true;
            return false;
        }
    };

    // The text shader writes depth whenever the draw depth-tests, even in the Transparent queue (whose
    // state says no depth write): with no blending, an alpha-tested glyph is an opaque surface, and
    // writing its depth keeps anything drawn later behind it from covering it. See SWShaderType::Text.
    inline RasterState ToRasterState(const RenderState& s, const bool alphaTestedText, const bool wireframe)
    {
        RasterState rs{ s.depthTest, s.depthTest && (s.depthWrite || alphaTestedText), s.cull, wireframe };
        // An opted-in blended draw (RenderState::softwareBlend; never text, which stays alpha-tested) blends as on the GPU
        if (s.blend && s.softwareBlend && !alphaTestedText)
        {
            rs.blend = true;
            rs.blendFunc = BlendFuncFor(s.additive, s.variant);
        }
        return rs;
    }

    // The text shader's alpha test: the SDF edge (0.5, 128 in the atlas bytes) and, as OpenGL discards a
    // fragment below alpha 0.01, a colour that transparent draws nothing
    constexpr float kTextEdge     = 0.5f;
    constexpr float kTextMinAlpha = 0.01f;
    // Text effect pixels must be this much nearer than the depth already written to draw: coplanar glyph faces
    // differ from them only by rounding, and a face always wins over a neighbour's outline or shadow
    constexpr float kTextEffectDepthBias = 1e-5f;

    inline int64_t Orient(const ScreenVert& a, const ScreenVert& b, const ScreenVert& c)
    {
        return (int64_t)(b.fx - a.fx) * (c.fy - a.fy)
             - (int64_t)(b.fy - a.fy) * (c.fx - a.fx);
    }

    template <ShadeKind KIND>
    void RasterTri(const ScreenVert& sv0, const ScreenVert& sv1, const ScreenVert& sv2,
                   const RasterTarget& t, const RasterState& rs, const ResolvedMat& mat,
                   [[maybe_unused]] const LitState& lit, const WireBoundary* boundary)
    {
        const ScreenVert* A = &sv0;
        const ScreenVert* B = &sv1;
        const ScreenVert* C = &sv2;

        int64_t area2 = Orient(*A, *B, *C);   // 2x signed area; sign = winding
        if (area2 == 0) return;

        if (rs.cull != CullMode::None)
        {
            const bool front = kFrontFaceCCW ? (area2 > 0) : (area2 < 0);
            if (rs.cull == CullMode::Back ? !front : front) return;
        }
        if (area2 < 0) { std::swap(B, C); area2 = -area2; }   // canonicalize to CCW

        // Bounding box of covered pixel CENTERS (centers sit at px*16 + 8).
        const int32_t minFx = std::min({A->fx, B->fx, C->fx});
        const int32_t maxFx = std::max({A->fx, B->fx, C->fx});
        const int32_t minFy = std::min({A->fy, B->fy, C->fy});
        const int32_t maxFy = std::max({A->fy, B->fy, C->fy});

        int px0 = (minFx - kSubHalf + kSubStep - 1) >> kSubBits;   // ceil
        int px1 = (maxFx - kSubHalf) >> kSubBits;                  // floor
        int py0 = (minFy - kSubHalf + kSubStep - 1) >> kSubBits;
        int py1 = (maxFy - kSubHalf) >> kSubBits;

        px0 = std::max(px0, 0);
        py0 = std::max(py0, 0);
        px1 = std::min(px1, t.width  - 1);
        py1 = std::min(py1, t.height - 1);
        if (px0 > px1 || py0 > py1) return;

        // Edge setup. The fill-rule bias makes a shared edge belong to exactly
        // one of its two triangles, so adjacent triangles neither double-shade
        // nor leave cracks along shared edges.
        auto edgeSetup = [](const ScreenVert& a, const ScreenVert& b,
                            int64_t& stepX, int64_t& stepY, int64_t& bias)
        {
            const int32_t dx = b.fx - a.fx;
            const int32_t dy = b.fy - a.fy;
            stepX = -(int64_t)dy * kSubStep;   // per +1 pixel in x
            stepY =  (int64_t)dx * kSubStep;   // per +1 pixel in y
            const bool acceptsEq = (dy < 0) || (dy == 0 && dx > 0);
            bias = acceptsEq ? 0 : 1;
        };
        auto edgeAt = [](const ScreenVert& a, const ScreenVert& b, int64_t cx, int64_t cy)
        {
            return (int64_t)(b.fx - a.fx) * (cy - a.fy)
                 - (int64_t)(b.fy - a.fy) * (cx - a.fx);
        };

        int64_t s0x, s0y, b0, s1x, s1y, b1, s2x, s2y, b2;
        edgeSetup(*B, *C, s0x, s0y, b0);   // weight of A
        edgeSetup(*C, *A, s1x, s1y, b1);   // weight of B
        edgeSetup(*A, *B, s2x, s2y, b2);   // weight of C

        // An unbiased edge function is distance from its line times its length. A one-pixel inward band
        // reuses the triangle's clipping, top-left rule, interpolation and shading, and never writes its interior.
        // A clipped polygon uses its complete boundary below; a triangle needs only these three edge functions.
        const auto edgeBand = [](const ScreenVert& a, const ScreenVert& b)
        {
            return std::hypot(double(b.fx) - a.fx, double(b.fy) - a.fy) * kSubStep;
        };
        const double band0 = rs.wireframe && !boundary ? edgeBand(*B, *C) : 0.0;
        const double band1 = rs.wireframe && !boundary ? edgeBand(*C, *A) : 0.0;
        const double band2 = rs.wireframe && !boundary ? edgeBand(*A, *B) : 0.0;

        const int64_t cx0 = (int64_t)px0 * kSubStep + kSubHalf;
        const int64_t cy0 = (int64_t)py0 * kSubStep + kSubHalf;

        // Bias folded in: the inside test collapses to (e0|e1|e2) >= 0.
        int64_t r0 = edgeAt(*B, *C, cx0, cy0) - b0;
        int64_t r1 = edgeAt(*C, *A, cx0, cy0) - b1;
        int64_t r2 = edgeAt(*A, *B, cx0, cy0) - b2;

        const float invArea = 1.f / (float)area2;
        const float zA = A->z, zB = B->z, zC = C->z;

        for (int py = py0; py <= py1; ++py)
        {
            // Y-flip folded into the row base (row 0 = bottom of the screen).
            const size_t row = (size_t)(t.height - 1 - py) * (size_t)t.width;
            uint32_t* crow = t.color + row;
            float*    drow = t.depth + row;

            int64_t e0 = r0, e1 = r1, e2 = r2;

            for (int px = px0; px <= px1; ++px)
            {
                if ((e0 | e1 | e2) >= 0 && // sign-bit trick: inside iff none negative
                    (!rs.wireframe || (boundary ? boundary->Covers(px, py) :
                        e0 + b0 <= band0 || e1 + b1 <= band1 || e2 + b2 <= band2)))
                {
                    const float l0 = (float)(e0 + b0) * invArea;
                    const float l1 = (float)(e1 + b1) * invArea;
                    const float l2 = (float)(e2 + b2) * invArea;

                    // Early-Z: interpolate depth only; shade only survivors.
                    const float z = l0 * zA + l1 * zB + l2 * zC;
                    if (!rs.depthTest || z < drow[px])
                    {
                        uint32_t colOut = 0;
                        bool covered = true;   // cleared by an alpha test (text, or uAlphaCutoff)
                        // Cleared for text effect pixels (outline, shadow): they never write depth, so a
                        // coplanar glyph drawn later still draws its face over them
                        bool writesDepth = true;
                        if constexpr (KIND == ShadeKind::Lit || KIND == ShadeKind::Unlit)
                        {
                            const float iw = l0*A->invW + l1*B->invW + l2*C->invW;
                            const float rw = 1.f / iw;
                            const float u  = (l0*A->uw  + l1*B->uw  + l2*C->uw ) * rw;
                            const float v  = (l0*A->vw  + l1*B->vw  + l2*C->vw ) * rw;
                            PxColor vc{1.f, 1.f, 1.f, 1.f};
                            if (mat.vertexColor)
                            {
                                vc.r = (l0*A->crw + l1*B->crw + l2*C->crw) * rw;
                                vc.g = (l0*A->cgw + l1*B->cgw + l2*C->cgw) * rw;
                                vc.b = (l0*A->cbw + l1*B->cbw + l2*C->cbw) * rw;
                                vc.a = (l0*A->caw + l1*B->caw + l2*C->caw) * rw;
                            }
                            PxColor px{};
                            if constexpr (KIND == ShadeKind::Lit)
                            {
                                const float nx = (l0*A->nxw + l1*B->nxw + l2*C->nxw) * rw;
                                const float ny = (l0*A->nyw + l1*B->nyw + l2*C->nyw) * rw;
                                const float nz = (l0*A->nzw + l1*B->nzw + l2*C->nzw) * rw;
                                const float wx = (l0*A->wxw + l1*B->wxw + l2*C->wxw) * rw;
                                const float wy = (l0*A->wyw + l1*B->wyw + l2*C->wyw) * rw;
                                const float wz = (l0*A->wzw + l1*B->wzw + l2*C->wzw) * rw;
                                Tangent4 tangent{0.f, 0.f, 0.f, 1.f};
                                if (mat.normalTex)
                                {
                                    tangent.x = (l0*A->txw + l1*B->txw + l2*C->txw) * rw;
                                    tangent.y = (l0*A->tyw + l1*B->tyw + l2*C->tyw) * rw;
                                    tangent.z = (l0*A->tzw + l1*B->tzw + l2*C->tzw) * rw;
                                    tangent.w = (l0*A->tww + l1*B->tww + l2*C->tww) * rw;
                                }
                                px = ShadeLitPx(wx, wy, wz, nx, ny, nz, u, v, vc, tangent, mat, lit);
                            }
                            else
                            {
                                px = ShadeUnlitPx(u, v, vc, mat);
                            }
                            // The alpha test (uAlphaCutoff): skipped like a discarded fragment
                            covered = !(px.a < mat.alphaCutoff);
                            colOut = PackRGBA(px.r, px.g, px.b, px.a);
                        }
                        else if constexpr (KIND == ShadeKind::Text)
                        {
                            // Caller guarantees mat.tex != nullptr. The distance is tested first, so the
                            // colour is only interpolated for pixels inside the glyph.
                            const float iw = l0*A->invW + l1*B->invW + l2*C->invW;
                            const float rw = 1.f / iw;
                            const float u  = (l0*A->uw + l1*B->uw + l2*C->uw) * rw;
                            const float v  = (l0*A->vw + l1*B->vw + l2*C->vw) * rw;
                            if (!mat.textEffects)
                            {
                                covered = mat.tex->SampleFirstChannelBilinear(u, v) >= kTextEdge;
                                if (covered)
                                {
                                    const float r = mat.aR * (l0*A->crw + l1*B->crw + l2*C->crw) * rw;
                                    const float g = mat.aG * (l0*A->cgw + l1*B->cgw + l2*C->cgw) * rw;
                                    const float b = mat.aB * (l0*A->cbw + l1*B->cbw + l2*C->cbw) * rw;
                                    const float a = mat.aA * (l0*A->caw + l1*B->caw + l2*C->caw) * rw;
                                    covered = a >= kTextMinAlpha;
                                    colOut = PackRGBA(r, g, b, a);
                                }
                            }
                            else
                            {
                                // Effects, alpha-tested in layers from the top: the face where the distance
                                // reaches the edge, else the outline down to its outer edge, else the shadow
                                // where the shape (face plus outline) sampled at the offset covers. A layer too
                                // transparent to draw lets the one under it show.
                                covered = false;
                                const float sdf = mat.tex->SampleFirstChannelBilinear(u, v);
                                if (sdf >= kTextEdge)
                                {
                                    const float r = mat.aR * (l0*A->crw + l1*B->crw + l2*C->crw) * rw;
                                    const float g = mat.aG * (l0*A->cgw + l1*B->cgw + l2*C->cgw) * rw;
                                    const float b = mat.aB * (l0*A->cbw + l1*B->cbw + l2*C->cbw) * rw;
                                    const float a = mat.aA * (l0*A->caw + l1*B->caw + l2*C->caw) * rw;
                                    if (a >= kTextMinAlpha)
                                    {
                                        covered = true;
                                        colOut = PackRGBA(r, g, b, a);
                                    }
                                }
                                // Effect pixels yield to any face already drawn at (nearly) the same depth: a
                                // coplanar glyph's face wrote depth there, and rounding could otherwise let this
                                // glyph's outline or shadow pass the strict test by a hair and cover it
                                const bool effectPassesDepth = !rs.depthTest || z < drow[px] - kTextEffectDepthBias;
                                // The vertex alpha (UIText's per-character colour) fades the outline and the shadow
                                // with the face, as the GPU shaders multiply their alpha by it
                                const float vertexA = (l0*A->caw + l1*B->caw + l2*C->caw) * rw;
                                if (!covered && effectPassesDepth && mat.textOutline &&
                                    mat.textOutlineA * vertexA >= kTextMinAlpha && sdf >= mat.textOuterEdge)
                                {
                                    covered = true;
                                    writesDepth = false;
                                    colOut = mat.textOutlineColor;
                                }
                                if (!covered && effectPassesDepth && mat.textShadow &&
                                    mat.textShadowA * vertexA >= kTextMinAlpha &&
                                    mat.tex->SampleFirstChannelBilinear(u - mat.textShadowDU, v - mat.textShadowDV) >=
                                        mat.textOuterEdge)
                                {
                                    covered = true;
                                    writesDepth = false;
                                    colOut = mat.textShadowColor;
                                }
                            }
                        }
                        else
                        {
                            colOut = mat.flatColor;   // constant per draw — no interpolation at all
                        }
                        if (covered)
                        {
                            if (rs.depthWrite && writesDepth) drow[px] = z;
                            const uint32_t shaded = mat.effects
                                ? EffectsPacked(colOut, mat.dim, mat.tint, mat.tintCircle,
                                                (float)px + 0.5f, (float)py + 0.5f)
                                : colOut;
                            crow[px] = rs.blend ? BlendPacked(shaded, crow[px], rs.blendFunc) : shaded;
                        }
                    }
                }
                e0 += s0x; e1 += s1x; e2 += s2x;
            }
            r0 += s0y; r1 += s1y; r2 += s2y;
        }
    }
}

// ============================================================================
// Renderer
// ============================================================================

SoftwareRenderer::~SoftwareRenderer()
{
    // Members are destroyed after this body; the render thread mustn't still be reading them
    m_renderThread.Stop();
}

// The OpenGL present (a window's context, the blit texture and quad) is compiled only where a window can have one: the web
// has none (its page draws the frames it reads back), and leaving the path out keeps glad's loader and the blit out of the
// web player's wasm (build targets stage 7: about 160 KB raw, 34 KB brotli in the size profile)
#if defined(N2ENGINE_PLATFORM_WEB)
#define N2_SOFTWARE_GL_PRESENT 0
#else
#define N2_SOFTWARE_GL_PRESENT 1
#endif

#if N2_SOFTWARE_GL_PRESENT
namespace
{
    // glad takes a plain function pointer; the platform's lookup is a std::function, reached through this
    thread_local const std::function<void *(const char *)> *t_getProcAddress = nullptr;
    void *LoadGlFunction(const char *name) { return (*t_getProcAddress)(name); }
}
#endif

bool SoftwareRenderer::Initialize(const Common::Surface &surface, uint32_t width, uint32_t height)
{
    m_window = surface;
    // A window: the frame is presented through its OpenGL context (the platform's operations). Offscreen (headless, the
    // web) frames are only read back
    // A platform that takes the frame from the CPU (presentPixels) needs no OpenGL context at all
    if (m_window.HasWindow() && !m_window.presentPixels)
    {
#if N2_SOFTWARE_GL_PRESENT
        if (!m_window.makeContextCurrent || !m_window.getProcAddress)
        {
            return false;
        }
        m_window.makeContextCurrent();
        t_getProcAddress = &m_window.getProcAddress;
        const bool loaded = gladLoadGLLoader(reinterpret_cast<GLADloadproc>(&LoadGlFunction)) != 0;
        t_getProcAddress = nullptr;
        if (!loaded) return false;
#else
        return false; // no OpenGL present in this build: a window must take the pixels (presentPixels)
#endif
    }

    Resize(width, height);
#if N2_SOFTWARE_GL_PRESENT
    if (m_window.HasWindow() && !m_window.presentPixels)
    {
        // Headless (or a platform that takes the pixels) there is no context: no blit resources, and Present never calls GL
        if (!SetupBlitResources()) return false;
        m_glReady = true;
    }
#endif

    m_renderThread.Start();
    return true;
}

void SoftwareRenderer::Shutdown()
{
    EndLifetime(); // its resources are freed below, so holders must not use their handles again
    // Stop thread BEFORE tearing down GL/resources it might reference.
    m_renderThread.Stop();

    m_drawQueue.clear();
    m_frameOps.clear();
    m_renderTextures.clear();
    m_meshes.clear();
    m_textures.clear();
    m_materials.clear();
    m_shaders.clear();

#if N2_SOFTWARE_GL_PRESENT
    if (m_glReady)
    {
        glDeleteTextures(1, &m_blitTex);
        glDeleteVertexArrays(1, &m_blitVAO);
        glDeleteBuffers(1, &m_blitVBO);
        glDeleteProgram(m_blitProg);
        m_glReady = false;
    }
#endif
    m_blitTex = m_blitVAO = m_blitVBO = m_blitProg = 0;
    m_window = Common::Surface();
}

void SoftwareRenderer::Resize(uint32_t w, uint32_t h)
{
    // A frame in flight on the render thread writes these buffers: let it finish first.
    // (Returns at once when no frame is in flight or the thread isn't running.)
    m_renderThread.WaitForFrame();
    m_width = w;
    m_height = h;
    m_colorBuffer.assign(w * h, 0xFF000000);
    m_depthBuffer.assign(w * h, 1.0f);
#if N2_SOFTWARE_GL_PRESENT
    if (m_glReady && m_blitTex)
    {
        glBindTexture(GL_TEXTURE_2D, m_blitTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    }
#endif
}

void SoftwareRenderer::OnResize(int w, int h) { Resize((uint32_t)w, (uint32_t)h); }

void SoftwareRenderer::Clear(float r, float g, float b, float a)
{
    m_clearR = r;
    m_clearG = g;
    m_clearB = b;
    m_clearA = a;
}

void SoftwareRenderer::BeginFrame()
{
    m_drawQueue.clear();
    m_frameOps.clear();
    ResetRenderCounters();
}

void SoftwareRenderer::EndFrame()
{
    // The frame's draws were counted as they were recorded (RecordDraw), before any reordering
    PublishRenderCounters();
    // Snapshot everything the render thread needs. The queue is MOVED, not
    // copied (the old code deep-copied it every frame). Camera position and
    // clear color are now part of the snapshot too — previously specular
    // highlights could read a different frame's camera.
    auto queue = std::move(m_drawQueue);
    m_drawQueue.clear();   // moved-from -> guaranteed empty and reusable
    auto ops = std::move(m_frameOps);
    m_frameOps.clear();

    auto lighting = m_lighting;
    auto camPos   = m_cameraPos;
    const float cr = m_clearR, cg = m_clearG, cb = m_clearB, ca = m_clearA;

    m_renderThread.SubmitFrame({
        [this, queue = std::move(queue), ops = std::move(ops),
         lighting = std::move(lighting), camPos, cr, cg, cb, ca]() mutable
        {
            // The snapshot is passed down, never written back to members: the main thread may already be
            // setting the next frame's clear colour and lighting
            ClearBuffers(cr, cg, cb, ca);

            // Sort depth-writing draws front-to-back so early-Z rejects
            // occluded pixels before they're shaded — overdraw becomes nearly
            // free. Only runs of draws that depth-test and write depth move
            // (no blending exists, so their order can't change the image);
            // every other draw, such as the Transparent queue that follows
            // the opaque draws, keeps its submission position. See OrderDraws.
            // Text draws are keyed by the state they were submitted with
            // (Transparent: no depth write), not by the depth the text shader
            // writes anyway, so they too keep their position after the opaque
            // draws; see the DrawOrder.hpp note on text.
            std::vector<DrawOrderKey> keys(queue.size());
            for (size_t i = 0; i < queue.size(); ++i)
            {
                // Row-major model matrix: translation at [3], [7], [11].
                const DrawCommand& c = queue[i];
                const float dx = c.modelMatrix[3]  - camPos.x;
                const float dy = c.modelMatrix[7]  - camPos.y;
                const float dz = c.modelMatrix[11] - camPos.z;
                keys[i] = DrawOrderKey{ c.state, dx*dx + dy*dy + dz*dz };
            }

            // A post-process or capture (issue #445) splits the frame: the draws before it are ordered among
            // themselves and rasterized, then it runs, then the rest follows
            size_t segmentStart = 0;
            const auto rasterizeUpTo = [&](const size_t end)
            {
                const std::span<const DrawOrderKey> segment(keys.data() + segmentStart, end - segmentStart);
                for (const size_t index : OrderDraws(segment))
                {
                    const DrawCommand& cmd = queue[segmentStart + index];
                    RasterizeMesh(cmd.mesh, cmd.modelMatrix, cmd.view, cmd.proj, cmd.material, cmd.state, cmd.wireframe,
                                  cmd.firstIndex, cmd.indexCount, lighting, camPos);
                }
                segmentStart = end;
            };
            for (const FrameOp& op : ops)
            {
                rasterizeUpTo(std::clamp(op.drawIndex, segmentStart, queue.size()));
                if (op.captureTarget != nullptr)
                {
                    CopyColorTo(*op.captureTarget);
                }
                else
                {
                    // The colour buffer is stored top row first
                    Common::ApplyPostProcessCpu(m_colorBuffer.data(), static_cast<int>(m_width), static_cast<int>(m_height),
                                                op.settings, true);
                }
            }
            rasterizeUpTo(queue.size());

            // NOTE: GL upload stays in Present() — GL context lives on the main thread.
        }
    });
}

void SoftwareRenderer::Present()
{
    // Wait for the render thread to finish rasterizing into m_colorBuffer
    m_renderThread.WaitForFrame();

    // The platform copies the frame itself (Android's window buffer), bottom row first (Surface::presentPixels): the
    // colour buffer holds the top row first
    if (m_window.presentPixels)
    {
        m_presentRows.resize(m_colorBuffer.size());
        for (std::size_t y = 0; y < m_height; ++y)
        {
            std::copy_n(m_colorBuffer.data() + (m_height - 1 - y) * m_width, m_width, m_presentRows.data() + y * m_width);
        }
        m_window.presentPixels(reinterpret_cast<const std::uint8_t *>(m_presentRows.data()), static_cast<int>(m_width),
                               static_cast<int>(m_height));
        return;
    }

    // Headless: the frame stays in m_colorBuffer for ReadFramebuffer; there is nothing to show it on
    if (!m_glReady) return;
#if N2_SOFTWARE_GL_PRESENT

    // Upload CPU framebuffer to GL texture (main thread — context is current here)
    glBindTexture(GL_TEXTURE_2D, m_blitTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                    (GLsizei)m_width, (GLsizei)m_height,
                    GL_RGBA, GL_UNSIGNED_BYTE, m_colorBuffer.data());

    // The viewport keeps the size it had when the context was created: after a resize or maximize the quad would
    // still cover only that old region, with black around it. m_width/m_height follow the framebuffer size.
    glViewport(0, 0, (GLsizei)m_width, (GLsizei)m_height);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Draw fullscreen quad
    glDisable(GL_DEPTH_TEST);
    glUseProgram(m_blitProg);
    glBindVertexArray(m_blitVAO);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_blitTex);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);
    glEnable(GL_DEPTH_TEST);

    if (m_window.swapBuffers) m_window.swapBuffers();
#endif
}

bool SoftwareRenderer::SetVSync(const bool enabled)
{
    if (!m_glReady || !m_window.setSwapInterval)
    {
        return false;
    }
    m_window.setSwapInterval(enabled ? 1 : 0);
    return true;
}

IShader* SoftwareRenderer::CreateShaderProgram(const char *, const char *)
{
    auto shader = std::make_unique<SWShader>(SWShaderType::Unlit);
    IShader *raw = shader.get();
    m_shaders.push_back(std::move(shader));
    return raw;
}

void SoftwareRenderer::UseShaderProgram(IShader *) {} // no-op; shader chosen per-draw via material

bool SoftwareRenderer::DestroyShaderProgram(IShader *shader)
{
    if (shader == m_unlitShader.get() || shader == m_litShader.get() || shader == m_textShader.get())
    {
        return true;
    }

    const auto it = std::ranges::find_if(m_shaders, [shader](const auto &p) { return p.get() == shader; });
    if (it == m_shaders.end())
    {
        return false;
    }
    // No WaitForFrame: the frame in flight only has each draw's copy of its shader type (SWMaterialSnapshot)
    m_shaders.erase(it);
    return true;
}

bool SoftwareRenderer::IsValidShader(IShader *shader) const
{
    return shader && shader->IsValid();
}

IMesh* SoftwareRenderer::CreateMesh(const MeshData &d)
{
    auto mesh = std::make_unique<SWMesh>();
    mesh->SetData(d);
    IMesh *raw = mesh.get();
    m_meshes.push_back(std::move(mesh));
    return raw;
}

void SoftwareRenderer::DestroyMesh(IMesh *mesh)
{
    if (const auto it = std::ranges::find_if(m_meshes, [mesh](const auto &p) { return p.get() == mesh; });
        it != m_meshes.end())
    {
        // The frame in flight on the render thread may still be drawing this mesh: let it finish first.
        // (Returns at once when no frame is in flight.)
        m_renderThread.WaitForFrame();
        m_meshes.erase(it);
    }
}

bool SoftwareRenderer::UpdateMesh(IMesh *mesh, const MeshData &d)
{
    if (!mesh || d.vertices.empty())
    {
        return false;
    }

    const auto it = std::ranges::find_if(m_meshes, [mesh](const auto &p) { return p.get() == mesh; });
    if (it == m_meshes.end())
    {
        return false;
    }

    // A frame submitted by EndFrame rasterizes on the render thread until Present waits for it, and it
    // reads the mesh's vectors; let it finish first. (Returns at once when no frame is in flight.)
    m_renderThread.WaitForFrame();

    (*it)->SetData(d);
    return true;
}

ITexture* SoftwareRenderer::CreateTexture(const uint8_t *data, uint32_t w, uint32_t h, uint32_t ch)
{
    return CreateTexture(data, w, h, ch, TextureOptions::Default());
}

ITexture* SoftwareRenderer::CreateTexture(const uint8_t *data, uint32_t w, uint32_t h, uint32_t ch,
                                          const TextureOptions &options)
{
    if (!data || w == 0 || h == 0 || ch == 0)
    {
        return nullptr;
    }

    auto tex = std::make_unique<SWTexture>();
    tex->width = w;
    tex->height = h;
    tex->channels = ch;
    tex->options = options;
    tex->data.assign(data, data + static_cast<size_t>(w) * h * ch);
    ITexture *raw = tex.get();
    m_textures.push_back(std::move(tex));
    return raw;
}

void SoftwareRenderer::DestroyTexture(ITexture *texture)
{
    if (const auto it = std::ranges::find_if(m_textures, [texture](const auto &p) { return p.get() == texture; });
        it != m_textures.end())
    {
        // The frame in flight on the render thread may still be sampling this texture: let it finish first.
        // (Returns at once when no frame is in flight.)
        m_renderThread.WaitForFrame();
        std::erase(m_renderTextures, texture);
        m_textures.erase(it);
    }
}

IMaterial* SoftwareRenderer::CreateMaterial(IShader *shader)
{
    auto mat = std::make_unique<SWMaterial>(shader);
    IMaterial *raw = mat.get();
    m_materials.push_back(std::move(mat));
    return raw;
}

IMaterial* SoftwareRenderer::CreateMaterial(IShader *shader, ITexture *texture)
{
    auto mat = std::make_unique<SWMaterial>(shader, texture);
    IMaterial *raw = mat.get();
    m_materials.push_back(std::move(mat));
    return raw;
}

void SoftwareRenderer::DestroyMaterial(IMaterial *material)
{
    if (const auto it = std::ranges::find_if(m_materials, [material](const auto &p) { return p.get() == material; });
        it != m_materials.end())
    {
        // No WaitForFrame: the frame in flight shades from each draw's copy (SWMaterialSnapshot), not from this
        m_materials.erase(it);
    }
}

void SoftwareRenderer::SetViewProjection(const float *view, const float *proj)
{
    memcpy(m_view, view, 64);
    memcpy(m_proj, proj, 64);
}

void SoftwareRenderer::UpdateSceneLighting(const SceneLightingData &lighting, const N2Engine::Math::Vector3 &camPos)
{
    m_lighting = lighting;
    m_cameraPos = camPos;
}

void SoftwareRenderer::DrawMesh(IMesh* mesh, const float* modelMatrix, IMaterial* material,
                                const RenderState& state)
{
    // The whole mesh, as it is when the frame rasterizes
    RecordDraw(mesh, modelMatrix, material, state, 0, std::numeric_limits<uint32_t>::max());
}

void SoftwareRenderer::DrawMesh(IMesh* mesh, const float* modelMatrix, IMaterial* material,
                                const RenderState& state, const IndexRange& range)
{
    if (range.count == 0) return;
    RecordDraw(mesh, modelMatrix, material, state, range.first, range.count);
}

void SoftwareRenderer::RecordDraw(IMesh* mesh, const float* modelMatrix, IMaterial* material,
                                  const RenderState& state, const uint32_t firstIndex, const uint32_t indexCount)
{
    // Just record — don't rasterize yet
    auto* swMesh = dynamic_cast<SWMesh*>(mesh);
    auto* swMat  = dynamic_cast<SWMaterial*>(material);
    if (!swMesh || !swMat) return;
    // Copied now, on the main thread: a change to the material after this call affects later draws only,
    // as OpenGL applies uniforms when the draw is submitted
    RecordDraw(swMesh, modelMatrix, SnapshotMaterial(*swMat), state, firstIndex, indexCount);
}

void SoftwareRenderer::DrawMeshInstanced(IMesh* mesh, const std::span<const MeshInstance> instances, IMaterial* material,
                                         const RenderState& state, const IndexRange& range)
{
    auto* swMesh = dynamic_cast<SWMesh*>(mesh);
    auto* swMat  = dynamic_cast<SWMaterial*>(material);
    if (!swMesh || !swMat || range.count == 0) return;

    const SWMaterialSnapshot shared = SnapshotMaterial(*swMat);
    for (const MeshInstance& instance : instances)
    {
        float model[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
        std::copy_n(instance.model, 12, model);
        SWMaterialSnapshot own = shared;
        if (own.shader != SWShaderType::Text)
        {
            for (size_t i = 0; i < 4; ++i) own.albedo[i] *= instance.color[i];
        }
        RecordDraw(swMesh, model, own, state, range.first, range.count);
    }
}

void SoftwareRenderer::RecordDraw(SWMesh* swMesh, const float* modelMatrix, const SWMaterialSnapshot& material,
                                  const RenderState& state, const uint32_t firstIndex, const uint32_t indexCount)
{
    DrawCommand cmd;
    cmd.mesh = swMesh;
    cmd.material = material;
    // With the frame's stage dim (SetStageDim) and screen tint (SetScreenTint) as they are now: the draw keeps them however
    // the queue is reordered
    cmd.state = WithFrameModifiers(state);
    cmd.wireframe = m_wireframe;
    memcpy(cmd.modelMatrix, modelMatrix, 64);
    memcpy(cmd.view, m_view, 64);
    memcpy(cmd.proj, m_proj, 64);
    cmd.firstIndex = firstIndex;
    cmd.indexCount = indexCount;
    m_drawQueue.push_back(cmd);

    // The frame's counters: the indices this draw covers, clipped to the mesh as the rasterizer clips them
    const auto meshIndices = static_cast<uint32_t>(swMesh->indices.size());
    const uint32_t drawnIndices = firstIndex >= meshIndices ? 0u : std::min(indexCount, meshIndices - firstIndex);
    if (drawnIndices > 0)
    {
        NoteDraw(drawnIndices, static_cast<uint32_t>(swMesh->vertices.size()));
    }
}

void SoftwareRenderer::DrawObjects(const std::vector<RenderObject> &objects)
{
    for (const auto &obj : objects)
        DrawMesh(obj.mesh, obj.transform.model, obj.material, obj.state);
}

void SoftwareRenderer::ReadFramebuffer(uint8_t *buffer, int width, int height) const
{
    // The frame EndFrame submitted is still being written until the render thread finishes it
    m_renderThread.WaitForFrame();
    if (!buffer || width <= 0 || height <= 0 || m_width == 0 || m_height == 0) return;

    // Nearest-neighbour downsample/copy into the caller's buffer (RGBA8), bottom row first: the colour
    // buffer is stored top row first, so rows are flipped, giving glReadPixels' row order
    for (int y = 0; y < height; ++y)
    {
        int sy = (int)((float)y / (float)height * (float)m_height);
        sy = std::clamp(sy, 0, (int)m_height - 1);
        const uint32_t* srcRow = m_colorBuffer.data() + (size_t)(m_height - 1 - sy) * m_width; // flip Y
        uint8_t* dstRow = buffer + (size_t)y * width * 4;

        for (int x = 0; x < width; ++x)
        {
            int sx = (int)((float)x / (float)width * (float)m_width);
            sx = std::clamp(sx, 0, (int)m_width - 1);

            const uint32_t packed = srcRow[sx];
            uint8_t *dst = dstRow + (size_t)x * 4;
            dst[0] = (packed >> 0) & 0xFF; // R
            dst[1] = (packed >> 8) & 0xFF; // G
            dst[2] = (packed >> 16) & 0xFF; // B
            dst[3] = (packed >> 24) & 0xFF; // A
        }
    }
}

void SoftwareRenderer::ClearBuffers(const float clearR, const float clearG, const float clearB, const float clearA)
{
    auto r = (uint8_t)(clearR * 255);
    auto g = (uint8_t)(clearG * 255);
    auto b = (uint8_t)(clearB * 255);
    auto a = (uint8_t)(clearA * 255);
    uint32_t bg = ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | r;
    std::fill(m_colorBuffer.begin(), m_colorBuffer.end(), bg);
    std::fill(m_depthBuffer.begin(), m_depthBuffer.end(), 1.0f);
}

// Kept for external callers / debug draws. The raster path no longer uses it —
// the inner loop writes rows directly with the Y flip folded into the row base.
void SoftwareRenderer::SetPixel(int x, int y, float depth, uint32_t color)
{
    if (x < 0 || y < 0 || (uint32_t)x >= m_width || (uint32_t)y >= m_height) return;
    int fy = (int)m_height - 1 - y;
    size_t idx = (size_t)fy * m_width + x;
    if (depth < m_depthBuffer[idx])
    {
        m_depthBuffer[idx] = depth;
        m_colorBuffer[idx] = color;
    }
}

void SoftwareRenderer::RasterizeMesh(SWMesh* mesh, const float* modelMatrix, const float* view, const float* proj,
                                     const SWMaterialSnapshot& material, const RenderState& state, const bool wireframe,
                                     const uint32_t firstIndex, const uint32_t indexCount,
                                     const SceneLightingData& lighting, const N2Engine::Math::Vector3& cameraPos)
{
    if (!mesh || !mesh->IsValid()) return;
    if (m_width == 0 || m_height == 0) return;

    // The indices to draw, clipped to the mesh as it is now
    const size_t totalIndices = mesh->indices.size();
    if (firstIndex >= totalIndices) return;
    const size_t endIndex = std::min<size_t>(totalIndices, (size_t)firstIndex + (size_t)indexCount);

    float mv[16], mvp[16];
    Mul4x4(view, modelMatrix, mv);
    Mul4x4(proj, mv, mvp);

    // Everything the pixel loop needs, resolved ONCE per draw. The old path
    // paid string-keyed uniform lookups and dynamic_casts per pixel.
    ResolvedMat rm = ResolveMaterial(material);
    // The prefab stage's dim travels in the draw's own state (recorded at DrawMesh, so a reordered draw keeps it)
    rm.dim = state.dim;
    // The screen tint travels the same way; its circle is placed in this frame's pixels now, once per draw
    if (state.tint.IsActive())
    {
        rm.tint = state.tint;
        rm.tintCircle = state.tint.InPixels((float)m_width, (float)m_height, false);
    }
    rm.effects = rm.dim > 0.f || rm.tint.IsActive();
    // Vertex colour only matters when some vertex isn't white (see ResolvedMat::vertexColor)
    rm.vertexColor = mesh->hasVertexColors; // found once per CreateMesh/UpdateMesh, not per draw
    const ShadeKind kind = rm.Kind();
    // Text without an atlas has no distance to test, so nothing is covered (as on OpenGL, where an
    // unbound sampler reads 0, below the edge)
    if (kind == ShadeKind::Text && !rm.tex) return;
    // A flat colour below the alpha cutoff is discarded everywhere
    if (kind == ShadeKind::Flat && rm.aA < rm.alphaCutoff) return;

    LitState lit;
    if (rm.lit)
        PrepareLighting(lighting, cameraPos, lit);   // normalize lights once, not per pixel

    // The sign of the model matrix's upper 3x3 determinant: a mirroring matrix reverses the bitangent
    const float handedness =
        (modelMatrix[0] * (modelMatrix[5] * modelMatrix[10] - modelMatrix[6] * modelMatrix[9]) -
         modelMatrix[1] * (modelMatrix[4] * modelMatrix[10] - modelMatrix[6] * modelMatrix[8]) +
         modelMatrix[2] * (modelMatrix[4] * modelMatrix[9] - modelMatrix[5] * modelMatrix[8])) < 0.f ? -1.f : 1.f;

    const RasterTarget target{ m_colorBuffer.data(), m_depthBuffer.data(),
                               (int)m_width, (int)m_height };
    const RasterState rs = ToRasterState(state, kind == ShadeKind::Text, wireframe);
    const float halfW = 0.5f * (float)m_width;
    const float halfH = 0.5f * (float)m_height;

    const auto& verts   = mesh->vertices;
    const auto& indices = mesh->indices;

    // Transform each unique vertex ONCE. The old path re-transformed per
    // index — up to ~6x per vertex on typical meshes. Scratch is reused
    // across draw calls (single render thread; thread_local for safety).
    struct XfVert { ClipVertex cv; ScreenVert sv; uint32_t oc; };
    static thread_local std::vector<XfVert> s_xf;
    s_xf.resize(verts.size());

    for (size_t i = 0; i < verts.size(); ++i)
    {
        const auto& v = verts[i];
        XfVert& x = s_xf[i];

        TransformPoint(mvp, v.position, x.cv.c);

        float wp4[4];
        TransformPoint(modelMatrix, v.position, wp4);
        x.cv.wp[0] = wp4[0]; x.cv.wp[1] = wp4[1]; x.cv.wp[2] = wp4[2];

        TransformNormal(modelMatrix, v.normal, x.cv.wn);

        x.cv.uv[0] = v.texCoord[0];
        x.cv.uv[1] = v.texCoord[1];

        x.cv.col[0] = v.color[0];
        x.cv.col[1] = v.color[1];
        x.cv.col[2] = v.color[2];
        x.cv.col[3] = v.color[3];

        if (rm.normalTex)
        {
            // A direction by the model matrix's upper 3x3, as the OpenGL vertex shader does (a vertex with no tangent,
            // xyz = 0, stays 0); a mirroring model matrix flips the handedness
            x.cv.tan[0] = modelMatrix[0] * v.tangent[0] + modelMatrix[1] * v.tangent[1] + modelMatrix[2] * v.tangent[2];
            x.cv.tan[1] = modelMatrix[4] * v.tangent[0] + modelMatrix[5] * v.tangent[1] + modelMatrix[6] * v.tangent[2];
            x.cv.tan[2] = modelMatrix[8] * v.tangent[0] + modelMatrix[9] * v.tangent[1] + modelMatrix[10] * v.tangent[2];
            x.cv.tan[3] = v.tangent[3] * handedness;
            // Unit length in world space (zero, no tangent, stays zero), whatever the model's scale
            const float tl = std::sqrt(x.cv.tan[0]*x.cv.tan[0] + x.cv.tan[1]*x.cv.tan[1] + x.cv.tan[2]*x.cv.tan[2]);
            if (tl > 0.f && std::isfinite(tl))
            {
                x.cv.tan[0] /= tl; x.cv.tan[1] /= tl; x.cv.tan[2] /= tl;
            }
            else
            {
                x.cv.tan[0] = x.cv.tan[1] = x.cv.tan[2] = 0.f;
            }
        }
        else
        {
            x.cv.tan[0] = x.cv.tan[1] = x.cv.tan[2] = 0.f;
            x.cv.tan[3] = 1.f;
        }

        x.oc = Outcode(x.cv.c);
        if (x.oc == 0)
            x.sv = Project(x.cv, halfW, halfH);   // project once; reused by every triangle sharing it
    }

    auto raster = [&](const ScreenVert& a, const ScreenVert& b, const ScreenVert& c, const WireBoundary* boundary = nullptr)
    {
        switch (kind)
        {
        case ShadeKind::Lit:   RasterTri<ShadeKind::Lit  >(a, b, c, target, rs, rm, lit, boundary); break;
        case ShadeKind::Text:  RasterTri<ShadeKind::Text >(a, b, c, target, rs, rm, lit, boundary); break;
        case ShadeKind::Unlit: RasterTri<ShadeKind::Unlit>(a, b, c, target, rs, rm, lit, boundary); break;
        case ShadeKind::Flat:  RasterTri<ShadeKind::Flat >(a, b, c, target, rs, rm, lit, boundary); break;
        }
    };

    for (size_t i = firstIndex; i + 2 < endIndex; i += 3)
    {
        const XfVert& v0 = s_xf[indices[i + 0]];
        const XfVert& v1 = s_xf[indices[i + 1]];
        const XfVert& v2 = s_xf[indices[i + 2]];

        if (v0.oc & v1.oc & v2.oc) continue;            // all outside one plane — trivial reject

        const uint32_t ocUnion = v0.oc | v1.oc | v2.oc;
        if (ocUnion == 0)                               // fully inside — no clipping needed
        {
            raster(v0.sv, v1.sv, v2.sv);
            continue;
        }

        const ClipVertex tri[3] = { v0.cv, v1.cv, v2.cv };
        ClipVertex poly[12];
        const int n = ClipTriangle(tri, ocUnion, poly);

        ScreenVert sv[12];
        for (int k = 0; k < n; ++k) sv[k] = Project(poly[k], halfW, halfH);
        WireBoundary boundary;
        if (wireframe)
        {
            for (int k = 0; k < n; ++k)
            {
                const auto& a = sv[k]; const auto& b = sv[(k + 1) % n];
                const double dx = double(b.fx) - a.fx, dy = double(b.fy) - a.fy;
                // Quantization may collapse an edge. It has no line and must not cover the entire polygon.
                if (dx != 0.0 || dy != 0.0)
                    boundary.edges[boundary.count++] = WireEdge{dx, dy, double(a.fx), double(a.fy), std::hypot(dx, dy) * kSubStep};
            }
        }
        for (int k = 1; k + 1 < n; ++k)                 // fan-triangulate
            raster(sv[0], sv[k], sv[k + 1], wireframe ? &boundary : nullptr);
    }
}

void SoftwareRenderer::Mul4x4(const float *a, const float *b, float *out) const
{
    // Row-major: out[r,c] = sum_k a[r,k] * b[k,c]
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
        {
            float s = 0.f;
            for (int k = 0; k < 4; ++k)
                s += a[r * 4 + k] * b[k * 4 + c];
            out[r * 4 + c] = s;
        }
}

void SoftwareRenderer::TransformPoint(const float *m, const float *in3, float *out4) const
{
    // Row-major: first row is m[0..3]
    out4[0] = m[ 0] * in3[0] + m[ 1] * in3[1] + m[ 2] * in3[2] + m[ 3];
    out4[1] = m[ 4] * in3[0] + m[ 5] * in3[1] + m[ 6] * in3[2] + m[ 7];
    out4[2] = m[ 8] * in3[0] + m[ 9] * in3[1] + m[10] * in3[2] + m[11];
    out4[3] = m[12] * in3[0] + m[13] * in3[1] + m[14] * in3[2] + m[15];
}

void SoftwareRenderer::TransformNormal(const float *model, const float *n, float *out) const
{
    // Upper-left 3x3, row-major. (No inverse-transpose — only valid for uniform scale.)
    out[0] = model[ 0] * n[0] + model[ 1] * n[1] + model[ 2] * n[2];
    out[1] = model[ 4] * n[0] + model[ 5] * n[1] + model[ 6] * n[2];
    out[2] = model[ 8] * n[0] + model[ 9] * n[1] + model[10] * n[2];
    float len = std::sqrt(out[0] * out[0] + out[1] * out[1] + out[2] * out[2]);
    if (len > 1e-6f)
    {
        out[0] /= len;
        out[1] /= len;
        out[2] /= len;
    }
}

#if N2_SOFTWARE_GL_PRESENT
bool SoftwareRenderer::SetupBlitResources()
{
    // Fullscreen quad — pos (xy) + uv
    constexpr float q[] = {
        -1, -1, 0, 1, 1, -1, 1, 1, 1, 1, 1, 0,
        -1, -1, 0, 1, 1, 1, 1, 0, -1, 1, 0, 0
    };
    glGenVertexArrays(1, &m_blitVAO);
    glGenBuffers(1, &m_blitVBO);
    glBindVertexArray(m_blitVAO);
    glBindBuffer(GL_ARRAY_BUFFER, m_blitVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    glBindVertexArray(0);

    glGenTextures(1, &m_blitTex);
    glBindTexture(GL_TEXTURE_2D, m_blitTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m_width, m_height, 0,
                 GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    const char *vs = R"(
#version 330 core
layout(location=0) in vec2 aPos;
layout(location=1) in vec2 aUV;
out vec2 vUV;
void main(){ vUV=aUV; gl_Position=vec4(aPos,0,1); })";

    const char *fs = R"(
#version 330 core
in vec2 vUV; out vec4 frag;
uniform sampler2D uTex;
void main(){ frag = texture(uTex, vUV); })";

    auto compile = [](GLenum t, const char *src)
    {
        GLuint s = glCreateShader(t);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        return s;
    };
    GLuint sv = compile(GL_VERTEX_SHADER, vs);
    GLuint sf = compile(GL_FRAGMENT_SHADER, fs);
    m_blitProg = glCreateProgram();
    glAttachShader(m_blitProg, sv);
    glAttachShader(m_blitProg, sf);
    glLinkProgram(m_blitProg);
    glDeleteShader(sv);
    glDeleteShader(sf);
    glUseProgram(m_blitProg);
    glUniform1i(glGetUniformLocation(m_blitProg, "uTex"), 0);

    return true;
}
#endif

void SoftwareRenderer::SetWireframe(bool e) { m_wireframe = e; }

// ---------------------------------------------------------------------------------------------------------------------
// Post-processing and render textures (issue #445)
// ---------------------------------------------------------------------------------------------------------------------

void SoftwareRenderer::ApplyPostProcess(const Common::PostProcessSettings &settings)
{
    const Common::PostProcessSettings sanitized = Common::PostProcessSettings::Sanitized(settings);
    if (!sanitized.IsActive())
    {
        return;
    }
    m_frameOps.push_back(FrameOp{m_drawQueue.size(), nullptr, sanitized});
}

ITexture* SoftwareRenderer::CreateRenderTexture(const uint32_t width, const uint32_t height)
{
    if (width == 0 || height == 0 || width > Common::MaxRenderTextureSize || height > Common::MaxRenderTextureSize)
    {
        return nullptr;
    }
    const std::vector<uint8_t> pixels(static_cast<size_t>(width) * height * 4, 0);
    ITexture *texture = CreateTexture(pixels.data(), width, height, 4, Common::RenderTextureOptions());
    if (texture != nullptr)
    {
        m_renderTextures.push_back(texture);
    }
    return texture;
}

bool SoftwareRenderer::CaptureFrame(ITexture *target)
{
    if (target == nullptr || std::ranges::find(m_renderTextures, target) == m_renderTextures.end())
    {
        return false;
    }
    m_frameOps.push_back(FrameOp{m_drawQueue.size(), static_cast<SWTexture *>(target), {}});
    return true;
}

void SoftwareRenderer::CopyColorTo(SWTexture &target) const
{
    if (m_width == 0 || m_height == 0 || target.channels != 4 || target.width == 0 || target.height == 0 ||
        target.data.size() != static_cast<size_t>(target.width) * target.height * 4)
    {
        return;
    }
    // The colour buffer is stored top row first; the texture's first row is the bottom of the picture (v = 0)
    for (uint32_t y = 0; y < target.height; ++y)
    {
        const uint32_t sourceRowFromBottom =
            std::min(static_cast<uint32_t>((static_cast<uint64_t>(y) * m_height + m_height / 2) / target.height), m_height - 1);
        const uint32_t *sourceRow = m_colorBuffer.data() + static_cast<size_t>(m_height - 1 - sourceRowFromBottom) * m_width;
        uint8_t *out = target.data.data() + static_cast<size_t>(y) * target.width * 4;
        for (uint32_t x = 0; x < target.width; ++x)
        {
            const uint32_t sx =
                std::min(static_cast<uint32_t>((static_cast<uint64_t>(x) * m_width + m_width / 2) / target.width), m_width - 1);
            const uint32_t packed = sourceRow[sx];
            out[x * 4 + 0] = static_cast<uint8_t>(packed & 0xFFu);
            out[x * 4 + 1] = static_cast<uint8_t>((packed >> 8) & 0xFFu);
            out[x * 4 + 2] = static_cast<uint8_t>((packed >> 16) & 0xFFu);
            out[x * 4 + 3] = 255;
        }
    }
}
