// Auto-generated from protocol.json by generate_cpp.py - do not edit
// Declarations only: the server's codecs are hand-written (editor-server/include/editor-server/Commands.hpp).
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace N2Engine::Editor::Protocol
{

// protocol.json's version (major.minor.patch); Hello sends it
inline constexpr const char *ProtocolVersion = "1.56.0";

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
    PickEntities = 0x4A,
    GetEntityBounds = 0x16,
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
    CreateEntity = 0x30,
    DestroyEntity = 0x31,
    SetEntityTransform = 0x32,
    GetEntityTransform = 0x33,
    GetAllEntities = 0x34,
    CreateEntityEx = 0x35,
    SetEntityParent = 0x36,
    SetEntityProperties = 0x37,
    DuplicateEntity = 0x38,
    SerializeEntities = 0x3B,
    InstantiateEntities = 0x3C,
    GetEntity = 0x39,
    SetLocalTransform = 0x3A,
    CreateScript = 0x40,
    RescanAssets = 0x41,
    RevertPrefabOverrides = 0x42,
    ApplyPrefabOverrides = 0x43,
    ListAssets = 0xA0,
    GetAssetInfo = 0xA1,
    SetImportSettings = 0xA2,
    ReadTextAsset = 0xA3,
    WriteTextAsset = 0xA4,
    CreateScriptAsset = 0xA5,
    CreateFolder = 0xA6,
    GetEngineHealth = 0x50,
    GetComponentTypes = 0x60,
    AddComponent = 0x61,
    RemoveComponent = 0x62,
    SetComponentFields = 0x63,
    GetComponent = 0x64,
    GetEntityComponentTypes = 0x66,
    ListStoreEntities = 0x67,
    GetStoreEntities = 0x68,
    SetStoreEntityComponent = 0x69,
    BakeNavMesh = 0x6A,
    GetNavMesh = 0x6B,
    GetDecisions = 0x6C,
    GetAnimations = 0x6D,
    PreviewAnimation = 0x6E,
    GetLuaFields = 0x65,
    GetProjectInfo = 0x70,
    SetProjectSettings = 0x71,
    SetStartupScene = 0x72,
    SetBuildTargets = 0x73,
    SetBuildSettings = 0x74,
    ListEditorExtensions = 0x80,
    GetEditorUi = 0x81,
    ReloadEditorExtensions = 0x84,
    InvokeMenuItem = 0x82,
    InvokeInspectorAction = 0x83,
    Undo = 0x90,
    Redo = 0x91,
    BeginEditGroup = 0x92,
    EndEditGroup = 0x93,
    GetHistory = 0x94,
    GetAutosave = 0x95,
    RestoreAutosave = 0x96,
    DiscardAutosave = 0x97,
    FlushAutosave = 0x98,
    WritePlaySnapshot = 0xB0,
    SetPaused = 0xB1,
    Step = 0xB2,
    GetPlayState = 0xB3,
    SendInput = 0xB4,
    Shutdown = 0xFF,
    SetEditorViewOptions = 0x17,
    CheckLuaSyntax = 0xA7,
    GetAssetPreview = 0xA8,
    CreatePrefab = 0xA9,
    InstantiatePrefab = 0xAA,
    ApplyPrefab = 0xAB,
    UnpackPrefab = 0xAC,
    GetPhysicsBackends = 0xAD,
    SetPhysicsBackend = 0xAE,
    GetNetworkSettings = 0x51,
    SetNetworkSettings = 0x52,
    GetNetworkValidation = 0x53,
    MoveAsset = 0xAF,
    OpenPrefabStage = 0x2A,
    SetPrefabStageMode = 0x2B,
    SavePrefabStage = 0x2C,
    ClosePrefabStage = 0x2D,
    GetPrefabStage = 0x2E,
    GetPrefabOverrides = 0x2F,
    GetEngineStats = 0x54,
    StartProfile = 0xB6,
    StopProfile = 0xB7,
    GetProfile = 0xB8,
    GetShaderInfo = 0xB5,
    GetPlugins = 0x55,
    BuildList = 0x56,
    BuildDoctor = 0x57,
    BuildStart = 0x58,
    BuildCancel = 0x59,
    BuildArtifact = 0x5B,
    BuildFiles = 0x5C,
    BuildDelete = 0x5D,
    PortOpen = 0x44,
    PortData = 0x45,
    PortClose = 0x46,
    PluginStoreStart = 0x5E,
    GetPluginStore = 0x5F,
    RemotePlayStart = 0x47,
    RemotePlayStop = 0x48,
    GetRemotePlay = 0x49,
    GetBuildState = 0x5A,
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
    AssetList = 0xA0,
    AssetDetail = 0xA1,
    TextData = 0xA2,
    AssetCreated = 0xA3,
    PlaySnapshot = 0xB0,
    PlayState = 0xB1,
    ErrorCoded = 0x1C,
    EditorExtensions = 0x1D,
    EditorUi = 0x1E,
    ExtensionResult = 0x1F,
    LuaSyntax = 0x20,
    AssetPreview = 0xA4,
    SerializedEntities = 0x21,
    EntitiesCreated = 0x22,
    PhysicsBackends = 0x23,
    NetworkSettings = 0x24,
    NetworkValidation = 0x25,
    AssetsMoved = 0xA5,
    PrefabStageInfo = 0x26,
    EngineStats = 0x27,
    ShaderInfo = 0x28,
    PrefabOverrides = 0x29,
    Plugins = 0x2A,
    Build = 0x2B,
    BuildArtifact = 0x2C,
    Port = 0x2D,
    RemotePlay = 0x2E,
    PickResults = 0x2F,
    EntityComponentTypes = 0x30,
    StoreEntityList = 0x31,
    StoreEntities = 0x32,
    NavMesh = 0x33,
    Decisions = 0x34,
    Animations = 0x35,
    PluginStore = 0x36,
    Profile = 0x37,
};

