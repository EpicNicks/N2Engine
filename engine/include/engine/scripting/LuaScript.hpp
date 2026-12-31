#pragma once

#include <string>
#include <filesystem>
#include <fstream>
#include <cstdint>
#include <utility>
#include <vector>

#include "engine/base/Asset.hpp"
#include "engine/io/Vfs.hpp"
#include "nlohmann/json.hpp"

namespace N2Engine
{
    class LuaScript : public Base::Asset
    {
    private:
        std::string _sourceCode;

    public:
        /// The profiler's names for the callbacks of this file that were recorded (LuaComponent::GetProfilerName). The file's
        /// path is in them: RetargetScript clears it.
        std::vector<std::pair<const char *, std::uint32_t>> profilerNames;

        LuaScript() = default;
        explicit LuaScript(std::string sourceCode) : _sourceCode(std::move(sourceCode)) {}

        /// What GetResourceType() returns, for code that needs it without an instance (asset metadata, a field's asset type)
        static constexpr std::string_view ResourceTypeName = "LuaScript";
        [[nodiscard]] std::string GetResourceType() const override { return std::string(ResourceTypeName); }

        [[nodiscard]] const std::string& GetSourceCode() const { return _sourceCode; }
        void SetSourceCode(const std::string& code) { _sourceCode = code; }

        [[nodiscard]] nlohmann::json Serialize() const override
        {
            auto j = Asset::Serialize();
            j["sourceCode"] = _sourceCode;
            return j;
        }

        void Deserialize(const nlohmann::json& j) override
        {
            Asset::Deserialize(j);
            if (j.contains("sourceCode"))
            {
                _sourceCode = j["sourceCode"];
            }
        }

        bool Load(const std::filesystem::path& path) override
        {
            // Through the virtual filesystem: a folder, or a pack (docs/packs.html)
            auto text = IO::Vfs::Instance().ReadText(path);
            if (!text)
            {
                return false;
            }
            _sourceCode = std::move(*text);
            return !_sourceCode.empty();
        }
    };
}
