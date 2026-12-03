#include "engine/rendering/TextRenderer.hpp"

#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

#include <text/RichText.hpp>

#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/serialization/MathSerialization.hpp"
#include "engine/text/TextJson.hpp"

namespace N2Engine::Rendering
{
    TextRenderer::TextRenderer(GameObject &gameObject) : IRenderable(gameObject)
    {
        _gameObject.CreatePositionable();
        RegisterMember(NAMEOF(_text), _text);
        RegisterAssetRef(NAMEOF(_font), _font);
        RegisterMember(NAMEOF(_fontSize), _fontSize);
        RegisterMember(NAMEOF(_color), _color);
        RegisterMember(NAMEOF(_horizontalAlign), _horizontalAlign);
        RegisterMember(NAMEOF(_verticalAlign), _verticalAlign);
        RegisterMember(NAMEOF(_maxWidth), _maxWidth);
        RegisterMember(NAMEOF(_lineSpacing), _lineSpacing);
        RegisterMember(NAMEOF(_letterSpacing), _letterSpacing);
        // The effects, one key each (a scene saved before effects existed loads with them all off)
        RegisterMember("_outlineWidth", _effects.outlineWidth);
        RegisterMember("_outlineColor", _effects.outlineColor);
        RegisterMember("_shadowOffset", _effects.shadowOffset);
        RegisterMember("_shadowColor", _effects.shadowColor);
        RegisterMember("_shadowSoftness", _effects.shadowSoftness);
        RegisterMember("_softness", _effects.softness);
        // Rich text (issue #478); a scene saved before it existed loads with it off
        RegisterMember("_richText", _richText).Tooltip("Read <b>, <i>, <color> and <size> tags in the text");
        // The extra passes, a list of {color, offset, width, softness, order} (TextJson.hpp); a scene saved
        // before they existed has none
        RegisterMember("_effectPasses", _effects.passes);
    }

    TextRenderer::~TextRenderer()
    {
        // Normally OnDestroy has released everything already. A component freed without it (its
        // GameObject never joined a scene) may outlive its renderer, so the renderer isn't called.
        _resources.Release(false);
    }

    std::shared_ptr<Text::Font> TextRenderer::GetEffectiveFont() const
    {
        return _font ? _font : Text::Font::GetDefault();
    }

    Text::LayoutOptions TextRenderer::GetLayoutOptions() const
    {
        Text::LayoutOptions options;
        options.fontSize = _fontSize;
        options.maxWidth = _maxWidth;
        options.horizontalAlign = _horizontalAlign;
        options.verticalAlign = _verticalAlign;
        options.lineSpacing = _lineSpacing;
        options.letterSpacing = _letterSpacing;
        return options;
    }

    const TextRenderer::Parsed &TextRenderer::GetParsed() const
    {
        const bool sameSize = _parsed && (_parsed->fontSize == _fontSize || (std::isnan(_parsed->fontSize) && std::isnan(_fontSize)));
        if (!_parsed || !sameSize || _parsed->source != _text)
        {
            Parsed parsed;
            parsed.source = _text;
            parsed.fontSize = _fontSize;
            parsed.rich = Text::ParseRichText(_text, _fontSize);
            parsed.metrics = TextDrawing::RichMetrics(parsed.rich.text, parsed.rich.styles);
            for (const Text::RichStyle &style : parsed.rich.styles)
            {
                parsed.coloured = parsed.coloured || style.hasColor;
                parsed.styled = parsed.styled || style.bold || style.italic;
            }
            parsed.version = ++_parseCount;
            _parsed = std::move(parsed);
        }
        return *_parsed;
    }

    std::string TextRenderer::GetPlainText() const
    {
        return _richText ? GetParsed().rich.text : _text;
    }

    const Text::TextLayout &TextRenderer::GetLayout() const
    {
        Text::LayoutOptions options = GetLayoutOptions();
        if (!_richText)
        {
            return _layoutCache.Get(_text, GetEffectiveFont(), options);
        }
        const Parsed &parsed = GetParsed();
        options.metrics = parsed.metrics;
        return _layoutCache.Get(parsed.rich.text, GetEffectiveFont(), options);
    }