// Custom types
struct Vec3
{
    float x;
    float y;
    float z;
};

struct Quat
{
    float x;
    float y;
    float z;
    float w;
};

struct EntityInfo
{
    std::string id;
    std::string name;
};

struct SubsystemStatus
{
    std::string name;
    std::string state;
    std::string detail;
};

// Command request structures
struct SetViewportSizeCmd
{
    int32_t width;
    int32_t height;
};

struct HelloCmd
{
    std::string clientName;
    std::string protocolVersion;
    std::string token;
    bool errorCodes; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
    std::string user; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
    bool yield; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
};

struct PollEventsCmd
{
    uint32_t epoch;
    uint32_t afterSeq;
    uint32_t maxEvents;
};

struct RenderFrameIfChangedCmd
{
    uint32_t sinceRevision;
};

struct SetCameraPositionCmd
{
    float x;
    float y;
    float z;
};

struct SetEditorCameraCmd
{
    Vec3 position;
    Quat rotation;
    float fovY;
    bool orthographic;
    float orthoSize;
    float nearPlane;
    float farPlane;
};

struct PickEntityCmd
{
    float x;
    float y;
    bool includeInactive;
};

struct PickEntitiesCmd
{
    float x;
    float y;
    bool includeInactive;
    uint32_t maxHits;
};

struct GetEntityBoundsCmd
{
    std::string entityIds; // JSON: string[]
};

struct CreateSceneCmd
{
    std::string name;
};

struct LoadSceneCmd
{
    std::string sceneJson;
};

struct DeleteSceneCmd
{
    std::string sceneName;
};

struct OpenSceneCmd
{
    std::string path;
};

struct SaveSceneToFileCmd
{
    std::string path;
};

struct NewSceneCmd
{
    std::string path;
    std::string name;
};

struct CreateEntityCmd
{
    std::string name;
};

struct DestroyEntityCmd
{
    std::string entityId;
};

struct SetEntityTransformCmd
{
    std::string entityId;
    Vec3 position;
    Vec3 rotation;
    Vec3 scale;
};

struct GetEntityTransformCmd
{
    std::string entityId;
};

struct CreateEntityExCmd
{
    std::string name;
    std::string parentId;
    int32_t siblingIndex;
    std::string preset;
};

struct SetEntityParentCmd
{
    std::string entityId;
    std::string parentId;
    int32_t siblingIndex;
    bool keepWorldTransform;
};

struct SetEntityPropertiesCmd
{
    std::string entityId;
    std::string properties; // JSON: any
};

struct DuplicateEntityCmd
{
    std::string entityId;
};

struct SerializeEntitiesCmd
{
    std::string ids; // JSON: any
};

