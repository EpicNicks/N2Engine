#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <functional>
#include <map>
#include <string>

#include <nlohmann/json.hpp>

#include <editor-server/Commands.hpp>
#include <editor-server/EditorServer.hpp>
#include <editor-server/Protocol.hpp>
#include <editor-server/Serialization.hpp>

#include "ProtocolVectors.hpp"

using namespace N2Engine::Editor;
// ordered_json: a request's fields go on the wire in the order protocol.json lists them
using spec_json = nlohmann::ordered_json;

// protocol.json is the spec the client generators read; the server's hand-written Protocol.hpp and command
// deserializers must agree with it, or a generated client talks past the server
namespace
{
    spec_json LoadSpec()
    {
        std::ifstream file(N2_PROTOCOL_JSON);
        if (!file)
        {
            ADD_FAILURE() << "can't open " << N2_PROTOCOL_JSON;
            return spec_json::object();
        }
        return spec_json::parse(file);
    }

    int ParseId(const spec_json &id)
    {
        return std::stoi(id.get<std::string>(), nullptr, 16);
    }

    const std::map<std::string, CommandType> &ServerCommands()
    {
        static const std::map<std::string, CommandType> commands = {
            {"RenderFrame", CommandType::RenderFrame},
            {"SetViewportSize", CommandType::SetViewportSize},
            {"GetAudio", CommandType::GetAudio},
            {"Hello", CommandType::Hello},
            {"PollEvents", CommandType::PollEvents},
            {"RenderFrameIfChanged", CommandType::RenderFrameIfChanged},
            {"SetCameraPosition", CommandType::SetCameraPosition},
            {"GetCameraPosition", CommandType::GetCameraPosition},
            {"SetEditorCamera", CommandType::SetEditorCamera},
            {"GetEditorCamera", CommandType::GetEditorCamera},
            {"SetEditorViewOptions",CommandType::SetEditorViewOptions},
            {"CheckLuaSyntax",CommandType::CheckLuaSyntax},
            {"GetAssetPreview",CommandType::GetAssetPreview},
            {"WritePlaySnapshot", CommandType::WritePlaySnapshot},
            {"SetPaused", CommandType::SetPaused},
            {"Step", CommandType::Step},
            {"GetPlayState", CommandType::GetPlayState},
            {"SendInput", CommandType::SendInput},
            {"PickEntity", CommandType::PickEntity},
            {"PickEntities", CommandType::PickEntities},
            {"GetEntityComponentTypes", CommandType::GetEntityComponentTypes},
            {"ListStoreEntities", CommandType::ListStoreEntities},
            {"GetStoreEntities", CommandType::GetStoreEntities},
            {"SetStoreEntityComponent", CommandType::SetStoreEntityComponent},
            {"BakeNavMesh", CommandType::BakeNavMesh},
            {"GetNavMesh", CommandType::GetNavMesh},
            {"GetDecisions", CommandType::GetDecisions},
            {"GetAnimations", CommandType::GetAnimations},
            {"PreviewAnimation", CommandType::PreviewAnimation},
            {"GetEntityBounds", CommandType::GetEntityBounds},
            {"CreateScene", CommandType::CreateScene},
            {"LoadScene", CommandType::LoadScene},
            {"SaveScene", CommandType::SaveScene},
            {"DeleteScene", CommandType::DeleteScene},
            {"GetCurrentScene", CommandType::GetCurrentScene},
            {"OpenScene", CommandType::OpenScene},
            {"SaveSceneToFile", CommandType::SaveSceneToFile},
            {"NewScene", CommandType::NewScene},
            {"GetHierarchy", CommandType::GetHierarchy},
            {"GetOpenScene", CommandType::GetOpenScene},
            {"CreateEntity", CommandType::CreateEntity},
            {"DestroyEntity", CommandType::DestroyEntity},
            {"SetEntityTransform", CommandType::SetEntityTransform},
            {"GetEntityTransform", CommandType::GetEntityTransform},
            {"GetAllEntities", CommandType::GetAllEntities},
            {"CreateEntityEx", CommandType::CreateEntityEx},
            {"SetEntityParent", CommandType::SetEntityParent},
            {"SetEntityProperties", CommandType::SetEntityProperties},
            {"DuplicateEntity", CommandType::DuplicateEntity},
            {"SerializeEntities", CommandType::SerializeEntities},
            {"InstantiateEntities", CommandType::InstantiateEntities},
            {"CreatePrefab", CommandType::CreatePrefab},
            {"InstantiatePrefab", CommandType::InstantiatePrefab},
            {"ApplyPrefab", CommandType::ApplyPrefab},
            {"UnpackPrefab", CommandType::UnpackPrefab},
            {"GetPhysicsBackends", CommandType::GetPhysicsBackends},
            {"SetPhysicsBackend", CommandType::SetPhysicsBackend},
            {"MoveAsset", CommandType::MoveAsset},
            {"OpenPrefabStage", CommandType::OpenPrefabStage},
            {"SetPrefabStageMode", CommandType::SetPrefabStageMode},
            {"SavePrefabStage", CommandType::SavePrefabStage},
            {"ClosePrefabStage", CommandType::ClosePrefabStage},
            {"GetPrefabStage", CommandType::GetPrefabStage},
            {"GetPrefabOverrides", CommandType::GetPrefabOverrides},
            {"RevertPrefabOverrides", CommandType::RevertPrefabOverrides},
            {"ApplyPrefabOverrides", CommandType::ApplyPrefabOverrides},
            {"GetEngineStats", CommandType::GetEngineStats},
            {"GetNetworkSettings", CommandType::GetNetworkSettings},
            {"SetNetworkSettings", CommandType::SetNetworkSettings},
            {"GetNetworkValidation", CommandType::GetNetworkValidation},
            {"GetEntity", CommandType::GetEntity},
            {"SetLocalTransform", CommandType::SetLocalTransform},
            {"CreateScript", CommandType::CreateScript},
            {"RescanAssets", CommandType::RescanAssets},
            {"ListAssets", CommandType::ListAssets},
            {"GetAssetInfo", CommandType::GetAssetInfo},
            {"GetShaderInfo", CommandType::GetShaderInfo},
            {"GetPlugins", CommandType::GetPlugins},
            {"BuildList", CommandType::BuildList},
            {"BuildDoctor", CommandType::BuildDoctor},
            {"BuildStart", CommandType::BuildStart},
            {"BuildCancel", CommandType::BuildCancel},
            {"GetBuildState", CommandType::GetBuildState},
            {"BuildArtifact", CommandType::BuildArtifact},
            {"BuildFiles", CommandType::BuildFiles},
            {"BuildDelete", CommandType::BuildDelete},
            {"PluginStoreStart", CommandType::PluginStoreStart},
            {"GetPluginStore", CommandType::GetPluginStore},
            {"StartProfile", CommandType::StartProfile},
            {"StopProfile", CommandType::StopProfile},
            {"GetProfile", CommandType::GetProfile},
            {"PortOpen", CommandType::PortOpen},
            {"PortData", CommandType::PortData},
            {"PortClose", CommandType::PortClose},
            {"RemotePlayStart", CommandType::RemotePlayStart},
            {"RemotePlayStop", CommandType::RemotePlayStop},
            {"GetRemotePlay", CommandType::GetRemotePlay},
            {"SetImportSettings", CommandType::SetImportSettings},
            {"ReadTextAsset", CommandType::ReadTextAsset},
            {"WriteTextAsset", CommandType::WriteTextAsset},
            {"CreateScriptAsset", CommandType::CreateScriptAsset},
            {"CreateFolder", CommandType::CreateFolder},
            {"GetEngineHealth", CommandType::GetEngineHealth},
            {"GetComponentTypes", CommandType::GetComponentTypes},
            {"AddComponent", CommandType::AddComponent},
            {"RemoveComponent", CommandType::RemoveComponent},
            {"SetComponentFields", CommandType::SetComponentFields},
            {"GetComponent", CommandType::GetComponent},
            {"GetLuaFields", CommandType::GetLuaFields},
            {"GetProjectInfo", CommandType::GetProjectInfo},
            {"SetProjectSettings", CommandType::SetProjectSettings},
            {"SetStartupScene", CommandType::SetStartupScene},
            {"SetBuildTargets", CommandType::SetBuildTargets},
            {"SetBuildSettings", CommandType::SetBuildSettings},
            {"ListEditorExtensions", CommandType::ListEditorExtensions},
            {"GetEditorUi", CommandType::GetEditorUi},
            {"InvokeMenuItem", CommandType::InvokeMenuItem},
            {"InvokeInspectorAction", CommandType::InvokeInspectorAction},
            {"ReloadEditorExtensions", CommandType::ReloadEditorExtensions},
            {"Undo", CommandType::Undo},
            {"Redo", CommandType::Redo},
            {"BeginEditGroup", CommandType::BeginEditGroup},
            {"EndEditGroup", CommandType::EndEditGroup},
            {"GetHistory", CommandType::GetHistory},
            {"GetAutosave", CommandType::GetAutosave},
            {"RestoreAutosave", CommandType::RestoreAutosave},
            {"DiscardAutosave", CommandType::DiscardAutosave},
            {"FlushAutosave", CommandType::FlushAutosave},
            {"Shutdown", CommandType::Shutdown},
        };
        return commands;
    }

