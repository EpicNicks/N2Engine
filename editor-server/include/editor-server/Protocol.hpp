#pragma once

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <system_error>

namespace N2Engine::Editor
{
    /// The version of protocol.json this server implements (ProtocolSpecTest pins the two equal). Hello compares the
    /// client's with it: the same major version is compatible, whatever the minor and patch versions.
    inline constexpr std::string_view ProtocolVersion = "1.54.0";

    struct ProtocolVersionNumber
    {
        uint32_t majorVersion = 0;
        uint32_t minorVersion = 0;
        uint32_t patchVersion = 0;
    };

    /// The most digits a part of a protocol version may have (a uint32 has at most 10)
    inline constexpr std::size_t MaxProtocolVersionPartDigits = 10;

    /// "major.minor.patch", each part 1 to 10 decimal digits that fit a uint32; nullopt for anything else (signs,
    /// spaces, missing or extra parts, or a part padded with zeros past 10 digits, which from_chars would accept)
    [[nodiscard]] inline std::optional<ProtocolVersionNumber> ParseProtocolVersion(std::string_view text)
    {
        ProtocolVersionNumber version;
        uint32_t *parts[] = {&version.majorVersion, &version.minorVersion, &version.patchVersion};
        const char *position = text.data();
        const char *const end = text.data() + text.size();
        for (uint32_t *part : parts)
        {
            if (part != parts[0])
            {
                if (position == end || *position != '.')
                    return std::nullopt;
                ++position;
            }
            // from_chars would accept no sign anyway, but this also rules out an empty part
            if (position == end || *position < '0' || *position > '9')
                return std::nullopt;
            const auto [next, error] = std::from_chars(position, end, *part);
            if (error != std::errc{} || static_cast<std::size_t>(next - position) > MaxProtocolVersionPartDigits)
                return std::nullopt;
            position = next;
        }
        if (position != end)
            return std::nullopt;
        return version;
    }