    std::optional<BoundingBox> TextRenderer::GetWorldBounds() const
    {
        const Positionable *positionable = GetGameObject().GetPositionable();
        if (!positionable)
        {
            return std::nullopt;
        }
        const Text::Rect &bounds = GetLayout().bounds;
        if (bounds.IsEmpty())
        {
            return std::nullopt;
        }
        // The block lies in the object's x/y plane (z = 0)
        const BoundingBox local{Math::Vector3{bounds.minX, bounds.minY, 0.0f}, Math::Vector3{bounds.maxX, bounds.maxY, 0.0f}};
        return local.Transformed(positionable->GetLocalToWorldMatrix());
    }

    Renderer::Common::MeshData TextRenderer::BuildMesh(const Text::TextLayout &layout)
    {
        return TextDrawing::BuildMesh(layout);
    }

    void TextRenderer::Render(Renderer::Common::IRenderer *renderer)
    {
        RenderInQueue(renderer, Renderer::Common::RenderState::Transparent(), RenderQueue::Transparent);
    }

    void TextRenderer::InitializeRenderResources(Renderer::Common::IRenderer *renderer)
    {
        if (renderer)
        {
            _resources.Bind(renderer);
        }
    }

    void TextRenderer::CleanupRenderResources(Renderer::Common::IRenderer *renderer)
    {
        if (!renderer || renderer != _resources.GetRenderer())
        {
            return;
        }
        _resources.Release(true);
    }

    void TextRenderer::OnDestroy()
    {
        CleanupRenderResources(_resources.GetRenderer());
    }

    void TextRenderer::RenderInQueue(Renderer::Common::IRenderer *renderer, const Renderer::Common::RenderState &state,
                                     const RenderQueue queue)
    {
        static_cast<void>(queue); // it only draws in the Transparent queue
        if (!renderer)
        {
            return;
        }
        _resources.Bind(renderer);

        const Text::TextLayout &layout = GetLayout();
        const Positionable *positionable = GetGameObject().GetPositionable();
        if (!positionable)
        {
            return;
        }
        const Positionable::Matrix4 world = positionable->GetLocalToWorldMatrix();

        // What the rich text styles ask of the mesh: <color> text carries its colour in the vertices (so a new colour
        // builds the mesh again, and the material keeps only the alpha); bold and italic reshape the quads
        const Parsed *parsed = _richText ? &GetParsed() : nullptr;
        const bool coloured = parsed && parsed->coloured;
        const bool styled = parsed && parsed->styled;
        const std::uint64_t parseVersion = parsed ? parsed->version : 0;
        const bool baseChanged = coloured && (_color.r != _drawnColor.r || _color.g != _drawnColor.g ||
                                              _color.b != _drawnColor.b || _color.a != _drawnColor.a);
        if (_layoutCache.GetVersion() != _drawnLayoutVersion || _richText != _drawnRich || parseVersion != _drawnParse ||
            baseChanged)
        {
            _drawnLayoutVersion = _layoutCache.GetVersion();
            _drawnRich = _richText;
            _drawnParse = parseVersion;
            _drawnColor = _color;
            ++_meshVersion;
            _quadColors.clear();
            _styledMesh = Renderer::Common::MeshData{};
            _styled = styled;
            if (coloured || styled)
            {
                const std::vector<std::uint32_t> characterOf = TextDrawing::CharacterOfQuads(layout, parsed->rich.text);
                std::vector<Text::RichStyle> quadStyles(characterOf.size());
                for (std::size_t q = 0; q < characterOf.size(); ++q)
                {
                    if (characterOf[q] < parsed->rich.styles.size())
                    {
                        quadStyles[q] = parsed->rich.styles[characterOf[q]];
                    }
                }
                if (coloured)
                {
                    _quadColors.reserve(quadStyles.size());
                    for (const Text::RichStyle &style : quadStyles)
                    {
                        _quadColors.push_back(TextDrawing::RichVertexColor(style, _color, Common::Color::White));
                    }
                }
                if (styled)
                {
                    _styledMesh = TextDrawing::BuildStyledMesh(layout, layout, quadStyles, {}, _fontSize, _quadColors);
                }
            }
        }
        const Common::Color materialColor = coloured ? Common::Color{1.0f, 1.0f, 1.0f, _color.a} : _color;
        _resources.Draw(_layoutCache.GetFont(), layout, _meshVersion, world.Data(), materialColor, _effects, state,
                        "TextRenderer", _quadColors, _styled ? &_styledMesh : nullptr);
    }
}