    const std::map<std::string, ResponseType> &ServerResponses()
    {
        static const std::map<std::string, ResponseType> responses = {
            {"Ok", ResponseType::Ok},
            {"Error", ResponseType::Error},
            {"ErrorCoded", ResponseType::ErrorCoded},
            {"FrameData", ResponseType::FrameData},
            {"CameraPosition", ResponseType::CameraPosition},
            {"EntityTransform", ResponseType::EntityTransform},
            {"EntityList", ResponseType::EntityList},
            {"EntityCreated", ResponseType::EntityCreated},
            {"SceneData", ResponseType::SceneData},
            {"ScriptData", ResponseType::ScriptData},
            {"EngineHealth", ResponseType::EngineHealth},
            {"AudioSamples", ResponseType::AudioSamples},
            {"ServerInfo", ResponseType::ServerInfo},
            {"Events", ResponseType::Events},
            {"SceneInfo", ResponseType::SceneInfo},
            {"ProjectInfo", ResponseType::ProjectInfo},
            {"Hierarchy", ResponseType::Hierarchy},
            {"EntityData", ResponseType::EntityData},
            {"ComponentTypes", ResponseType::ComponentTypes},
            {"ComponentAdded", ResponseType::ComponentAdded},
            {"ComponentData", ResponseType::ComponentData},
            {"LuaFields", ResponseType::LuaFields},
            {"EditResult", ResponseType::EditResult},
            {"History", ResponseType::History},
            {"Autosave", ResponseType::Autosave},
            {"FrameUpdate", ResponseType::FrameUpdate},
            {"EditorCamera", ResponseType::EditorCamera},
            {"LuaSyntax",ResponseType::LuaSyntax},
            {"SerializedEntities", ResponseType::SerializedEntities},
            {"EntitiesCreated", ResponseType::EntitiesCreated},
            {"PhysicsBackends", ResponseType::PhysicsBackends},
            {"AssetsMoved", ResponseType::AssetsMoved},
            {"PrefabStageInfo", ResponseType::PrefabStageInfo},
            {"EngineStats", ResponseType::EngineStats},
            {"NetworkSettings", ResponseType::NetworkSettings},
            {"NetworkValidation", ResponseType::NetworkValidation},
            {"AssetPreview",ResponseType::AssetPreview},
            {"PickResult", ResponseType::PickResult},
            {"PickResults", ResponseType::PickResults},
            {"EntityComponentTypes", ResponseType::EntityComponentTypes},
            {"StoreEntityList", ResponseType::StoreEntityList},
            {"StoreEntities", ResponseType::StoreEntities},
            {"NavMesh", ResponseType::NavMesh},
            {"Decisions", ResponseType::Decisions},
            {"Animations", ResponseType::Animations},
            {"Bounds", ResponseType::Bounds},
            {"PlaySnapshot", ResponseType::PlaySnapshot},
            {"PlayState", ResponseType::PlayState},
            {"AssetList", ResponseType::AssetList},
            {"AssetDetail", ResponseType::AssetDetail},
            {"ShaderInfo", ResponseType::ShaderInfo},
            {"Plugins", ResponseType::Plugins},
            {"BuildArtifact", ResponseType::BuildArtifact},
            {"Port", ResponseType::Port},
            {"RemotePlay", ResponseType::RemotePlay},
            {"Build", ResponseType::Build},
            {"PrefabOverrides", ResponseType::PrefabOverrides},
            {"TextData", ResponseType::TextData},
            {"AssetCreated", ResponseType::AssetCreated},
            {"EditorExtensions", ResponseType::EditorExtensions},
            {"EditorUi", ResponseType::EditorUi},
            {"ExtensionResult", ResponseType::ExtensionResult},
            {"PluginStore", ResponseType::PluginStore},
            {"Profile", ResponseType::Profile},
        };
        return responses;
    }

    using Deserializer = std::function<void(Protocol::BufferReader &)>;