    enum class CommandType : uint8_t
    {
        RenderFrame = 0x01,
        SetViewportSize = 0x02,
        GetAudio = 0x03,
        Hello = 0x04,
        PollEvents = 0x05,
        RenderFrameIfChanged = 0x06,
        SetCameraPosition = 0x10,
        GetCameraPosition = 0x12,
        SetEditorCamera = 0x13,
        GetEditorCamera = 0x14,
        PickEntity = 0x15,
        GetEntityBounds = 0x16,
        SetEditorViewOptions = 0x17,
        CreateScene = 0x20,
        LoadScene = 0x21,
        SaveScene = 0x22,
        DeleteScene = 0x23,
        GetCurrentScene = 0x24,
        OpenScene = 0x25,
        SaveSceneToFile = 0x26,
        NewScene = 0x27,
        GetHierarchy = 0x28,
        GetOpenScene = 0x29,
        // The prefab stage (since 1.26.0)
        OpenPrefabStage = 0x2A,
        SetPrefabStageMode = 0x2B,
        SavePrefabStage = 0x2C,
        ClosePrefabStage = 0x2D,
        GetPrefabStage = 0x2E,
        // Prefab links (nested prefabs, since 1.33.0): an instance's overrides, and reverting them
        GetPrefabOverrides = 0x2F,
        CreateEntity = 0x30,
        DestroyEntity = 0x31,
        SetEntityTransform = 0x32,
        GetEntityTransform = 0x33,
        GetAllEntities = 0x34,
        CreateEntityEx = 0x35,
        SetEntityParent = 0x36,
        SetEntityProperties = 0x37,
        DuplicateEntity = 0x38,
        GetEntity = 0x39,
        SetLocalTransform = 0x3A,
        SerializeEntities = 0x3B,
        InstantiateEntities = 0x3C,
        CreateScript = 0x40,
        RescanAssets = 0x41,
        RevertPrefabOverrides = 0x42,
        // Since 1.34.0: writes chosen overrides of an instance into a prefab of its link path
        ApplyPrefabOverrides = 0x43,
        // Since 1.43.0: streams to the game a served build listens to, over this connection ("Through the editor")
        PortOpen = 0x44,
        PortData = 0x45,
        PortClose = 0x46,
        // Since 1.44.0: Remote Play, a play child of this host that streams its game
        RemotePlayStart = 0x47,
        RemotePlayStop = 0x48,
        GetRemotePlay = 0x49,
        // Since 1.47.0: every object under a point of the editor view, nearest first (click again to select what is behind)
        PickEntities = 0x4A,
        ListAssets = 0xA0,
        GetAssetInfo = 0xA1,
        SetImportSettings = 0xA2,
        ReadTextAsset = 0xA3,
        WriteTextAsset = 0xA4,
        CreateScriptAsset = 0xA5,
        CreateFolder = 0xA6,
        CheckLuaSyntax = 0xA7,
        GetAssetPreview = 0xA8,
        CreatePrefab = 0xA9,
        InstantiatePrefab = 0xAA,
        ApplyPrefab = 0xAB,
        UnpackPrefab = 0xAC,
        GetPhysicsBackends = 0xAD,
        SetPhysicsBackend = 0xAE,
        MoveAsset = 0xAF,
        GetNetworkSettings = 0x51,
        SetNetworkSettings = 0x52,
        GetNetworkValidation = 0x53,
        GetEngineHealth = 0x50,
        // Host stats for the Profiler (since 1.28.0)
        GetEngineStats = 0x54,
        // The project's native plugins: loaded or left out, and why (since 1.37.0)
        GetPlugins = 0x55,
        // Building the project on the host's machine (since 1.38.0): all admin-only, and only on a host started with --allow-builds
        BuildList = 0x56,
        BuildDoctor = 0x57,
        BuildStart = 0x58,
        BuildCancel = 0x59,
        GetBuildState = 0x5A,
        // The archive of the last build, in chunks (since 1.40.0)
        BuildArtifact = 0x5B,
        // What the builds left on the host, and deleting some of it (since 1.41.0)
        BuildFiles = 0x5C,
        BuildDelete = 0x5D,
        // Changing the project's native plugins on the host (since 1.53.0)
        PluginStoreStart = 0x5E,
        GetPluginStore = 0x5F,
        // The profiler of a play host (since 1.54.0)
        StartProfile = 0xB6,
        StopProfile = 0xB7,
        GetProfile = 0xB8,
        GetComponentTypes = 0x60,
        AddComponent = 0x61,
        RemoveComponent = 0x62,
        SetComponentFields = 0x63,
        GetComponent = 0x64,
        GetLuaFields = 0x65,
        // Since 1.48.0: the entities of the running scene's store (docs/entities.html#editor), which are no GameObjects
        GetEntityComponentTypes = 0x66,
        ListStoreEntities = 0x67,
        GetStoreEntities = 0x68,
        SetStoreEntityComponent = 0x69,
        // Since 1.49.0: navigation meshes (docs/navigation.html#editor)
        BakeNavMesh = 0x6A,
        GetNavMesh = 0x6B,
        // Since 1.50.0: the state machines and behaviour trees of a running script (docs/decisions.html#editor)
        GetDecisions = 0x6C,
        // Since 1.51.0: a model's animations in the editor view (docs/animation.html#editor)
        GetAnimations = 0x6D,
        PreviewAnimation = 0x6E,
        GetProjectInfo = 0x70,
        SetProjectSettings = 0x71,
        SetStartupScene = 0x72,
        // The project's per-target build settings, build.targets (since 1.29.0)
        SetBuildTargets = 0x73,
        // The project's build-wide settings, build.strictFp (since 1.30.0) and build.icon (since 1.36.0)
        SetBuildSettings = 0x74,
        // Lua editor extensions (since 1.14.0; InvokeMenuItem since 1.15.0, InvokeInspectorAction since 1.16.0)
        ListEditorExtensions = 0x80,
        GetEditorUi = 0x81,
        InvokeMenuItem = 0x82,
        InvokeInspectorAction = 0x83,
        ReloadEditorExtensions = 0x84,
        Undo = 0x90,
        Redo = 0x91,
        BeginEditGroup = 0x92,
        EndEditGroup = 0x93,
        GetHistory = 0x94,
        GetAutosave = 0x95,
        RestoreAutosave = 0x96,
        DiscardAutosave = 0x97,
        // Since 1.52.0: before the client restarts the host
        FlushAutosave = 0x98,
        WritePlaySnapshot = 0xB0,
        SetPaused = 0xB1,
        Step = 0xB2,
        GetPlayState = 0xB3,
        SendInput = 0xB4,
        // One user shader's header and cook state (since 1.32.0)
        GetShaderInfo = 0xB5,
        Shutdown = 0xff
    };

