#include <format>
#include <string>
#include <utility>

#include <profiler/Profiler.hpp>

#include "engine/Logger.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/serialization/JsonLimits.hpp"

using namespace N2Engine;

namespace
{
    // The name stored scene data declares (what Scene::Deserialize would set), without building it
    std::string SceneNameOf(const nlohmann::json &sceneData)
    {
        if (sceneData.is_object())
        {
            if (const auto it = sceneData.find("name"); it != sceneData.end() && it->is_string())
            {
                return it->get<std::string>();
            }
        }
        return {};
    }
}

SceneManager::~SceneManager()
{
    // A dropped scene normally tears down its attached components (Scene::~Scene). Not here: at static
    // destruction physics, audio and the Lua runtime may already be destroyed. Application::Shutdown
    // calls UnloadScenes first, so a running game never gets here with a scene loaded.
    if (_loadedScene)
    {
        _loadedScene->_skipDropTeardown = true;
    }
    if (_sceneChange._pendingScene)
    {
        _sceneChange._pendingScene->_skipDropTeardown = true;
    }
}

SceneManager& SceneManager::GetInstance()
{
    static SceneManager instance;
    return instance;
}

Scene& SceneManager::GetCurSceneRef()
{
    return *GetInstance()._loadedScene;
}

Scene* SceneManager::GetCurScene()
{
    return GetInstance()._loadedScene.get();
}

int SceneManager::GetCurSceneIndex()
{
    return GetInstance()._curSceneIndex;
}

void SceneManager::LoadScene(const int sceneIndex)
{
    SceneManager &instance = GetInstance();
    if (sceneIndex < 0 || sceneIndex >= instance._scenes.size())
    {
        Logger::Error("Scene index: " + std::to_string(sceneIndex) + " out of range");
        return;
    }
    // A superseded pending scene is freed at the end of this statement, after the request is recorded:
    // its teardown may call LoadScene itself (that later request then wins, as the last request does)
    (void)RequestLoad(sceneIndex);
}

std::unique_ptr<Scene> SceneManager::RequestLoad(const int sceneIndex)
{
    SceneManager &instance = GetInstance();
    // A repeated request for the scene already pending keeps the caller's instance from AddScene;
    // a request for another scene supersedes it (that instance is returned to be destroyed, its snapshot
    // stays stored)
    std::unique_ptr<Scene> pendingScene;
    std::unique_ptr<Scene> superseded;
    if (instance._sceneChange._updatingScene && instance._sceneChange._pendingSceneIndex == sceneIndex)
    {
        pendingScene = std::move(instance._sceneChange._pendingScene);
    }
    else
    {
        superseded = std::move(instance._sceneChange._pendingScene);
    }
    instance._sceneChange = SceneChange{
        ._updatingScene = true, ._pendingSceneIndex = sceneIndex, ._pendingScene = std::move(pendingScene)
    };
    return superseded;
}

void SceneManager::LoadScene(const std::string &sceneName)
{
    if (auto sceneIndex = GetSceneIndex(sceneName); sceneIndex != -1)
    {
        LoadScene(sceneIndex);
    }
    else
    {
        Logger::Error("Scene name not found: " + sceneName + " and could not be loaded.");
    }
}

std::unique_ptr<Scene> SceneManager::GetScene(const std::string &sceneName)
{
    if (int sceneIndex = GetSceneIndex(sceneName); sceneIndex != -1)
    {
        // Returned by value: the old version returned .get() of this temporary, which dangled
        return Scene::FromJSON(GetInstance()._scenes[sceneIndex].data);
    }
    Logger::Error("SceneManager::GetScene - Scene name not found: " + sceneName);
    return nullptr;
}

int SceneManager::FindSceneIndex(const std::string &sceneName)
{
    const auto &scenes = GetInstance()._scenes;
    for (int i = 0; i < static_cast<int>(scenes.size()); i++)
    {
        // Compare the name kept beside the data, never building the scene to read it
        if (scenes[i].name == sceneName)
        {
            return i;
        }
    }
    return -1;
}

int SceneManager::GetSceneIndex(const std::string &sceneName)
{
    const int index = FindSceneIndex(sceneName);
    if (index == -1)
    {
        Logger::Error("Index of scene with name: " + sceneName + " not found: ");
    }
    return index;
}

bool SceneManager::HasScene(const std::string &sceneName)
{
    return FindSceneIndex(sceneName) != -1;
}

int SceneManager::StoreScene(nlohmann::json data, std::unique_ptr<Scene> &dropped)
{
    SceneManager &instance = GetInstance();
    std::string name = SceneNameOf(data);
    if (const int existing = name.empty() ? -1 : FindSceneIndex(name); existing != -1)
    {
        // Same name: replace it, since lookups by name could never reach a second entry
        // Replacing the data of the scene that is loaded is a reload of it (the editor rebuilds the scene it edits to
        // undo a destroy), not a second scene taking its name
        if (existing != instance._curSceneIndex)
        {
            Logger::Warn("SceneManager - replacing the stored data of scene: " + name);
        }
        instance._scenes[existing].data = std::move(data);
        if (instance._sceneChange._pendingSceneIndex == existing)
        {
            // A load already pending for this scene builds from the new data, not an older instance.
            // Handed to the caller to free once its changes are done.
            dropped = std::move(instance._sceneChange._pendingScene);
        }
        return existing;
    }
    instance._scenes.push_back(StoredScene{.name = std::move(name), .data = std::move(data)});
    return static_cast<int>(instance._scenes.size()) - 1;
}