    // The server's deserializer for each command that has request fields in the spec
    const std::map<std::string, Deserializer> &ServerDeserializers()
    {
        using namespace Protocol;
        static const std::map<std::string, Deserializer> deserializers = {
            {"SetViewportSize", [](BufferReader &r) { (void)SetViewportSizeCmd::Deserialize(r); }},
            {"Hello", [](BufferReader &r) { (void)HelloCmd::Deserialize(r); }},
            {"PollEvents", [](BufferReader &r) { (void)PollEventsCmd::Deserialize(r); }},
            {"RenderFrameIfChanged", [](BufferReader &r) { (void)RenderFrameIfChangedCmd::Deserialize(r); }},
            {"SetCameraPosition", [](BufferReader &r) { (void)SetCameraPositionCmd::Deserialize(r); }},
            {"SetEditorCamera", [](BufferReader &r) { (void)SetEditorCameraCmd::Deserialize(r); }},
            {"SetEditorViewOptions",[](BufferReader &r){(void)SetEditorViewOptionsCmd::Deserialize(r);}},
            {"CheckLuaSyntax",[](BufferReader &r){(void)CheckLuaSyntaxCmd::Deserialize(r);}},
            {"GetAssetPreview",[](BufferReader &r){(void)GetAssetPreviewCmd::Deserialize(r);}},
            {"WritePlaySnapshot", [](BufferReader &r) { (void)WritePlaySnapshotCmd::Deserialize(r); }},
            {"SetPaused", [](BufferReader &r) { (void)SetPausedCmd::Deserialize(r); }},
            {"Step", [](BufferReader &r) { (void)StepCmd::Deserialize(r); }},
            {"SendInput", [](BufferReader &r) { (void)SendInputCmd::Deserialize(r); }},
            {"PickEntity", [](BufferReader &r) { (void)PickEntityCmd::Deserialize(r); }},
            {"PickEntities", [](BufferReader &r) { (void)PickEntitiesCmd::Deserialize(r); }},
            {"ListStoreEntities", [](BufferReader &r) { (void)ListStoreEntitiesCmd::Deserialize(r); }},
            {"GetStoreEntities", [](BufferReader &r) { (void)GetStoreEntitiesCmd::Deserialize(r); }},
            {"SetStoreEntityComponent", [](BufferReader &r) { (void)SetStoreEntityComponentCmd::Deserialize(r); }},
            {"BakeNavMesh", [](BufferReader &r) { (void)BakeNavMeshCmd::Deserialize(r); }},
            {"GetNavMesh", [](BufferReader &r) { (void)GetNavMeshCmd::Deserialize(r); }},
            {"GetDecisions", [](BufferReader &r) { (void)GetDecisionsCmd::Deserialize(r); }},
            {"GetAnimations", [](BufferReader &r) { (void)GetAnimationsCmd::Deserialize(r); }},
            {"PreviewAnimation", [](BufferReader &r) { (void)PreviewAnimationCmd::Deserialize(r); }},
            {"GetEntityBounds", [](BufferReader &r) { (void)GetEntityBoundsCmd::Deserialize(r); }},
            {"ListAssets", [](BufferReader &r) { (void)ListAssetsCmd::Deserialize(r); }},
            {"GetAssetInfo", [](BufferReader &r) { (void)GetAssetInfoCmd::Deserialize(r); }},
            {"GetShaderInfo", [](BufferReader &r) { (void)GetShaderInfoCmd::Deserialize(r); }},
            {"SetImportSettings", [](BufferReader &r) { (void)SetImportSettingsCmd::Deserialize(r); }},
            {"ReadTextAsset", [](BufferReader &r) { (void)ReadTextAssetCmd::Deserialize(r); }},
            {"WriteTextAsset", [](BufferReader &r) { (void)WriteTextAssetCmd::Deserialize(r); }},
            {"CreateScriptAsset", [](BufferReader &r) { (void)CreateScriptAssetCmd::Deserialize(r); }},
            {"CreateFolder", [](BufferReader &r) { (void)CreateFolderCmd::Deserialize(r); }},
            {"CreateScene", [](BufferReader &r) { (void)CreateSceneCmd::Deserialize(r); }},
            {"LoadScene", [](BufferReader &r) { (void)LoadSceneCmd::Deserialize(r); }},
            {"DeleteScene", [](BufferReader &r) { (void)DeleteSceneCmd::Deserialize(r); }},
            {"CreateEntity", [](BufferReader &r) { (void)CreateEntityCmd::Deserialize(r); }},
            {"DestroyEntity", [](BufferReader &r) { (void)DestroyEntityCmd::Deserialize(r); }},
            {"SetEntityTransform", [](BufferReader &r) { (void)SetEntityTransformCmd::Deserialize(r); }},
            {"GetEntityTransform", [](BufferReader &r) { (void)GetEntityTransformCmd::Deserialize(r); }},
            {"CreateEntityEx", [](BufferReader &r) { (void)CreateEntityExCmd::Deserialize(r); }},
            {"SetEntityParent", [](BufferReader &r) { (void)SetEntityParentCmd::Deserialize(r); }},
            {"SetEntityProperties", [](BufferReader &r) { (void)SetEntityPropertiesCmd::Deserialize(r); }},
            {"DuplicateEntity", [](BufferReader &r) { (void)DuplicateEntityCmd::Deserialize(r); }},
            {"SerializeEntities", [](BufferReader &r) { (void)SerializeEntitiesCmd::Deserialize(r); }},
            {"InstantiateEntities", [](BufferReader &r) { (void)InstantiateEntitiesCmd::Deserialize(r); }},
            {"CreatePrefab", [](BufferReader &r) { (void)CreatePrefabCmd::Deserialize(r); }},
            {"InstantiatePrefab", [](BufferReader &r) { (void)InstantiatePrefabCmd::Deserialize(r); }},
            {"ApplyPrefab", [](BufferReader &r) { (void)ApplyPrefabCmd::Deserialize(r); }},
            {"UnpackPrefab", [](BufferReader &r) { (void)UnpackPrefabCmd::Deserialize(r); }},
            {"GetPrefabOverrides", [](BufferReader &r) { (void)GetPrefabOverridesCmd::Deserialize(r); }},
            {"RevertPrefabOverrides", [](BufferReader &r) { (void)RevertPrefabOverridesCmd::Deserialize(r); }},
            {"ApplyPrefabOverrides", [](BufferReader &r) { (void)ApplyPrefabOverridesCmd::Deserialize(r); }},
            {"SetPhysicsBackend", [](BufferReader &r) { (void)SetPhysicsBackendCmd::Deserialize(r); }},
            {"MoveAsset", [](BufferReader &r) { (void)MoveAssetCmd::Deserialize(r); }},
            {"OpenPrefabStage", [](BufferReader &r) { (void)OpenPrefabStageCmd::Deserialize(r); }},
            {"SetPrefabStageMode", [](BufferReader &r) { (void)SetPrefabStageModeCmd::Deserialize(r); }},
            {"ClosePrefabStage", [](BufferReader &r) { (void)ClosePrefabStageCmd::Deserialize(r); }},
            {"SetNetworkSettings", [](BufferReader &r) { (void)SetNetworkSettingsCmd::Deserialize(r); }},
            {"GetNetworkValidation", [](BufferReader &r) { (void)GetNetworkValidationCmd::Deserialize(r); }},
            {"GetEngineStats", [](BufferReader &r) { (void)GetEngineStatsCmd::Deserialize(r); }},
            {"GetEntity", [](BufferReader &r) { (void)GetEntityCmd::Deserialize(r); }},
            {"SetLocalTransform", [](BufferReader &r) { (void)SetLocalTransformCmd::Deserialize(r); }},
            {"AddComponent", [](BufferReader &r) { (void)AddComponentCmd::Deserialize(r); }},
            {"RemoveComponent", [](BufferReader &r) { (void)RemoveComponentCmd::Deserialize(r); }},
            {"SetComponentFields", [](BufferReader &r) { (void)SetComponentFieldsCmd::Deserialize(r); }},
            {"GetComponent", [](BufferReader &r) { (void)GetComponentCmd::Deserialize(r); }},
            {"GetLuaFields", [](BufferReader &r) { (void)GetLuaFieldsCmd::Deserialize(r); }},
            {"CreateScript", [](BufferReader &r) { (void)CreateScriptCmd::Deserialize(r); }},
            {"OpenScene", [](BufferReader &r) { (void)OpenSceneCmd::Deserialize(r); }},
            {"SaveSceneToFile", [](BufferReader &r) { (void)SaveSceneToFileCmd::Deserialize(r); }},
            {"NewScene", [](BufferReader &r) { (void)NewSceneCmd::Deserialize(r); }},
            {"SetProjectSettings", [](BufferReader &r) { (void)SetProjectSettingsCmd::Deserialize(r); }},
            {"SetStartupScene", [](BufferReader &r) { (void)SetStartupSceneCmd::Deserialize(r); }},
            {"BuildDoctor", [](BufferReader &r) { (void)BuildDoctorCmd::Deserialize(r); }},
            {"BuildStart", [](BufferReader &r) { (void)BuildStartCmd::Deserialize(r); }},
            {"GetBuildState", [](BufferReader &r) { (void)GetBuildStateCmd::Deserialize(r); }},
            {"BuildArtifact", [](BufferReader &r) { (void)BuildArtifactCmd::Deserialize(r); }},
            {"BuildDelete", [](BufferReader &r) { (void)BuildDeleteCmd::Deserialize(r); }},
            {"PluginStoreStart", [](BufferReader &r) { (void)PluginStoreStartCmd::Deserialize(r); }},
            {"StartProfile", [](BufferReader &r) { (void)StartProfileCmd::Deserialize(r); }},
            {"GetProfile", [](BufferReader &r) { (void)GetProfileCmd::Deserialize(r); }},
            {"PortOpen", [](BufferReader &r) { (void)PortOpenCmd::Deserialize(r); }},
            {"PortData", [](BufferReader &r) { (void)PortDataCmd::Deserialize(r); }},
            {"RemotePlayStart", [](BufferReader &r) { (void)RemotePlayStartCmd::Deserialize(r); }},
            {"PortClose", [](BufferReader &r) { (void)PortCloseCmd::Deserialize(r); }},
            {"SetBuildTargets", [](BufferReader &r) { (void)SetBuildTargetsCmd::Deserialize(r); }},
            {"SetBuildSettings", [](BufferReader &r) { (void)SetBuildSettingsCmd::Deserialize(r); }},
            {"BeginEditGroup", [](BufferReader &r) { (void)BeginEditGroupCmd::Deserialize(r); }},
            {"InvokeMenuItem", [](BufferReader &r) { (void)InvokeMenuItemCmd::Deserialize(r); }},
            {"InvokeInspectorAction", [](BufferReader &r) { (void)InvokeInspectorActionCmd::Deserialize(r); }},
        };
        return deserializers;
    }