    enum class ResponseType : uint8_t
    {
        Ok = 0x00,
        Error = 0x01,
        FrameData = 0x02,
        CameraPosition = 0x03,
        EntityTransform = 0x04,
        EntityList = 0x05,
        EntityCreated = 0x06,
        SceneData = 0x07,
        ScriptData = 0x08,
        EngineHealth = 0x09,
        AudioSamples = 0x0A,
        ServerInfo = 0x0B,
        Events = 0x0C,
        SceneInfo = 0x0D,
        ProjectInfo = 0x0E,
        Hierarchy = 0x0F,
        EntityData = 0x10,
        ComponentTypes = 0x11,
        ComponentAdded = 0x12,
        ComponentData = 0x13,
        LuaFields = 0x14,
        EditResult = 0x15,
        History = 0x16,
        Autosave = 0x17,
        FrameUpdate = 0x18,
        EditorCamera = 0x19,
        PickResult = 0x1A,
        Bounds = 0x1B,
        ErrorCoded = 0x1C,
        EditorExtensions = 0x1D,
        EditorUi = 0x1E,
        ExtensionResult = 0x1F,
        LuaSyntax = 0x20,
        SerializedEntities = 0x21,
        EntitiesCreated = 0x22,
        PhysicsBackends = 0x23,
        NetworkSettings = 0x24,
        NetworkValidation = 0x25,
        PrefabStageInfo = 0x26,
        EngineStats = 0x27,
        ShaderInfo = 0x28,
        PrefabOverrides = 0x29,
        Plugins = 0x2A,
        Build = 0x2B,
        BuildArtifact = 0x2C,
        // Since 1.43.0: the answer of PortOpen, PortData and PortClose
        Port = 0x2D,
        // Since 1.44.0: the answer of RemotePlayStart, RemotePlayStop and GetRemotePlay
        RemotePlay = 0x2E,
        // Since 1.47.0: the answer of PickEntities
        PickResults = 0x2F,
        // Since 1.48.0: the answers of GetEntityComponentTypes and ListStoreEntities; the third is that of GetStoreEntities and
        // SetStoreEntityComponent
        EntityComponentTypes = 0x30,
        StoreEntityList = 0x31,
        StoreEntities = 0x32,
        // Since 1.49.0: the answer of GetNavMesh
        NavMesh = 0x33,
        // Since 1.50.0: the answer of GetDecisions
        Decisions = 0x34,
        // Since 1.51.0: the answer of GetAnimations
        Animations = 0x35,
        // Since 1.53.0: the answer of PluginStoreStart and GetPluginStore
        PluginStore = 0x36,
        // Since 1.54.0: the answer of StartProfile, StopProfile and GetProfile
        Profile = 0x37,
        AssetList = 0xA0,
        AssetDetail = 0xA1,
        TextData = 0xA2,
        AssetCreated = 0xA3,
        AssetPreview = 0xA4,
        AssetsMoved = 0xA5,
        PlaySnapshot = 0xB0,
        PlayState = 0xB1
    };

#pragma pack(push, 1)

    struct Vec3
    {
        float x, y, z;
    };

    struct SetViewportSizeRequest
    {
        int32_t width;
        int32_t height;
    };

    struct SetCameraPositionRequest
    {
        float x, y, z;
    };

    struct FrameDataHeader
    {
        uint32_t width;
        uint32_t height;
        // followed by width * height * 4 bytes of RGBA8 pixel data, top row first, alpha 255, on every backend
        // (EditorServer::ReadFrame); width x height is the viewport size SetViewportSize set (default 1280x720)
    };

#pragma pack(pop)
}