struct InstantiateEntitiesCmd
{
    std::string clipboard;
    std::string parentId;
    int32_t siblingIndex;
    bool keepExternalRefs;
};

struct GetEntityCmd
{
    std::string entityId;
};

struct SetLocalTransformCmd
{
    std::string entityId;
    Vec3 position;
    Quat rotation;
    Vec3 scale;
};

struct CreateScriptCmd
{
    std::string name;
};

struct RevertPrefabOverridesCmd
{
    std::string entityId;
    std::string targets; // JSON: any
};

struct ApplyPrefabOverridesCmd
{
    std::string entityId;
    std::string targets; // JSON: any
    int32_t level;
};

struct ListAssetsCmd
{
    std::string folder;
    bool recursive;
};

struct GetAssetInfoCmd
{
    std::string uuidOrPath;
};

struct SetImportSettingsCmd
{
    std::string path;
    std::string customData; // JSON: any
};

struct ReadTextAssetCmd
{
    std::string path;
};

struct WriteTextAssetCmd
{
    std::string path;
    std::string text;
};

struct CreateScriptAssetCmd
{
    std::string path;
    std::string className;
};

struct CreateFolderCmd
{
    std::string path;
};

struct AddComponentCmd
{
    std::string entityId;
    std::string typeName;
};

struct RemoveComponentCmd
{
    std::string entityId;
    std::string componentId;
};

struct SetComponentFieldsCmd
{
    std::string entityId;
    std::string componentId;
    std::string values; // JSON: any
};

struct GetComponentCmd
{
    std::string entityId;
    std::string componentId;
};

struct ListStoreEntitiesCmd
{
    std::string components; // JSON: string[]
    uint32_t maxEntities;
};

struct GetStoreEntitiesCmd
{
    std::string entities; // JSON: string[]
};

struct SetStoreEntityComponentCmd
{
    std::string entity;
    std::string component;
    std::string value; // JSON: any
};

struct BakeNavMeshCmd
{
    std::string entityId;
    std::string componentId;
    std::string path;
    bool overwrite;
};

struct GetNavMeshCmd
{
    std::string entityId;
    std::string componentId;
    uint32_t maxTriangles;
};

struct GetDecisionsCmd
{
    std::string entityId;
    std::string componentId;
};

struct GetAnimationsCmd
{
    std::string entityId;
    std::string componentId;
};

struct PreviewAnimationCmd
{
    std::string entityId;
    std::string componentId;
    std::string clip;
    float time;
};

struct GetLuaFieldsCmd
{
    std::string entityId;
    std::string componentId;
};

struct SetProjectSettingsCmd
{
    std::string settings; // JSON: any
};

struct SetStartupSceneCmd
{
    std::string path;
};

struct SetBuildTargetsCmd
{
    std::string targets; // JSON: any
};

struct SetBuildSettingsCmd
{
    std::string settings; // JSON: any
};

struct InvokeMenuItemCmd
{
    std::string itemId;
    std::string selection; // JSON: any
    std::string params; // JSON: any
    uint32_t uiRevision;
};

struct InvokeInspectorActionCmd
{
    std::string componentId;
    std::string actionId;
    std::string params; // JSON: any
    uint32_t uiRevision;
};

struct BeginEditGroupCmd
{
    std::string label;
};

struct WritePlaySnapshotCmd
{
    std::string scenePath;
};

struct SetPausedCmd
{
    bool paused;
};

struct StepCmd
{
    uint32_t frames;
};

struct SendInputCmd
{
    std::string events; // JSON: InputEvent[]
};

struct SetEditorViewOptionsCmd
{
    bool wireframe;
    bool ui;
    uint32_t uiWidth;
    uint32_t uiHeight;
};

struct CheckLuaSyntaxCmd
{
    std::string text;
    std::string chunkName;
};

struct GetAssetPreviewCmd
{
    std::string uuidOrPath;
    uint32_t maxSize;
};

struct CreatePrefabCmd
{
    std::string entityId;
    std::string path;
    bool overwrite;
};

struct InstantiatePrefabCmd
{
    std::string uuidOrPath;
    std::string parentId;
    int32_t siblingIndex;
    bool hasPosition;
    Vec3 position;
};

struct ApplyPrefabCmd
{
    std::string entityId;
};

struct UnpackPrefabCmd
{
    std::string entityId;
    bool completely; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
};

