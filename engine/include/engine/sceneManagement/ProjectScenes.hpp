#pragma once

#include <string>

namespace N2Engine
{
    /**
     * Stores a res:// scene file's data with SceneManager, so a script's SceneManager.LoadScene reaches it by the name the
     * file declares. A scene already stored under that name (the one that is running) is left as it is. A host calls this
     * for each of a project's scenes, after the ResourceLoader is initialised. False, with a log line, when the file can't
     * be read or isn't a scene.
     */
    bool RegisterSceneFile(const std::string &resourcePath);
}