    // Writes one field of the given spec type; false for a type requests don't use
    bool WriteField(Protocol::BufferWriter &w, const std::string &type, const std::string &name)
    {
        if (type == "string")
        {
            w.WriteString("value of " + name);
        }
        else if (type == "json" || type.starts_with("json:"))
        {
            w.WriteString(R"({"value of":")" + name + R"("})");
        }
        else if (type == "uint8")
        {
            w.WriteU8(7);
        }
        else if (type == "quat")
        {
            for (int i = 0; i < 4; ++i)
            {
                w.WriteF32(0.5f);
            }
        }
        else if (type == "mat4")
        {
            for (int i = 0; i < 16; ++i)
            {
                w.WriteF32(static_cast<float>(i));
            }
        }
        else if (type == "int32")
        {
            w.WriteI32(7);
        }
        else if (type == "uint32")
        {
            w.WriteU32(7);
        }
        else if (type == "bytes")
        {
            // Raw bytes to the end of the payload (since 1.43.0, PortData's data): always the last field
            const std::vector<uint8_t> bytes{1, 2, 3};
            w.WriteBytes(bytes);
        }
        else if (type == "float32")
        {
            w.WriteF32(1.5f);
        }
        else if (type == "bool")
        {
            w.WriteBool(true);
        }
        else if (type == "vec3")
        {
            w.WriteF32(1.0f);
            w.WriteF32(2.0f);
            w.WriteF32(3.0f);
        }
        else
        {
            return false;
        }
        return true;
    }
}

namespace
{
    // The response a command answers with, as protocol.json declares it ({"type": ..., "fields": {...}})
    const spec_json *FindResponseFields(const spec_json &spec, const std::string &response)
    {
        for (const auto &[name, command] : spec.at("commands").items())
        {
            const spec_json &declared = command.at("response");
            if (declared.at("type").get<std::string>() == response && declared.contains("fields"))
                return &declared.at("fields");
        }
        // A response no command answers with: the host picks it (ErrorCoded)
        if (spec.contains("extraResponses") && spec.at("extraResponses").contains(response))
            return &spec.at("extraResponses").at(response).at("fields");
        return nullptr;
    }

    // Reads one field of the given spec type the way protocol.json's "encoding" section describes it (a client's
    // view of the payload); count holds the last uint32 named count, which an array's length comes from
    void ReadSpecField(const spec_json &spec, Protocol::BufferReader &r, const std::string &type,
                       const std::string &name, uint32_t &count)
    {
        // json first: a JSON shape can end in [] ("json:string[]") but is one string on the wire, not an array
        if (type == "json" || type.starts_with("json:"))
            EXPECT_FALSE(nlohmann::json::parse(r.ReadString(), nullptr, false).is_discarded()) << name << " isn't JSON";
        else if (type.ends_with("[]"))
        {
            const std::string element = type.substr(0, type.size() - 2);
            for (uint32_t i = 0; i < count; ++i)
            {
                uint32_t nestedCount = 0;
                ReadSpecField(spec, r, element, name, nestedCount);
            }
        }
        else if (type == "string")
            (void)r.ReadString();
        else if (type == "uint8" || type == "bool")
            (void)r.ReadU8();
        else if (type == "uint32")
        {
            const uint32_t value = r.ReadU32();
            if (name == "count")
                count = value;
        }
        else if (type == "int32")
            (void)r.ReadI32();
        else if (type == "float32")
            (void)r.ReadF32();
        else if (type == "mat4")
            (void)r.ReadBytes(16 * sizeof(float));
        else if (type == "bytes")
            (void)r.ReadBytes(r.Remaining());
        else if (spec.at("types").contains(type))
        {
            for (const auto &[field, fieldType] : spec.at("types").at(type).items())
                ReadSpecField(spec, r, fieldType.get<std::string>(), field, count);
        }
        else
            ADD_FAILURE() << name << " has an unknown type: " << type;
    }

    bool IsDocumentedFieldType(const spec_json &spec, std::string type)
    {
        if (type.starts_with("json:"))
            type = "json";
        if (type.ends_with("[]"))
            type = type.substr(0, type.size() - 2);
        return spec.at("encoding").at("fieldTypes").contains(type) || spec.at("types").contains(type);
    }
}