struct SetPhysicsBackendCmd
{
    std::string backend;
};

struct SetNetworkSettingsCmd
{
    std::string preset;
    std::string settings; // JSON: any
};

struct GetNetworkValidationCmd
{
    std::string preset;
};

struct MoveAssetCmd
{
    std::string moves; // JSON: AssetMove[]
};

struct OpenPrefabStageCmd
{
    std::string uuidOrPath;
    std::string mode;
    std::string anchorEntityId;
};

struct SetPrefabStageModeCmd
{
    std::string mode;
};

struct ClosePrefabStageCmd
{
    bool discard;
};

struct GetPrefabOverridesCmd
{
    std::string entityId;
};

struct GetEngineStatsCmd
{
    uint32_t sinceFrame;
};

struct StartProfileCmd
{
    std::string options; // JSON: ProfileOptions
};

struct GetProfileCmd
{
    uint32_t id;
    uint32_t offset;
    uint32_t maxBytes;
};

struct GetShaderInfoCmd
{
    std::string uuidOrPath;
};

struct BuildDoctorCmd
{
    std::string target;
};

struct BuildStartCmd
{
    std::string target;
    std::string config;
    std::string archive;
    bool serve;
};

struct BuildArtifactCmd
{
    uint32_t buildId;
    uint32_t offset;
    uint32_t maxBytes;
};

struct BuildDeleteCmd
{
    std::string ids; // JSON: string[]
};

struct PortOpenCmd
{
    std::string target; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
};

struct PortDataCmd
{
    uint32_t stream;
    uint32_t maxBytes;
    std::vector<uint8_t> data;
};

struct PortCloseCmd
{
    uint32_t stream;
};

struct PluginStoreStartCmd
{
    std::string action;
    std::string name;
    std::string version;
};

struct RemotePlayStartCmd
{
    std::string scenePath;
    std::string codec;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t bitrateKbps;
};

struct GetBuildStateCmd
{
    uint32_t afterSeq;
};

// Response structures
struct FrameDataData
{
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> pixels;
};

struct AudioSamplesData
{
    uint32_t sampleRate;
    uint32_t channels;
    std::string sampleFormat;
    uint32_t frameCount;
    uint32_t droppedFrames;
    std::vector<uint8_t> samples;
};

struct ServerInfoData
{
    std::string protocolVersion;
    std::string engineVersion;
    std::string capabilities; // JSON: string[]
    bool projectLoaded;
    bool readOnly; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
    std::string user; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
    std::string role; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
};

struct EventsData
{
    uint32_t epoch;
    uint32_t nextSeq;
    uint32_t dropped;
    std::string events; // JSON: EditorEvent[]
};

struct FrameUpdateData
{
    uint32_t revision;
    bool modified;
    uint32_t width;
    uint32_t height;
    std::vector<uint8_t> pixels;
};

struct CameraPositionData
{
    float x;
    float y;
    float z;
};

struct EditorCameraData
{
    Vec3 position;
    Quat rotation;
    float fovY;
    bool orthographic;
    float orthoSize;
    float nearPlane;
    float farPlane;
    std::array<float, 16> view;
    std::array<float, 16> projection;
};

struct PickResultData
{
    std::string entityId;
    Vec3 point;
    float distance;
    Vec3 normal; // optional trailing: the default (false, 0, empty or a zero vector) when the payload ends before it
};

struct PickResultsData
{
    std::string hits; // JSON: PickHitInfo[]
};

struct BoundsData
{
    std::string bounds; // JSON: EntityBounds[]
};

struct SceneDataData
{
    std::string sceneJson;
};

struct SceneInfoData
{
    std::string path;
    std::string name;
    std::string uuid;
    uint32_t revision;
    uint32_t savedRevision;
};

struct HierarchyData
{
    uint32_t revision;
    std::string nodes; // JSON: HierarchyNode[]
};

struct EntityCreatedData
{
    std::string entityId;
};

struct EntityTransformData
{
    Vec3 position;
    Vec3 rotation;
    Vec3 scale;
};

struct EntityListData
{
    uint32_t count;
    std::vector<EntityInfo> entities;
};

struct SerializedEntitiesData
{
    std::string clipboard; // JSON: ClipboardPayload
};

struct EntitiesCreatedData
{
    std::string ids; // JSON: string[]
};

struct EntityDataData
{
    std::string entity; // JSON: EntityDetails
    std::array<float, 16> worldMatrix;
};

