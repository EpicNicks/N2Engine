#include "engine/sceneManagement/ProjectScenes.hpp"

#include <format>

#include "engine/Logger.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourcePath.hpp"
#include "engine/sceneManagement/SceneFile.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/serialization/JsonLimits.hpp"

namespace N2Engine
{
    bool RegisterSceneFile(const std::string &resourcePath)
    {
        const auto file = IO::ResourceLoader::Instance().Load<SceneFile>(IO::ResourcePath(resourcePath));
        if (file == nullptr)
        {
            Logger::Warn(std::format("The project's scene {} could not be read: scripts can't load it", resourcePath));
            return false;
        }
        // A copy (without recursion: scene data can be deep): the file stays the resource cache's
        nlohmann::json data = JsonLimits::IterativeCopy(file->GetData());
        const auto name = data.is_object() ? data.find("name") : data.end();
        if (name == data.end() || !name->is_string())
        {
            Logger::Warn(std::format("The project's scene {} names no scene: scripts can't load it", resourcePath));
            return false;
        }
        if (SceneManager::HasScene(name->get<std::string>()))
        {
            return true;
        }
        const std::string sceneName = name->get<std::string>();
        SceneManager::AddScene(data);
        return SceneManager::HasScene(sceneName);
    }
}