TEST(ProtocolSpecTest, ProtocolVersionMatchesTheSpec)
{
    const spec_json spec = LoadSpec();
    EXPECT_EQ(spec.at("version").get<std::string>(), ProtocolVersion);
    EXPECT_TRUE(ParseProtocolVersion(ProtocolVersion).has_value());
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_31_0AndFieldSchemaHasVisibleWhen)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 31)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    // Additive: an optional key of FieldSchema, so a client from before 1.31.0 (which ignores unknown JSON keys) still parses
    const spec_json &fieldSchema = spec.at("jsonTypes").at("FieldSchema");
    ASSERT_TRUE(fieldSchema.contains("visibleWhen?"));
    EXPECT_EQ(fieldSchema.at("visibleWhen?").get<std::string>(), "FieldCondition[]");
    EXPECT_EQ(spec.at("jsonTypes").at("FieldCondition").at("field").get<std::string>(), "string");
    EXPECT_EQ(spec.at("jsonTypes").at("FieldCondition").at("equals").get<std::string>(), "json[]");
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_32_0AndHasGetShaderInfo)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 32)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    const spec_json &command = spec.at("commands").at("GetShaderInfo");
    EXPECT_EQ(command.at("id").get<std::string>(), "0xB5");
    EXPECT_EQ(command.at("response").at("type").get<std::string>(), "ShaderInfo");
    EXPECT_EQ(spec.at("responses").at("ShaderInfo").get<std::string>(), "0x28");
    // The cook state a client branches on, and the capability Hello lists
    EXPECT_EQ(spec.at("jsonTypes").at("ShaderInfo").at("cook").get<std::string>(), "ShaderCookInfo");
    EXPECT_EQ(spec.at("jsonTypes").at("ShaderCookInfo").at("status").get<std::string>(), "string");
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "shaders"), capabilities.end());
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_37_0AndHasGetPlugins)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 37)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    const spec_json &command = spec.at("commands").at("GetPlugins");
    EXPECT_EQ(command.at("id").get<std::string>(), "0x55");
    EXPECT_TRUE(command.at("request").empty()) << "a client asks and sends nothing: no field could turn loading on";
    EXPECT_EQ(command.at("response").at("type").get<std::string>(), "Plugins");
    EXPECT_EQ(spec.at("responses").at("Plugins").get<std::string>(), "0x2A");
    EXPECT_EQ(spec.at("jsonTypes").at("PluginsInfo").at("plugins").get<std::string>(), "PluginStatus[]");
    EXPECT_EQ(spec.at("jsonTypes").at("PluginsInfo").at("gate").get<std::string>(), "string");
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_38_0AndHasTheBuildCommands)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 38)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    const std::map<std::string, std::string> ids = {{"BuildList", "0x56"}, {"BuildDoctor", "0x57"}, {"BuildStart", "0x58"},
                                                    {"BuildCancel", "0x59"}, {"GetBuildState", "0x5A"}};
    for (const auto &[name, id] : ids)
    {
        const spec_json &command = spec.at("commands").at(name);
        EXPECT_EQ(command.at("id").get<std::string>(), id) << name;
        EXPECT_EQ(command.at("response").at("type").get<std::string>(), "Build") << name;
    }
    EXPECT_EQ(spec.at("responses").at("Build").get<std::string>(), "0x2B");
    // A client names a target and a configuration and nothing else: no path, no program, no folder
    const spec_json &start = spec.at("commands").at("BuildStart").at("request");
    EXPECT_EQ(start.size(), 4u) << "target, config, (since 1.40.0) the archive format and (since 1.42.0) serve";
    EXPECT_TRUE(start.contains("serve"));
    EXPECT_TRUE(start.contains("target"));
    EXPECT_TRUE(start.contains("config"));
    EXPECT_TRUE(start.contains("archive"));
    EXPECT_TRUE(spec.at("commands").at("BuildList").at("request").empty());
    EXPECT_TRUE(spec.at("commands").at("BuildCancel").at("request").empty());
    EXPECT_EQ(spec.at("jsonTypes").at("BuildInfo").at("state?").get<std::string>(), "BuildState");
    EXPECT_EQ(spec.at("jsonTypes").at("BuildState").at("lines").get<std::string>(), "BuildLine[]");

    const auto &hello = spec.at("commands").at("Hello").at("description").get<std::string>();
    EXPECT_NE(hello.find("remoteBuild"), std::string::npos);
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "remoteBuild"), capabilities.end());
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_40_0AndHasBuildArtifact)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 40)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    const spec_json &command = spec.at("commands").at("BuildArtifact");
    EXPECT_EQ(command.at("id").get<std::string>(), "0x5B");
    EXPECT_EQ(command.at("response").at("type").get<std::string>(), "BuildArtifact");
    EXPECT_EQ(spec.at("responses").at("BuildArtifact").get<std::string>(), "0x2C");
    // A client names a build, an offset and a length: never a path
    const spec_json &request = command.at("request");
    EXPECT_EQ(request.size(), 3u);
    EXPECT_TRUE(request.contains("buildId"));
    EXPECT_TRUE(request.contains("offset"));
    EXPECT_TRUE(request.contains("maxBytes"));
    const spec_json &fields = command.at("response").at("fields");
    EXPECT_EQ(fields.at("info").get<std::string>(), "json:BuildArtifactInfo");
    EXPECT_EQ(fields.at("data").get<std::string>(), "bytes");
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "buildArtifacts"), capabilities.end());
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_41_0AndHasBuildFilesAndBuildDelete)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 41)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    EXPECT_EQ(spec.at("commands").at("BuildFiles").at("id").get<std::string>(), "0x5C");
    EXPECT_EQ(spec.at("commands").at("BuildDelete").at("id").get<std::string>(), "0x5D");
    // BuildFiles names nothing; BuildDelete names ids the list gave and no path
    EXPECT_TRUE(spec.at("commands").at("BuildFiles").at("request").empty());
    const spec_json &request = spec.at("commands").at("BuildDelete").at("request");
    EXPECT_EQ(request.size(), 1u);
    EXPECT_EQ(request.at("ids").get<std::string>(), "json:string[]");
    EXPECT_EQ(spec.at("commands").at("BuildFiles").at("response").at("type").get<std::string>(), "Build");
    EXPECT_EQ(spec.at("commands").at("BuildDelete").at("response").at("type").get<std::string>(), "Build");
    EXPECT_EQ(spec.at("jsonTypes").at("BuildInfo").at("files?").get<std::string>(), "BuildFile[]");
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_42_0AndBuildStartCanServe)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 42)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    EXPECT_EQ(spec.at("commands").at("BuildStart").at("request").at("serve").get<std::string>(), "bool");
    // A served build reports a port the host read itself, and only while it serves: both are optional
    const spec_json &state = spec.at("jsonTypes").at("BuildState");
    EXPECT_EQ(state.at("serving?").get<std::string>(), "bool");
    EXPECT_EQ(state.at("servePort?").get<std::string>(), "number");
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "buildServe"), capabilities.end());
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_43_0AndHasThePortCommands)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 43)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    const spec_json &commands = spec.at("commands");
    EXPECT_EQ(commands.at("PortOpen").at("id").get<std::string>(), "0x44");
    EXPECT_EQ(commands.at("PortData").at("id").get<std::string>(), "0x45");
    EXPECT_EQ(commands.at("PortClose").at("id").get<std::string>(), "0x46");
    EXPECT_EQ(spec.at("responses").at("Port").get<std::string>(), "0x2D");
    // A client never names a port: PortOpen takes only which of the host's own servers (since 1.44.0)
    EXPECT_EQ(commands.at("PortOpen").at("request").size(), 1u);
    EXPECT_EQ(commands.at("PortOpen").at("request").at("target").get<std::string>(), "string");
    const spec_json &data = commands.at("PortData").at("request");
    EXPECT_EQ(data.size(), 3u);
    EXPECT_EQ(data.at("stream").get<std::string>(), "uint32");
    EXPECT_EQ(data.at("maxBytes").get<std::string>(), "uint32");
    EXPECT_EQ(data.at("data").get<std::string>(), "bytes");
    EXPECT_EQ(commands.at("PortClose").at("request").size(), 1u);
    for (const char *name : {"PortOpen", "PortData", "PortClose"})
    {
        const spec_json &fields = commands.at(name).at("response").at("fields");
        EXPECT_EQ(commands.at(name).at("response").at("type").get<std::string>(), "Port") << name;
        EXPECT_EQ(fields.at("info").get<std::string>(), "json:PortInfo") << name;
        EXPECT_EQ(fields.at("data").get<std::string>(), "bytes") << name;
    }
    const spec_json &info = spec.at("jsonTypes").at("PortInfo");
    EXPECT_EQ(info.at("gate").get<std::string>(), "string");
    EXPECT_EQ(info.at("ready?").get<std::string>(), "number[]");
    const auto capabilities = EditorServer::Capabilities();
    EXPECT_NE(std::ranges::find(capabilities, "portForward"), capabilities.end());
    EXPECT_NE(std::ranges::find(capabilities, "luaFieldAnnotations"), capabilities.end());
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_47_0AndHasPickEntities)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 47)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    const spec_json &command = spec.at("commands").at("PickEntities");
    EXPECT_EQ(command.at("id").get<std::string>(), "0x4A");
    EXPECT_EQ(spec.at("responses").at("PickResults").get<std::string>(), "0x2F");
    const spec_json &request = command.at("request");
    EXPECT_EQ(request.size(), 4u);
    EXPECT_EQ(request.at("maxHits").get<std::string>(), "uint32");
    EXPECT_EQ(command.at("response").at("type").get<std::string>(), "PickResults");
    EXPECT_EQ(command.at("response").at("fields").at("hits").get<std::string>(), "json:PickHitInfo[]");
    const spec_json &hit = spec.at("jsonTypes").at("PickHitInfo");
    EXPECT_EQ(hit.at("entityId").get<std::string>(), "string");
    EXPECT_EQ(hit.at("normal").get<std::string>(), "JsonVec3");
    EXPECT_EQ(Protocol::PickEntitiesCmd::MaxHits, 64u);
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_48_0AndHasTheStoreEntityCommands)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 48)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    EXPECT_EQ(spec.at("commands").at("GetEntityComponentTypes").at("id").get<std::string>(), "0x66");
    EXPECT_EQ(spec.at("commands").at("SetStoreEntityComponent").at("id").get<std::string>(), "0x69");
    EXPECT_EQ(spec.at("commands").at("SetStoreEntityComponent").at("response"), spec.at("commands").at("GetStoreEntities").at("response"));
    EXPECT_EQ(spec.at("jsonTypes").at("EntityComponentType").at("fields").get<std::string>(), "FieldSchema[]");
    EXPECT_EQ(Protocol::ListStoreEntitiesCmd::MaxEntities, 1000u);
    EXPECT_EQ(Protocol::GetStoreEntitiesCmd::MaxEntities, 256u);
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_49_0AndHasTheNavMeshCommands)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 49)) << ProtocolVersion;

    const spec_json spec = LoadSpec();
    EXPECT_EQ(spec.at("commands").at("BakeNavMesh").at("id").get<std::string>(), "0x6A");
    EXPECT_EQ(spec.at("commands").at("BakeNavMesh").at("response"), spec.at("commands").at("CreatePrefab").at("response"));
    EXPECT_EQ(spec.at("commands").at("GetNavMesh").at("id").get<std::string>(), "0x6B");
    EXPECT_EQ(Protocol::GetNavMeshCmd::MaxTriangles, 200000u);
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_50_0AndHasGetDecisions)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 50)) << ProtocolVersion;

    const spec_json command = LoadSpec().at("commands").at("GetDecisions");
    EXPECT_EQ(command.at("id").get<std::string>(), "0x6C");
    EXPECT_EQ(command.at("request"), LoadSpec().at("commands").at("GetLuaFields").at("request"));
}

