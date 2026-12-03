#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "LuaComponentBindingsInternal.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/common/Color.hpp"
#include "engine/example/renderers/CubeRenderer.hpp"
#include "engine/example/renderers/QuadRenderer.hpp"
#include "engine/example/renderers/SphereRenderer.hpp"
#include "engine/rendering/Light.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/MeshRenderer.hpp"
#include "engine/rendering/RenderTexture.hpp"
#include "engine/rendering/Shader.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/rendering/TextRenderer.hpp"
#include "engine/rendering/Texture.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/text/Font.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        /// "Directional", "Point" or "Spot"; anything else is an error naming `caller`
        Rendering::LightType ParseLightType(const std::string &name, const std::string_view caller)
        {
            if (name == "Directional") return Rendering::LightType::Directional;
            if (name == "Point") return Rendering::LightType::Point;
            if (name == "Spot") return Rendering::LightType::Spot;
            throw std::runtime_error(
                std::format("{}: unknown light type '{}'. Expected Directional, Point or Spot", caller, name));
        }

        std::string LightTypeName(const Rendering::LightType type)
        {
            switch (type)
            {
            case Rendering::LightType::Point: return "Point";
            case Rendering::LightType::Spot: return "Spot";
            case Rendering::LightType::Directional:
            default: return "Directional";
            }
        }

        /// A material slot's index from Lua (1-based) as a 0-based index; raises a Lua error below 1
        std::size_t MaterialSlot(const std::int64_t index, const std::string_view caller)
        {
            if (index < 1)
            {
                throw std::runtime_error(std::format("{}: material slots count from 1, got {}", caller, index));
            }
            return static_cast<std::size_t>(index - 1);
        }

        /// The Lua methods every built-in shape has, on its handle type
        template <typename Ref>
        auto ShapeSetMaterial()
        {
            // A .mat file, e.g. "res://materials/crate.mat"; nil goes back to unlit in the shape's colour
            return [](const Ref &c, sol::optional<std::string> path)
            {
                const auto shape = c.Pin();
                if (!path)
                {
                    shape->SetMaterial(nullptr);
                    return;
                }
                shape->SetMaterial(LoadMaterialOrThrow(*path, "SetMaterial"));
            };
        }

        template <typename Ref>
        auto ShapeGetMaterial()
        {
            return [](const Ref &c) { return MaterialPathOrNil(c.Pin()->GetMaterial()); };
        }

        template <typename Ref>
        auto ShapeGetMaterialInstance()
        {
            return [](const Ref &c, sol::this_state state)
            {
                const auto shape = c.Pin();
                // The shape keeps drawing with the clone its handle put in; the handle holds the shape's own pointer weakly through the
                // component ref, so it never keeps the object alive
                return MaterialInstanceFor(state, shape->GetMaterial(),
                                           [c](std::shared_ptr<Rendering::Material> clone) { c.Pin()->SetMaterial(std::move(clone)); });
            };
        }
    }

    void BindRendererComponents(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();

        using CubeRendererRef = ComponentRef<Example::CubeRenderer>;
        BindComponentType<Example::CubeRenderer>(
            lua, "CubeRenderer",
            "SetColor", Forward<CubeRendererRef, &Example::CubeRenderer::SetColor>(),
            "GetColor", Forward<CubeRendererRef, &Example::CubeRenderer::GetColor>(),
            "SetSize", Forward<CubeRendererRef, &Example::CubeRenderer::SetSize>(),
            "GetSize", Forward<CubeRendererRef, &Example::CubeRenderer::GetSize>(),
            "GetMaterialInstance", ShapeGetMaterialInstance<CubeRendererRef>(),
            "SetMaterial", ShapeSetMaterial<CubeRendererRef>(),
            "GetMaterial", ShapeGetMaterial<CubeRendererRef>()
        );

        using SphereRendererRef = ComponentRef<Example::SphereRenderer>;
        BindComponentType<Example::SphereRenderer>(
            lua, "SphereRenderer",
            "SetColor", Forward<SphereRendererRef, &Example::SphereRenderer::SetColor>(),
            "GetColor", Forward<SphereRendererRef, &Example::SphereRenderer::GetColor>(),
            "SetRadius", Forward<SphereRendererRef, &Example::SphereRenderer::SetRadius>(),
            "GetRadius", Forward<SphereRendererRef, &Example::SphereRenderer::GetRadius>(),
            "SetSubdivision", Forward<SphereRendererRef, &Example::SphereRenderer::SetSubdivision>(),
            "GetMaterialInstance", ShapeGetMaterialInstance<SphereRendererRef>(),
            "SetMaterial", ShapeSetMaterial<SphereRendererRef>(),
            "GetMaterial", ShapeGetMaterial<SphereRendererRef>()
        );

        using QuadRendererRef = ComponentRef<Example::QuadRenderer>;
        BindComponentType<Example::QuadRenderer>(
            lua, "QuadRenderer",
            "SetColor", Forward<QuadRendererRef, &Example::QuadRenderer::SetColor>(),
            "GetColor", Forward<QuadRendererRef, &Example::QuadRenderer::GetColor>(),
            "SetSize", Forward<QuadRendererRef, &Example::QuadRenderer::SetSize>(),
            "GetSize", Forward<QuadRendererRef, &Example::QuadRenderer::GetSize>(),
            "GetMaterialInstance", ShapeGetMaterialInstance<QuadRendererRef>(),
            "SetMaterial", ShapeSetMaterial<QuadRendererRef>(),
            "GetMaterial", ShapeGetMaterial<QuadRendererRef>()
        );

        // ===== Sprite2D (docs/sprite2d.html) =====
        lua.new_enum("Sprite2DShape",
            "Rect", Rendering::Shape2D::Rect,
            "Triangle", Rendering::Shape2D::Triangle,
            "Circle", Rendering::Shape2D::Circle,
            "RegularPolygon", Rendering::Shape2D::RegularPolygon,
            "Polygon", Rendering::Shape2D::Polygon
        );
        using Sprite2DRef = ComponentRef<Rendering::Sprite2D>;
        BindComponentType<Rendering::Sprite2D>(
            lua, "Sprite2D",
            "SetShape", Forward<Sprite2DRef, &Rendering::Sprite2D::SetShape>(),
            "GetShape", Forward<Sprite2DRef, &Rendering::Sprite2D::GetShape>(),
            // A user shader (a .n2shader path) for this sprite, nil for the built-in one; the shader's parameters are set on the
            // MaterialInstance of GetMaterialInstance (nil without a shader). Runtime only: not saved in the scene
            "SetShader", [](const Sprite2DRef &ref, const sol::optional<std::string> path)
            { ref.Pin()->SetShader(path ? LoadShaderOrThrow(*path, "Sprite2D:SetShader") : nullptr); },
            "GetShader", [](const Sprite2DRef &ref) -> sol::optional<std::string>
            {
                const auto &shader = ref.Pin()->GetShader();
                return shader ? sol::optional<std::string>(ShaderPathForLua(*shader)) : sol::nullopt;
            },
            "GetMaterialInstance", [](const Sprite2DRef &ref, const sol::this_state state)
            { return PrivateMaterialInstance(state, ref.Pin()->GetShaderMaterial()); },
            "SetSize", Forward<Sprite2DRef, &Rendering::Sprite2D::SetSize>(),
            "GetSize", Forward<Sprite2DRef, &Rendering::Sprite2D::GetSize>(),
            "SetSides", Forward<Sprite2DRef, &Rendering::Sprite2D::SetSides>(),
            "GetSides", Forward<Sprite2DRef, &Rendering::Sprite2D::GetSides>(),
            // An array of Vector2 in, a new array of Vector2 out
            "SetVertices", [](const Sprite2DRef &ref, const sol::table &points)
            { ref.Pin()->SetVertices(ReadVector2Array(points, "Sprite2D:SetVertices")); },
            "GetVertices", [](const Sprite2DRef &ref, const sol::this_state state)
            {
                sol::state_view view(state);
                sol::table result = view.create_table();
                const auto sprite = ref.Pin();
                const auto &vertices = sprite->GetVertices();
                for (std::size_t i = 0; i < vertices.size(); ++i)
                {
                    result[i + 1] = vertices[i];
                }
                return result;
            },
            "SetOutline", Forward<Sprite2DRef, &Rendering::Sprite2D::SetOutline>(),
            "GetOutline", Forward<Sprite2DRef, &Rendering::Sprite2D::GetOutline>(),
            "SetColor", Forward<Sprite2DRef, &Rendering::Sprite2D::SetColor>(),
            "GetColor", Forward<Sprite2DRef, &Rendering::Sprite2D::GetColor>(),
            "SetSaturation", Forward<Sprite2DRef, &Rendering::Sprite2D::SetSaturation>(),
            "GetSaturation", Forward<Sprite2DRef, &Rendering::Sprite2D::GetSaturation>(),
            "SetFlash", Forward<Sprite2DRef, &Rendering::Sprite2D::SetFlash>(),
            "GetFlash", Forward<Sprite2DRef, &Rendering::Sprite2D::GetFlash>(),
            // "Alpha", "Additive" or "Multiply" (issue #445), as ParticleSystem:SetBlendMode takes; another name is an error
            "SetBlendMode", [](const Sprite2DRef &ref, const std::string &name)
            { ref.Pin()->SetBlendMode(ParseEnumName<Rendering::SpriteBlend>(name, "Sprite2D:SetBlendMode")); },
            "GetBlendMode", [](const Sprite2DRef &ref) { return EnumName(ref.Pin()->GetBlendMode()); },
            // A res:// path to an image, or nil for none
            "SetTexture", [](const Sprite2DRef &ref, const sol::optional<std::string> path)
            {
                const auto sprite = ref.Pin();
                sprite->SetTexture(path ? LoadTextureOrThrow(*path, "Sprite2D:SetTexture") : nullptr);
            },
            // A RenderTexture (issue #445) to show, nil for none: what it captures shows on the sprite, upright
            "SetRenderTexture", [](const Sprite2DRef &ref, const sol::optional<std::shared_ptr<Rendering::RenderTexture>> &texture)
            {
                ref.Pin()->SetTexture(texture && *texture ? (*texture)->GetTexture() : nullptr);
            },
            "HasTexture", [](const Sprite2DRef &ref) { return ref.Pin()->GetTexture() != nullptr; },
            // The texture's resource path (as SetTexture takes it), or nil without one
            "GetTexture", [](const Sprite2DRef &ref) -> sol::optional<std::string>
            {
                const auto &texture = ref.Pin()->GetTexture();
                if (!texture)
                {
                    return sol::nullopt;
                }
                return TexturePathForLua(*texture);
            },
            // The texture's size in pixels, or nil without one (for an outline's padding maths)
            "GetTextureSize", [](const Sprite2DRef &ref) -> sol::optional<Math::Vector2>
            {
                const auto sprite = ref.Pin();
                const auto &texture = sprite->GetTexture();
                if (!texture)
                {
                    return sol::nullopt;
                }
                return Math::Vector2(static_cast<float>(texture->GetWidth()), static_cast<float>(texture->GetHeight()));
            },
            // This sprite's texture becomes Texture::MakeOutline of `source` (a res:// path, or a Sprite2D whose texture it
            // takes): `widthPixels` (a whole number, 0 to Texture::MaxOutlineWidth) larger on every side, in `color`.
            // Errors leave the texture as it was.
            "SetOutlineTextureOf", [](const Sprite2DRef &ref, const sol::object &source, const double widthPixels,
                                      const Common::Color &color)
            {
                constexpr std::string_view caller = "Sprite2D:SetOutlineTextureOf";
                std::shared_ptr<Rendering::Texture> sourceTexture;
                if (source.get_type() == sol::type::string)
                {
                    sourceTexture = LoadTextureOrThrow(source.as<std::string>(), caller);
                }
                else if (source.is<Sprite2DRef>())
                {
                    sourceTexture = source.as<Sprite2DRef>().Pin()->GetTexture();
                    if (!sourceTexture)
                    {
                        throw std::runtime_error(std::format("{}: the source Sprite2D has no texture", caller));
                    }
                }
                else
                {
                    throw std::runtime_error(std::format("{}: the source must be a res:// path or a Sprite2D", caller));
                }
                if (!std::isfinite(widthPixels) || widthPixels != std::floor(widthPixels) || widthPixels < 0.0 ||
                    widthPixels > static_cast<double>(Rendering::Texture::MaxOutlineWidth))
                {
                    throw std::runtime_error(std::format("{}: the width must be a whole number of pixels from 0 to {}", caller,
                                                         Rendering::Texture::MaxOutlineWidth));
                }
                auto outline = Rendering::Texture::MakeOutline(sourceTexture, static_cast<int>(widthPixels), color);
                if (!outline)
                {
                    throw std::runtime_error(std::format("{}: can't make the outline (see the log)", caller));
                }
                ref.Pin()->SetTexture(std::move(outline));
            },
            "SetRegion", Forward<Sprite2DRef, &Rendering::Sprite2D::SetRegion>(),
            "GetRegionOffset", Forward<Sprite2DRef, &Rendering::Sprite2D::GetRegionOffset>(),
            "GetRegionSize", Forward<Sprite2DRef, &Rendering::Sprite2D::GetRegionSize>(),
            "SetFlipX", Forward<Sprite2DRef, &Rendering::Sprite2D::SetFlipX>(),
            "GetFlipX", Forward<Sprite2DRef, &Rendering::Sprite2D::GetFlipX>(),
            "SetFlipY", Forward<Sprite2DRef, &Rendering::Sprite2D::SetFlipY>(),
            "GetFlipY", Forward<Sprite2DRef, &Rendering::Sprite2D::GetFlipY>(),
            "SetPivot", Forward<Sprite2DRef, &Rendering::Sprite2D::SetPivot>(),
            "GetPivot", Forward<Sprite2DRef, &Rendering::Sprite2D::GetPivot>(),
            "SetSortingOrder", Forward<Sprite2DRef, &Rendering::Sprite2D::SetSortingOrder>(),
            "GetSortingOrder", Forward<Sprite2DRef, &Rendering::Sprite2D::GetSortingOrder>()
        );

        using MeshRendererRef = ComponentRef<Rendering::MeshRenderer>;
        BindComponentType<Rendering::MeshRenderer>(
            lua, "MeshRenderer",
            // A built-in mesh by name ("Cube", "Sphere", "Quad"), a mesh asset's path or a ProceduralMesh (Mesh.Create); nil
            // clears it. A name or path that doesn't load raises an error and keeps the current mesh.
            "SetMesh", [](const MeshRendererRef &c, const sol::object &mesh)
            {
                c.Pin()->SetMesh(MeshArgumentOrThrow(mesh, "MeshRenderer:SetMesh"));
            },
            // The built-in mesh's name, or the mesh asset's path ("" for a mesh made at runtime); nil without a mesh
            "GetMesh", [](const MeshRendererRef &c) -> sol::optional<std::string>
            {
                const auto renderer = c.Pin();
                if (!renderer->GetMesh())
                {
                    return sol::nullopt;
                }
                return MeshNameForLua(*renderer->GetMesh());
            },
            "GetMaterialCount", [](const MeshRendererRef &c)
            {
                return static_cast<std::int64_t>(c.Pin()->GetMaterialCount());
            },
            // Slot i (1-based): a .mat file's path, or nil to empty the slot (drawn lit white)
            "SetMaterial", [](const MeshRendererRef &c, const std::int64_t index, sol::optional<std::string> path)
            {
                const std::size_t slot = MaterialSlot(index, "MeshRenderer:SetMaterial");
                const auto renderer = c.Pin();
                if (!path)
                {
                    renderer->SetMaterial(slot, nullptr);
                    return;
                }
                renderer->SetMaterial(slot, LoadMaterialOrThrow(*path, "MeshRenderer:SetMaterial"));
            },
            // Slot i's material as an instance handle (copy-on-write, runtime only), or nil for an empty slot
            "GetMaterialInstance", [](const MeshRendererRef &c, const std::int64_t index, sol::this_state state)
            {
                const std::size_t slot = MaterialSlot(index, "MeshRenderer:GetMaterialInstance");
                return MaterialInstanceFor(state, c.Pin()->GetMaterial(slot),
                                           [c, slot](std::shared_ptr<Rendering::Material> clone) { c.Pin()->SetMaterial(slot, std::move(clone)); });
            },
            // Slot i's material path (1-based), or nil for an empty slot
            "GetMaterial", [](const MeshRendererRef &c, const std::int64_t index) -> sol::optional<std::string>
            {
                const std::size_t slot = MaterialSlot(index, "MeshRenderer:GetMaterial");
                return MaterialPathOrNil(c.Pin()->GetMaterial(slot));
            },
            // The mesh's bounds in its own space, or nil without a mesh
            "GetBounds", [](const MeshRendererRef &c) -> sol::optional<BoundingBox>
            {
                const auto renderer = c.Pin();
                if (const auto bounds = renderer->GetBounds())
                {
                    return *bounds;
                }
                return sol::nullopt;
            }
        );

        using TextRendererRef = ComponentRef<Rendering::TextRenderer>;
        BindComponentType<Rendering::TextRenderer>(
            lua, "TextRenderer",
            "SetText", Forward<TextRendererRef, &Rendering::TextRenderer::SetText>(),
            "GetText", Forward<TextRendererRef, &Rendering::TextRenderer::GetText>(),
            "SetColor", Forward<TextRendererRef, &Rendering::TextRenderer::SetColor>(),
            "GetColor", Forward<TextRendererRef, &Rendering::TextRenderer::GetColor>(),
            "SetFontSize", Forward<TextRendererRef, &Rendering::TextRenderer::SetFontSize>(),
            "GetFontSize", Forward<TextRendererRef, &Rendering::TextRenderer::GetFontSize>(),
            "SetMaxWidth", Forward<TextRendererRef, &Rendering::TextRenderer::SetMaxWidth>(),
            "GetMaxWidth", Forward<TextRendererRef, &Rendering::TextRenderer::GetMaxWidth>(),
            "SetLineSpacing", Forward<TextRendererRef, &Rendering::TextRenderer::SetLineSpacing>(),
            "GetLineSpacing", Forward<TextRendererRef, &Rendering::TextRenderer::GetLineSpacing>(),
            "SetLetterSpacing", Forward<TextRendererRef, &Rendering::TextRenderer::SetLetterSpacing>(),
            "GetLetterSpacing", Forward<TextRendererRef, &Rendering::TextRenderer::GetLetterSpacing>(),
            "SetRichText", Forward<TextRendererRef, &Rendering::TextRenderer::SetRichText>(),
            "GetRichText", Forward<TextRendererRef, &Rendering::TextRenderer::GetRichText>(),
            "GetPlainText", Forward<TextRendererRef, &Rendering::TextRenderer::GetPlainText>(),
            // Effects (Text::TextEffects), lengths in ems
            "SetOutline", [](const TextRendererRef &c, const float width, const Common::Color &color)
            {
                c.Pin()->SetOutline(width, color);
            },
            "GetOutline", [](const TextRendererRef &c)
            {
                const auto renderer = c.Pin();
                const Text::TextEffects &effects = renderer->GetEffects();
                return std::make_tuple(effects.outlineWidth, Common::Color(effects.outlineColor));
            },
            "SetShadow", [](const TextRendererRef &c, const float offsetX, const float offsetY,
                            const Common::Color &color, const sol::optional<float> softness)
            {
                c.Pin()->SetShadow(Math::Vector2(offsetX, offsetY), color, softness.value_or(0.0f));
            },
            "GetShadow", [](const TextRendererRef &c)
            {
                const auto renderer = c.Pin();
                const Text::TextEffects &effects = renderer->GetEffects();
                return std::make_tuple(effects.shadowOffset.x, effects.shadowOffset.y,
                                       Common::Color(effects.shadowColor), effects.shadowSoftness);
            },
            "SetSoftness", Forward<TextRendererRef, &Rendering::TextRenderer::SetSoftness>(),
            "GetSoftness", [](const TextRendererRef &c) { return c.Pin()->GetEffects().softness; },
            // Extra effect passes (Text::TextPass), lengths in ems
            "AddEffectPass", [](const TextRendererRef &c, const float offsetX, const float offsetY, const Common::Color &color,
                                const sol::optional<float> width, const sol::optional<float> softness,
                                const sol::optional<int> order)
            {
                c.Pin()->AddEffectPass(Text::TextPass{color, Math::Vector2(offsetX, offsetY), width.value_or(0.0f),
                                                      softness.value_or(0.0f), order.value_or(0)});
            },
            "ClearEffectPasses", [](const TextRendererRef &c) { c.Pin()->ClearEffectPasses(); },
            "GetEffectPassCount", [](const TextRendererRef &c) { return static_cast<int>(c.Pin()->GetEffects().passes.size()); },
            // Both names are checked before either is applied, so a bad one changes nothing
            "SetAlignment", [](const TextRendererRef &c, const std::string &horizontal, const std::string &vertical)
            {
                const Text::HorizontalAlign h = ParseHorizontalAlign(horizontal);
                const Text::VerticalAlign v = ParseVerticalAlign(vertical);
                const auto renderer = c.Pin();
                renderer->SetHorizontalAlign(h);
                renderer->SetVerticalAlign(v);
            },
            "GetAlignment", [](const TextRendererRef &c)
            {
                const auto renderer = c.Pin();
                return std::make_tuple(AlignName(renderer->GetHorizontalAlign()),
                                       AlignName(renderer->GetVerticalAlign()));
            },
            // A font file, e.g. "res://fonts/Title.ttf"; nil goes back to the default font. A path that
            // doesn't load raises an error and keeps the current font.
            "SetFont", [](const TextRendererRef &c, sol::optional<std::string> path)
            {
                const auto renderer = c.Pin();
                if (!path)
                {
                    renderer->SetFont(nullptr);
                    return;
                }
                renderer->SetFont(LoadFontOrThrow(*path, "TextRenderer:SetFont"));
            },
            // The laid-out block in local units: minX, minY, maxX, maxY (all 0 for empty text)
            "GetBounds", [](const TextRendererRef &c)
            {
                const auto renderer = c.Pin();
                const Text::Rect &bounds = renderer->GetLayout().bounds;
                return std::make_tuple(bounds.minX, bounds.minY, bounds.maxX, bounds.maxY);
            }
        );

        // The scene collects every active Light each frame; a scene with none is lit by a default directional light
        // (Scene::CollectLighting)
        using LightRef = ComponentRef<Rendering::Light>;
        BindComponentType<Rendering::Light>(
            lua, "Light",
            // "Directional", "Point" or "Spot"; an unknown name raises an error and changes nothing
            "SetType", [](const LightRef &c, const std::string &type)
            {
                const Rendering::LightType parsed = ParseLightType(type, "Light:SetType");
                c.Pin()->type = parsed;
            },
            "GetType", [](const LightRef &c) { return LightTypeName(c.Pin()->type); },
            // A directional light's direction of travel in world space (need not be normalized)
            "SetDirection", [](const LightRef &c, const Math::Vector3 &direction) { c.Pin()->direction = direction; },
            "GetDirection", [](const LightRef &c) { return c.Pin()->direction; },
            // The colour's r, g and b (alpha is ignored); GetColor returns alpha 1
            "SetColor", [](const LightRef &c, const Common::Color &color)
            {
                c.Pin()->color = Math::Vector3(color.r, color.g, color.b);
            },
            "GetColor", [](const LightRef &c)
            {
                const Math::Vector3 rgb = c.Pin()->color;
                return Common::Color(rgb.x, rgb.y, rgb.z, 1.0f);
            },
            "SetIntensity", [](const LightRef &c, const float intensity) { c.Pin()->intensity = intensity; },
            "GetIntensity", [](const LightRef &c) { return c.Pin()->intensity; },
            // Point and spot lights: how far the light reaches, in world units
            "SetRange", [](const LightRef &c, const float range) { c.Pin()->range = range; },
            "GetRange", [](const LightRef &c) { return c.Pin()->range; }
        );
    }
}