struct ScriptDataData
{
    std::string scriptTemplate;
};

struct AssetListData
{
    std::string folders; // JSON: string[]
    std::string assets; // JSON: AssetInfo[]
};

struct AssetDetailData
{
    std::string info; // JSON: AssetDetails
};

struct TextDataData
{
    std::string text;
};

struct AssetCreatedData
{
    std::string path;
    std::string uuid;
};

struct EngineHealthData
{
    bool healthy;
    uint32_t count;
    std::vector<SubsystemStatus> subsystems;
};

struct ComponentTypesData
{
    std::string types; // JSON: ComponentSchema[]
};

struct ComponentAddedData
{
    std::string componentId;
    std::string values; // JSON: any
};

struct ComponentDataData
{
    std::string values; // JSON: any
};

struct EntityComponentTypesData
{
    std::string info; // JSON: EntityComponentTypesInfo
};

struct StoreEntityListData
{
    std::string list; // JSON: StoreEntityListInfo
};

struct StoreEntitiesData
{
    std::string entities; // JSON: StoreEntityInfo[]
};

struct NavMeshData
{
    std::string info; // JSON: NavMeshInfo
    std::vector<uint8_t> triangles;
};

struct DecisionsData
{
    std::string decisions; // JSON: DecisionInfo[]
};

struct AnimationsData
{
    std::string info; // JSON: AnimationsInfo
};

struct LuaFieldsData
{
    std::string schema; // JSON: ComponentSchema
};

struct ProjectInfoData
{
    std::string rootPath;
    std::string userDataPath;
    std::string project; // JSON: ProjectFile
};

struct EditorExtensionsData
{
    std::string info; // JSON: EditorExtensionsInfo
};

struct EditorUiData
{
    std::string ui; // JSON: EditorUiInfo
};

struct ExtensionResultData
{
    std::string label;
    uint32_t revision;
    bool canUndo;
    bool canRedo;
    uint32_t savedRevision;
    std::string result; // JSON: ExtensionResultInfo
};

struct EditResultData
{
    std::string label;
    uint32_t revision;
    bool canUndo;
    bool canRedo;
    uint32_t savedRevision;
};

struct HistoryData
{
    uint32_t cursor;
    std::string entries; // JSON: HistoryEntry[]
};

struct AutosaveData
{
    std::string info; // JSON: AutosaveInfo
};

struct PlaySnapshotData
{
    std::string file;
};

struct PlayStateData
{
    std::string state;
    uint32_t frame;
    float time;
};

struct LuaSyntaxData
{
    std::string result; // JSON: LuaSyntaxResult
};

struct AssetPreviewData
{
    std::string info; // JSON: AssetPreviewInfo
    std::vector<uint8_t> pixels;
};

struct PhysicsBackendsData
{
    std::string info; // JSON: PhysicsBackendsInfo
};

struct NetworkSettingsData
{
    std::string info; // JSON: NetworkSettingsInfo
};

struct NetworkValidationData
{
    std::string report; // JSON: NetworkValidationReport
};

struct AssetsMovedData
{
    std::string result; // JSON: AssetsMovedResult
};

struct PrefabStageInfoData
{
    std::string info; // JSON: PrefabStageInfo
};

struct PrefabOverridesData
{
    std::string info; // JSON: PrefabOverridesInfo
};

struct EngineStatsData
{
    std::string stats; // JSON: EngineStats
};

struct ProfileData
{
    std::string info; // JSON: ProfileInfo
    std::vector<uint8_t> data;
};

struct ShaderInfoData
{
    std::string info; // JSON: ShaderInfo
};

struct PluginsData
{
    std::string info; // JSON: PluginsInfo
};

struct BuildData
{
    std::string info; // JSON: BuildInfo
};

struct BuildArtifactData
{
    std::string info; // JSON: BuildArtifactInfo
    std::vector<uint8_t> data;
};

struct PortData
{
    std::string info; // JSON: PortInfo
    std::vector<uint8_t> data;
};

struct PluginStoreData
{
    std::string info; // JSON: PluginStoreInfo
};

struct RemotePlayData
{
    std::string info; // JSON: RemotePlayInfo
};

struct ErrorCodedData
{
    std::string message;
    std::string code;
};

} // namespace N2Engine::Editor::Protocol