TEST(ProtocolSpecTest, TheProtocolIsAtLeast1_51_0AndHasTheAnimationCommands)
{
    const auto version = ParseProtocolVersion(ProtocolVersion);
    ASSERT_TRUE(version.has_value());
    EXPECT_TRUE(version->majorVersion > 1 || (version->majorVersion == 1 && version->minorVersion >= 51)) << ProtocolVersion;

    const spec_json commands = LoadSpec().at("commands");
    EXPECT_EQ(commands.at("GetAnimations").at("id").get<std::string>(), "0x6D");
    EXPECT_EQ(commands.at("PreviewAnimation").at("id").get<std::string>(), "0x6E");
}

TEST(ProtocolSpecTest, EveryFieldTypeIsDocumentedInTheSpec)
{
    const spec_json spec = LoadSpec();
    const auto check = [&](const spec_json &fields, const std::string &where)
    {
        for (const auto &[field, type] : fields.items())
            EXPECT_TRUE(IsDocumentedFieldType(spec, type.get<std::string>())) << where << "." << field << ": " << type;
    };
    for (const auto &[name, command] : spec.at("commands").items())
    {
        check(command.at("request"), name + ".request");
        if (command.at("response").contains("fields"))
            check(command.at("response").at("fields"), name + ".response");
    }
    for (const auto &[name, fields] : spec.at("types").items())
        check(fields, name);
}

TEST(ProtocolSpecTest, NoIdIsInTheRangeReservedForPushedEvents)
{
    const spec_json spec = LoadSpec();
    for (const auto &[name, command] : spec.at("commands").items())
    {
        const int id = ParseId(command.at("id"));
        EXPECT_FALSE(id >= 0xC0 && id <= 0xFE) << name;
    }
    for (const auto &[name, id] : spec.at("responses").items())
    {
        EXPECT_FALSE(ParseId(id) >= 0xC0 && ParseId(id) <= 0xFE) << name;
    }
}

TEST(ProtocolSpecTest, CommandIdsMatchTheSpec)
{
    const spec_json spec = LoadSpec();
    ASSERT_TRUE(spec.contains("commands"));
    const spec_json &commands = spec.at("commands");

    EXPECT_EQ(commands.size(), ServerCommands().size()) << "a command exists on only one side";
    for (const auto &[name, command] : commands.items())
    {
        const auto it = ServerCommands().find(name);
        ASSERT_NE(it, ServerCommands().end()) << "protocol.json command missing from Protocol.hpp: " << name;
        EXPECT_EQ(ParseId(command.at("id")), static_cast<int>(it->second)) << name;
    }
}

TEST(ProtocolSpecTest, ResponseIdsMatchTheSpec)
{
    const spec_json spec = LoadSpec();
    ASSERT_TRUE(spec.contains("responses"));
    const spec_json &responses = spec.at("responses");

    EXPECT_EQ(responses.size(), ServerResponses().size()) << "a response exists on only one side";
    for (const auto &[name, id] : responses.items())
    {
        const auto it = ServerResponses().find(name);
        ASSERT_NE(it, ServerResponses().end()) << "protocol.json response missing from Protocol.hpp: " << name;
        EXPECT_EQ(ParseId(id), static_cast<int>(it->second)) << name;
    }
}

TEST(ProtocolSpecTest, EntityRequestsCarryUuidStrings)
{
    const spec_json spec = LoadSpec();
    for (const char *command : {"DestroyEntity", "SetEntityTransform", "GetEntityTransform", "SetEntityParent",
                                "SetEntityProperties", "DuplicateEntity", "GetEntity", "SetLocalTransform",
                                "AddComponent", "RemoveComponent", "SetComponentFields", "GetComponent",
                                "GetLuaFields"})
    {
        EXPECT_EQ(spec.at("commands").at(command).at("request").at("entityId").get<std::string>(), "string")
            << command;
    }
}

