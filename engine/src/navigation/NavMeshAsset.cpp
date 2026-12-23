// NavMesh as an asset: the .navmesh file

#include <format>
#include <mutex>
#include <span>

#include "engine/Logger.hpp"
#include "engine/io/Resources.hpp"
#include "engine/io/Vfs.hpp"
#include "engine/navigation/NavMesh.hpp"

namespace N2Engine::AI
{
    bool NavMesh::Load(const std::filesystem::path &path)
    {
        const auto bytes = IO::Vfs::Instance().ReadBytes(path);
        if (!bytes)
        {
            Logger::Error(std::format("Cannot read navigation mesh {}: {}", IO::PathToUtf8(path), bytes.error()));
            return false;
        }
        auto read = FromBytes(std::as_bytes(std::span(*bytes)));
        if (!read)
        {
            Logger::Error(std::format("Navigation mesh {}: {}", IO::PathToUtf8(path), read.error()));
            return false;
        }
        TakeFrom(**read);
        return true;
    }

    void NavMesh::RegisterLoader()
    {
        static std::once_flag registered;
        std::call_once(registered, [] { IO::Resources::Instance().RegisterSimpleLoader<NavMesh>(std::string(Extension)); });
    }
}
