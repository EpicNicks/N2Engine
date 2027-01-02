#include <algorithm>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "LuaComponentBindingsInternal.hpp"
#include "engine/io/AssetIds.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/io/Resources.hpp"
#include "engine/rendering/Material.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/Shader.hpp"
#include "engine/rendering/Texture.hpp"
#include "engine/text/Font.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        /// IO::LoadSubAssetReference, with nullptr for a sub-asset that is no T
        template <typename T>
        std::optional<std::shared_ptr<T>> LoadSubAssetReference(const std::string &reference)
        {
            const auto asset = IO::LoadSubAssetReference(reference);
            return asset ? std::optional(std::dynamic_pointer_cast<T>(*asset)) : std::nullopt;
        }
    }

    /// What scripts see as an asset's path: its res:// (or user://) path for a project asset, else `fallback`
    /// (the file it was loaded from, or "" for one made at runtime). A model's sub-asset is its model's path, '#'
    /// and its key: "res://models/robot.glb#mesh/Body".
    std::string AssetPathForLua(const Base::Asset &asset, const std::string &fallback)
    {
        if (asset.GetResourcePath().IsValid())
        {
            if (asset.IsSubResource())
            {
                return asset.GetResourcePath().ToString() + "#" + asset.GetSubAssetKey();
            }
            return asset.GetResourcePath().ToString();
        }
        return fallback;
    }

    std::shared_ptr<Rendering::Material> LoadMaterialOrThrow(const std::string &path, const std::string_view caller)
    {
        auto subAsset = LoadSubAssetReference<Rendering::Material>(path);
        auto material = subAsset ? std::move(*subAsset)
                                 : IO::Resources::Instance().Load<Rendering::Material>(std::filesystem::path(path));
        if (!material)
        {
            throw std::runtime_error(std::format("{}: can't load material '{}'", caller, path));
        }
        return material;
    }

    std::shared_ptr<Rendering::Mesh> LoadMeshOrThrow(const std::string &nameOrPath, const std::string_view caller)
    {
        if (const auto builtin = Rendering::Mesh::ParseBuiltinName(nameOrPath))
        {
            return Rendering::Mesh::GetBuiltin(*builtin);
        }
        auto subAsset = LoadSubAssetReference<Rendering::Mesh>(nameOrPath);
        auto mesh = subAsset ? std::move(*subAsset)
                             : IO::Resources::Instance().Load<Rendering::Mesh>(std::filesystem::path(nameOrPath));
        if (!mesh)
        {
            throw std::runtime_error(std::format(
                "{}: can't load mesh '{}' (the built-in meshes are \"Cube\", \"Sphere\" and \"Quad\")", caller,
                nameOrPath));
        }
        return mesh;
    }

    std::string MeshNameForLua(const Rendering::Mesh &mesh)
    {
        if (mesh.IsBuiltin())
        {
            return mesh.GetDebugName();
        }
        return AssetPathForLua(mesh, "");
    }

    // Text alignments travel as their scene-file names ("Left", "Middle", ...)
    Text::HorizontalAlign ParseHorizontalAlign(const std::string &name)
    {
        if (name == "Left") return Text::HorizontalAlign::Left;
        if (name == "Center") return Text::HorizontalAlign::Center;
        if (name == "Right") return Text::HorizontalAlign::Right;
        if (name == "Start") return Text::HorizontalAlign::Start;
        if (name == "End") return Text::HorizontalAlign::End;
        throw std::runtime_error(
            std::format("Unknown horizontal alignment '{}'. Expected Left, Center, Right, Start or End", name));
    }

    Text::VerticalAlign ParseVerticalAlign(const std::string &name)
    {
        if (name == "Top") return Text::VerticalAlign::Top;
        if (name == "Middle") return Text::VerticalAlign::Middle;
        if (name == "Bottom") return Text::VerticalAlign::Bottom;
        if (name == "Baseline") return Text::VerticalAlign::Baseline;
        throw std::runtime_error(
            std::format("Unknown vertical alignment '{}'. Expected Top, Middle, Bottom or Baseline", name));
    }

    std::string AlignName(const Text::HorizontalAlign align)
    {
        switch (align)
        {
        case Text::HorizontalAlign::Center: return "Center";
        case Text::HorizontalAlign::Right: return "Right";
        case Text::HorizontalAlign::Start: return "Start";
        case Text::HorizontalAlign::End: return "End";
        case Text::HorizontalAlign::Left:
        default: return "Left";
        }
    }

    std::string AlignName(const Text::VerticalAlign align)
    {
        switch (align)
        {
        case Text::VerticalAlign::Middle: return "Middle";
        case Text::VerticalAlign::Bottom: return "Bottom";
        case Text::VerticalAlign::Baseline: return "Baseline";
        case Text::VerticalAlign::Top:
        default: return "Top";
        }
    }

    std::shared_ptr<Text::Font> LoadFontOrThrow(const std::string &path, const std::string_view caller)
    {
        auto font = IO::Resources::Instance().Load<Text::Font>(std::filesystem::path(path));
        if (!font || !font->IsLoaded())
        {
            throw std::runtime_error(std::format("{}: can't load font '{}'", caller, path));
        }
        return font;
    }

    std::shared_ptr<Rendering::Texture> LoadTextureOrThrow(const std::string &path, const std::string_view caller)
    {
        auto subAsset = LoadSubAssetReference<Rendering::Texture>(path);
        auto texture = subAsset ? std::move(*subAsset)
                                : IO::Resources::Instance().Load<Rendering::Texture>(std::filesystem::path(path));
        if (!texture || !texture->IsLoaded())
        {
            throw std::runtime_error(std::format("{}: can't load texture '{}'", caller, path));
        }
        return texture;
    }

    std::shared_ptr<Rendering::Shader> LoadShaderOrThrow(const std::string &path, const std::string_view caller)
    {
        auto shader = IO::Resources::Instance().Load<Rendering::Shader>(std::filesystem::path(path));
        if (!shader)
        {
            throw std::runtime_error(std::format("{}: can't load shader '{}'", caller, path));
        }
        return shader;
    }

    std::string ShaderPathForLua(const Rendering::Shader &shader)
    {
        return AssetPathForLua(shader, shader.GetSourcePath());
    }

    std::string TexturePathForLua(const Rendering::Texture &texture)
    {
        return AssetPathForLua(texture, texture.GetSourcePath());
    }

    std::vector<Math::Vector2> ReadVector2Array(const sol::table &points, const std::string_view caller)
    {
        std::vector<Math::Vector2> result;
        const std::size_t count = points.size();
        result.reserve(count);
        for (std::size_t i = 1; i <= count; ++i)
        {
            const sol::object point = points[i];
            if (!point.is<Math::Vector2>())
            {
                throw std::runtime_error(std::string(caller) + ": every point must be a Vector2");
            }
            result.push_back(point.as<Math::Vector2>());
        }
        return result;
    }
}