// For every command with request fields: a payload built from the spec's field list (in order, by type)
// is exactly what the server's deserializer reads, no more and no less
TEST(ProtocolSpecTest, CommandDeserializersReadTheSpecFields)
{
    const spec_json spec = LoadSpec();
    ASSERT_TRUE(spec.contains("commands"));

    size_t checked = 0;
    for (const auto &[name, command] : spec.at("commands").items())
    {
        const spec_json &request = command.at("request");
        if (request.empty())
        {
            EXPECT_EQ(ServerDeserializers().count(name), 0u) << name << " has no request fields in the spec";
            continue;
        }

        const auto it = ServerDeserializers().find(name);
        ASSERT_NE(it, ServerDeserializers().end()) << "no server deserializer for " << name;

        Protocol::BufferWriter payload;
        for (const auto &[field, type] : request.items())
        {
            ASSERT_TRUE(WriteField(payload, type.get<std::string>(), field))
                << name << "." << field << " has an unexpected type";
        }

        Protocol::BufferReader reader(payload.Data());
        EXPECT_NO_THROW(it->second(reader)) << name << ": the server reads more than the spec's fields";
        EXPECT_EQ(reader.Remaining(), 0u) << name << ": the server reads less than the spec's fields";
        ++checked;
    }
    EXPECT_EQ(checked, ServerDeserializers().size()) << "a server deserializer has no request in the spec";
}

// protocol.json's optionalTrailing lists a message's last fields (added in a later minor version). A request whose
// payload ends before them is what an older client sends: the server's deserializer must read it with the defaults
// (every optional trailing request field has to go through ReadTrailing), and every listed field has to be a bool,
// a number, a string or a vec3, which the client generators decode as false, 0, "" or (0, 0, 0) when the payload ends
TEST(ProtocolSpecTest, OptionalTrailingFieldsAreTheLastFieldsAndRequestsReadWithoutThem)
{
    const spec_json spec = LoadSpec();
    ASSERT_TRUE(spec.contains("optionalTrailing"));
    size_t requests = 0;
    for (const auto &[message, optional] : spec.at("optionalTrailing").items())
    {
        ASSERT_FALSE(optional.empty()) << message;
        const bool isRequest = message.ends_with("Request");
        const std::string name = message.substr(0, message.size() - (isRequest ? 7 : 8));

        spec_json fields;
        if (isRequest)
        {
            ASSERT_TRUE(spec.at("commands").contains(name)) << message;
            fields = spec.at("commands").at(name).at("request");
        }
        else
        {
            const spec_json *declared = FindResponseFields(spec, name);
            ASSERT_NE(declared, nullptr) << message;
            fields = *declared;
        }

        std::vector<std::string> names;
        for (const auto &[field, type] : fields.items())
            names.push_back(field);
        ASSERT_GE(names.size(), optional.size()) << message;
        for (size_t i = 0; i < optional.size(); ++i)
        {
            const std::string field = names[names.size() - optional.size() + i];
            EXPECT_EQ(field, optional[i].get<std::string>()) << message << ": optionalTrailing must be the last fields in order";
            const std::string type = fields.at(field).get<std::string>();
            EXPECT_TRUE(type == "bool" || type == "uint8" || type == "uint32" || type == "int32" || type == "float32" ||
                        type == "string" || type == "vec3")
                << message << "." << field << ": " << type;
        }

        if (!isRequest)
            continue;
        const auto it = ServerDeserializers().find(name);
        ASSERT_NE(it, ServerDeserializers().end()) << name;
        Protocol::BufferWriter payload;
        for (size_t i = 0; i + optional.size() < names.size(); ++i)
        {
            ASSERT_TRUE(WriteField(payload, fields.at(names[i]).get<std::string>(), names[i])) << name << "." << names[i];
        }
        Protocol::BufferReader reader(payload.Data());
        EXPECT_NO_THROW(it->second(reader)) << name << ": the server needs a field an older client doesn't send";
        EXPECT_EQ(reader.Remaining(), 0u) << name;
        ++requests;
    }
    EXPECT_GE(requests, 1u);
}

TEST(ProtocolSpecTest, CommandDeserializersKeepFieldValues)
{
    using namespace Protocol;
    const std::string uuid = "123e4567-e89b-12d3-a456-426614174000";

    BufferWriter set;
    set.WriteString(uuid);
    for (int i = 1; i <= 9; ++i)
    {
        set.WriteF32(static_cast<float>(i));
    }
    BufferReader setReader(set.Data());
    const SetEntityTransformCmd cmd = SetEntityTransformCmd::Deserialize(setReader);
    EXPECT_EQ(cmd.entityId, uuid);
    EXPECT_FLOAT_EQ(cmd.position.x, 1.0f);
    EXPECT_FLOAT_EQ(cmd.rotation.y, 5.0f);
    EXPECT_FLOAT_EQ(cmd.scale.z, 9.0f);

    BufferWriter load;
    load.WriteString(R"({"name":"S","rootGameObjects":[]})");
    BufferReader loadReader(load.Data());
    EXPECT_EQ(LoadSceneCmd::Deserialize(loadReader).sceneJson, R"({"name":"S","rootGameObjects":[]})");
}

TEST(ProtocolSpecTest, ParseProtocolVersionTakesOnlyMajorMinorPatch)
{
    const auto version = ParseProtocolVersion("12.3.456");
    ASSERT_TRUE(version.has_value());
    EXPECT_EQ(version->majorVersion, 12u);
    EXPECT_EQ(version->minorVersion, 3u);
    EXPECT_EQ(version->patchVersion, 456u);

    for (const char *invalid : {"", "1", "1.1", "1.1.", "1.1.1.1", "v1.1.1", "1.-1.1", "1.+1.1", " 1.1.1", "1.1.1 ",
                                "1..1", "a.b.c", "99999999999.0.0", "4294967296.0.0", "00000000001.0.0",
                                "1.0.000000000000000000000000000000000000000000000000000000000000000001"})
    {
        EXPECT_FALSE(ParseProtocolVersion(invalid).has_value()) << invalid;
    }

    // Up to 10 digits a part, leading zeros included (from_chars alone would take any number of them)
    const auto padded = ParseProtocolVersion("0000000001.4294967295.0");
    ASSERT_TRUE(padded.has_value());
    EXPECT_EQ(padded->majorVersion, 1u);
    EXPECT_EQ(padded->minorVersion, 4294967295u);
}

// For every response with fields: the server's builder, given the golden vector's values, writes a frame of that
// response's id whose payload is exactly the spec's fields, in order, by type (read as protocol.json describes them)
TEST(ProtocolSpecTest, ResponseBuildersWriteTheSpecFields)
{
    const spec_json spec = LoadSpec();
    const auto vectors = ProtocolVectors::LoadResponses();
    ASSERT_FALSE(vectors.empty());

    size_t checked = 0;
    for (const auto &[name, id] : spec.at("responses").items())
    {
        const spec_json *fields = FindResponseFields(spec, name);
        if (fields == nullptr)
            continue; // Ok and Error: covered by ProtocolVectorTest.ServerBuildersWriteTheVectorResponses

        const auto vector = vectors.find(name);
        ASSERT_NE(vector, vectors.end()) << "no golden vector for " << name;
        const std::vector<uint8_t> frame = ProtocolVectors::BuildResponse(name, vector->second);
        ASSERT_GE(frame.size(), 5u) << name;

        Protocol::BufferReader r(frame);
        EXPECT_EQ(r.ReadU8(), ParseId(id)) << name;
        EXPECT_EQ(r.ReadU32(), frame.size() - 5) << name << ": the frame length isn't the payload's";

        uint32_t count = 0;
        for (const auto &[field, type] : fields->items())
        {
            ASSERT_NO_THROW(ReadSpecField(spec, r, type.get<std::string>(), field, count))
                << name << "." << field << ": the server writes less than the spec's fields";
        }
        EXPECT_EQ(r.Remaining(), 0u) << name << ": the server writes more than the spec's fields";
        ++checked;
    }
    EXPECT_EQ(checked + 2, spec.at("responses").size());
}