void SceneManager::UnloadScenes()
{
    SceneManager &instance = GetInstance();
    // Freed last, once the unload is complete (freeing it can run component callbacks)
    std::unique_ptr<Scene> pending = std::move(instance._sceneChange._pendingScene);
    instance._sceneChange = SceneChange{};
    if (instance._loadedScene)
    {
        instance._loadedScene->Clear();
        instance._loadedScene.reset();
    }
    instance._curSceneIndex = -1;
    pending.reset();
}

void SceneManager::AddScene(std::unique_ptr<Scene> scene, bool loadAdded)
{
    if (!scene)
    {
        Logger::Error("SceneManager::AddScene - scene is null");
        return;
    }

    // Scenes this call drops (a replaced or superseded pending instance, and the caller's scene when it
    // isn't loaded) are freed at the end, after SceneManager's state is final: freeing one can run
    // component callbacks that call LoadScene or AddScene themselves
    std::unique_ptr<Scene> droppedByStore;
    std::unique_ptr<Scene> droppedByLoad;
    std::unique_ptr<Scene> replacedPending;

    // The snapshot is what later loads of this scene rebuild from
    const int index = StoreScene(scene->Serialize(), droppedByStore);
    if (loadAdded)
    {
        // Load the caller's object itself (it used to be dropped and rebuilt from the snapshot, leaving
        // every GameObject::Ptr the caller kept in an orphaned scene)
        droppedByLoad = RequestLoad(index);
        replacedPending = std::exchange(GetInstance()._sceneChange._pendingScene, std::move(scene));
    }
    else
    {
        // Only the snapshot is kept
        replacedPending = std::move(scene);
    }
    replacedPending.reset();
    droppedByLoad.reset();
    droppedByStore.reset();
}

void SceneManager::AddScene(nlohmann::json &j)
{
    // verify the scene is correct json
    if (Scene::FromJSON(j, true))
    {
        std::unique_ptr<Scene> dropped;
        StoreScene(std::move(j), dropped);
        dropped.reset(); // after the data is stored
    }
}

bool SceneManager::DeleteScene(const std::string &sceneName)
{
    const int index = GetSceneIndex(sceneName);
    if (index == -1)
    {
        return false;
    }

    SceneManager &instance = GetInstance();
    if (index == instance._curSceneIndex ||
        (instance._sceneChange._updatingScene && index == instance._sceneChange._pendingSceneIndex))
    {
        Logger::Error("SceneManager::DeleteScene - can't delete a loaded or loading scene: " + sceneName);
        return false;
    }

    // Erase the named scene (this used to erase the loaded scene's index instead)
    instance._scenes.erase(instance._scenes.begin() + index);

    // Indices after the erased one shift down by one
    if (instance._curSceneIndex > index)
    {
        --instance._curSceneIndex;
    }
    if (instance._sceneChange._updatingScene && instance._sceneChange._pendingSceneIndex > index)
    {
        --instance._sceneChange._pendingSceneIndex;
    }
    return true;
}

void SceneManager::UpdateScene(int sceneIndex, nlohmann::json &newSceneData)
{
    auto &instance = GetInstance();
    if (sceneIndex >= 0 && sceneIndex < static_cast<int>(instance._scenes.size()))
    {
        std::string newName = SceneNameOf(newSceneData);
        if (const int other = newName.empty() ? -1 : FindSceneIndex(newName); other != -1 && other != sceneIndex)
        {
            // Two entries with one name: lookups by name could only ever reach the first
            Logger::Error("SceneManager::UpdateScene - another stored scene is already named: " + newName);
            return;
        }
        // Copied without recursion: scene data can be as deep as JsonLimits::MaxSceneJsonDepth
        instance._scenes[sceneIndex] =
            StoredScene{.name = std::move(newName), .data = JsonLimits::IterativeCopy(newSceneData)};
        if (instance._sceneChange._pendingSceneIndex == sceneIndex)
        {
            // A load already pending for this scene builds from the new data, not an older instance.
            // Freed after the update (freeing it can run component callbacks).
            std::unique_ptr<Scene> dropped = std::move(instance._sceneChange._pendingScene);
            dropped.reset();
        }
    }
}

void SceneManager::UpdateScene(const std::string &sceneName, nlohmann::json &newSceneData)
{
    UpdateScene(GetSceneIndex(sceneName), newSceneData);
}

std::unique_ptr<Scene> SceneManager::SwapLoadedScene(std::unique_ptr<Scene> scene)
{
    // Nothing else changes: the stored scenes, the current index (the parked scene's entry) and a pending load
    return std::exchange(GetInstance()._loadedScene, std::move(scene));
}

void SceneManager::ProcessAnyPendingSceneChange()
{
    SceneManager &instance = GetInstance();
    if (!instance._sceneChange._updatingScene)
    {
        return;
    }

    N2_PROFILE_SCOPE(Loading, "Change scene");
    SceneChange change = std::move(instance._sceneChange);
    instance._sceneChange = SceneChange{};
    const int nextIndex = change._pendingSceneIndex;

    // Build the next scene before tearing down the current one: if its data is malformed, the
    // current scene stays loaded (it used to be cleared first, leaving no scene at all).
    // A scene handed to AddScene(scene, true) is used as is; any other load rebuilds from the stored data.
    std::unique_ptr<Scene> nextScene = change._pendingScene
                                           ? std::move(change._pendingScene)
                                           : Scene::FromJSON(instance._scenes.at(nextIndex).data);
    if (!nextScene)
    {
        Logger::Error(std::format("Scene {} could not be loaded; keeping the current scene", nextIndex));
        return;
    }

    if (GetCurSceneIndex() != -1 && instance._loadedScene)
    {
        GetCurSceneRef().Clear();
    }

    instance._curSceneIndex = nextIndex;
    instance._loadedScene = std::move(nextScene);
}
