#include "engine/io/AssetIds.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <filesystem>
#include <string_view>

#include <assetimport/ModelImporters.hpp>

#include "engine/io/ResourceLoader.hpp"
#include "engine/io/Resources.hpp"
#include "engine/rendering/Mesh.hpp"

namespace N2Engine::IO
{
    namespace
    {
        /// Whether a (lower case) path names a model file: a built importer reads its extension
        bool IsModelPath(const std::string &lowerPath)
        {
            const std::size_t dot = lowerPath.find_last_of('.');
            return dot != std::string::npos &&
                   AssetImport::FindModelImporter(std::string_view(lowerPath).substr(dot)) != nullptr;
        }
    }

    std::optional<std::shared_ptr<Base::Asset>> LoadSubAssetReference(const std::string &reference)
    {
        for (std::size_t at = reference.find('#'); at != std::string::npos; at = reference.find('#', at + 1))
        {
            std::string before = reference.substr(0, at);
            std::ranges::transform(before, before.begin(),
                                   [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!IsModelPath(before))
            {
                continue;
            }
            const auto parent = Resources::Instance().Load<Base::Asset>(std::filesystem::path(reference.substr(0, at)));
            return parent ? parent->FindSubAsset(std::string_view(reference).substr(at + 1)) : nullptr;
        }
        return std::nullopt;
    }

    std::optional<Math::UUID> AssetIdFromText(const std::string &text)
    {
        if (text.empty())
        {
            return Math::UUID::ZERO;
        }
        if (const auto builtin = Rendering::Mesh::ParseBuiltinName(text))
        {
            return Rendering::Mesh::GetBuiltinUUID(*builtin);
        }
        if (const auto uuid = Math::UUID::FromString(text))
        {
            return uuid;
        }
        const auto subAsset = LoadSubAssetReference(text);
        const auto asset = subAsset ? *subAsset : Resources::Instance().Load<Base::Asset>(std::filesystem::path(text));
        return asset ? std::optional(asset->GetUUID()) : std::nullopt;
    }

    std::string AssetIdToText(const Math::UUID &uuid)
    {
        if (uuid == Math::UUID::ZERO)
        {
            return "";
        }
        if (const auto builtin = Rendering::Mesh::FindBuiltin(uuid))
        {
            return builtin->GetDebugName();
        }
        if (const AssetMetadata *const metadata = ResourceLoader::Instance().GetMetadata(uuid))
        {
            return metadata->resourcePath.ToString();
        }
        if (const auto asset = Resources::Instance().GetAsset<Base::Asset>(uuid);
            asset && asset->GetResourcePath().IsValid())
        {
            return asset->IsSubResource() ? asset->GetResourcePath().ToString() + "#" + asset->GetSubAssetKey()
                                          : asset->GetResourcePath().ToString();
        }
        return uuid.ToString();
    }
}