// A play host refuses the commands that write the project or swap the scene (EditorServer::IsEditOnlyCommand, a
// deny-list). A command added later is allowed in a play host unless somebody lists it, so every command of the spec
// has to be named here, as refused (true) or allowed (false), and the test fails on one that isn't: each new command
// forces the decision.
TEST(ProtocolSpecTest, EveryCommandIsClassifiedForAPlayHost)
{
    const std::map<std::string, bool> refusedInAPlayHost = {
        // Write the project's files, or replace the scene the host is playing
        {"LoadScene", true}, {"SaveSceneToFile", true}, {"DeleteScene", true}, {"OpenScene", true},
        {"NewScene", true}, {"SetProjectSettings", true}, {"SetStartupScene", true}, {"RestoreAutosave", true},
        {"DiscardAutosave", true}, {"FlushAutosave", true},
        {"SetImportSettings", true}, {"WriteTextAsset", true}, {"CreateScriptAsset", true}, {"CreateFolder", true},
        // The prefab commands that write a .prefab file (InstantiatePrefab only reads one, UnpackPrefab changes the scene)
        {"CreatePrefab", true}, {"ApplyPrefab", true}, {"ApplyPrefabOverrides", true},
        // J9: SetPhysicsBackend saves project.n2proj (GetPhysicsBackends only reads, below)
        {"SetPhysicsBackend", true},
        // 1.24.0: MoveAsset moves files under assets/ and .import/
        {"MoveAsset", true},
        // 1.26.0: the prefab stage swaps the loaded scene and writes a .prefab file; a play host plays a snapshot
        {"OpenPrefabStage", true}, {"SetPrefabStageMode", true}, {"SavePrefabStage", true},
        {"ClosePrefabStage", true}, {"GetPrefabStage", false},
        // B11: SetNetworkSettings saves project.n2proj (the two Get commands only read, below)
        {"SetNetworkSettings", true},
        // 1.29.0: SetBuildTargets saves project.n2proj
        {"SetBuildTargets", true},
        // 1.30.0: SetBuildSettings saves project.n2proj too
        {"SetBuildSettings", true},
        // Allowed: they read, or change only the running game, the in-memory scene store or the connection
        {"RenderFrame", false}, {"SetViewportSize", false}, {"GetAudio", false}, {"Hello", false},
        {"PollEvents", false}, {"RenderFrameIfChanged", false}, {"SetCameraPosition", false},
        {"GetCameraPosition", false}, {"SetEditorCamera", false}, {"GetEditorCamera", false},
        {"PickEntity", false}, {"PickEntities", false}, {"GetEntityBounds", false}, {"CreateScene", false},
        {"SaveScene", false},
        {"GetCurrentScene", false}, {"GetHierarchy", false}, {"GetOpenScene", false}, {"CreateEntity", false},
        {"DestroyEntity", false}, {"SetEntityTransform", false}, {"GetEntityTransform", false},
        {"GetAllEntities", false}, {"CreateEntityEx", false}, {"SetEntityParent", false},
        {"SetEntityProperties", false}, {"DuplicateEntity", false}, {"GetEntity", false},
        {"SetLocalTransform", false}, {"CreateScript", false}, {"RescanAssets", false},
        {"GetEngineHealth", false}, {"GetComponentTypes", false}, {"AddComponent", false},
        {"RemoveComponent", false}, {"SetComponentFields", false}, {"GetComponent", false},
        {"GetLuaFields", false}, {"GetProjectInfo", false}, {"Undo", false}, {"Redo", false},
        {"BeginEditGroup", false}, {"EndEditGroup", false}, {"GetHistory", false}, {"GetAutosave", false},
        {"ListAssets", false}, {"GetAssetInfo", false}, {"ReadTextAsset", false},
        {"SetEditorViewOptions", false}, {"SerializeEntities", false}, {"InstantiateEntities", false},
        {"InstantiatePrefab", false}, {"UnpackPrefab", false},
        // 1.33.0: they read or edit the scene alone, as UnpackPrefab does
        {"GetPrefabOverrides", false}, {"RevertPrefabOverrides", false},{"CheckLuaSyntax", false}, {"GetAssetPreview", false},
        {"GetPhysicsBackends", false}, {"GetNetworkSettings", false}, {"GetNetworkValidation", false},
        {"WritePlaySnapshot", false}, {"SetPaused", false}, {"Step", false}, {"GetPlayState", false},
        {"SendInput", false}, {"Shutdown", false},
        // 1.28.0: host stats, a read that both kinds of host answer
        {"GetEngineStats", false},
        // 1.48.0: the entities of the running game; the one that sets a value changes only that game
        {"GetEntityComponentTypes", false}, {"ListStoreEntities", false}, {"GetStoreEntities", false},
        {"SetStoreEntityComponent", false},
        // 1.49.0: a bake writes a .navmesh file
        {"BakeNavMesh", true}, {"GetNavMesh", false},
        // 1.50.0: what a running script decides with, a read
        {"GetDecisions", false},
        // 1.51.0: a picture of the editor view, which a play host refuses in the handler, as SetEditorViewOptions
        {"GetAnimations", false}, {"PreviewAnimation", false},
        // 1.32.0: one shader's header and cook state, a read
        {"GetShaderInfo", false},
        // 1.37.0: what the host did about the project's native plugins, a read that both kinds of host answer
        {"GetPlugins", false},
        // 1.38.0: building on the host's machine; a play host plays a snapshot and builds nothing
        {"BuildList", true}, {"BuildDoctor", true}, {"BuildStart", true}, {"BuildCancel", true}, {"GetBuildState", true},
        // 1.40.0: the archive of a build; a play host builds nothing
        {"BuildArtifact", true},
        // 1.41.0: the files builds left, and deleting them; a play host builds nothing
        {"BuildFiles", true}, {"BuildDelete", true},
        // 1.53.0: the project's native plugins; a play host changes no project
        {"PluginStoreStart", true}, {"GetPluginStore", true},
        // 1.54.0: the profiler is a play host's
        {"StartProfile", false}, {"StopProfile", false}, {"GetProfile", false},
        // 1.43.0: streams to a served game; a play host serves none
        {"PortOpen", true}, {"PortData", true}, {"PortClose", true},
        // 1.44.0: a play host starts no other play
        {"RemotePlayStart", true}, {"RemotePlayStop", true}, {"GetRemotePlay", true},
        // A play host runs no editor extension: the lists answer (nothing is loaded there), the reload and the invocation
        // are refused
        {"ListEditorExtensions", false}, {"GetEditorUi", false}, {"ReloadEditorExtensions", true},
        {"InvokeMenuItem", true}, {"InvokeInspectorAction", true},
    };

    const spec_json spec = LoadSpec();
    for (const auto &[name, command] : spec.at("commands").items())
    {
        const auto found = refusedInAPlayHost.find(name);
        ASSERT_NE(found, refusedInAPlayHost.end())
            << name << " is a command nobody has classified for a play host: add it to this list, and, if it writes "
            << "project files or swaps the scene, to EditorServer::IsEditOnlyCommand";
        EXPECT_EQ(EditorServer::IsEditOnlyCommand(static_cast<uint8_t>(ParseId(command.at("id")))), found->second) << name;
    }
    for (const auto &[name, refused] : refusedInAPlayHost)
    {
        (void)refused;
        EXPECT_TRUE(spec.at("commands").contains(name)) << name << " is classified here but isn't in protocol.json";
    }
}
