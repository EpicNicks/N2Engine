#pragma once

#include "Protocol.hpp"
#include "Serialization.hpp"
#include <math/Matrix.hpp>
#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>
#include <engine/Health.hpp>
#include <engine/serialization/JsonLimits.hpp>
#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace N2Engine::Editor::Protocol
{
    // ==================== Field Codecs ====================
    // protocol.json's field types beyond BufferWriter/BufferReader's primitives (see its "encoding" section)

    inline void WriteVec3(BufferWriter &w, const Math::Vector3 &v)
    {
        w.WriteF32(v.x);
        w.WriteF32(v.y);
        w.WriteF32(v.z);
    }

    inline Math::Vector3 ReadVec3(BufferReader &r)
    {
        const float x = r.ReadF32();
        const float y = r.ReadF32();
        const float z = r.ReadF32();
        return Math::Vector3(x, y, z);
    }

    /// quat: x, y, z, w (the engine stores w first; the wire puts it last, as glTF and gl-matrix do)
    inline void WriteQuat(BufferWriter &w, const Math::Quaternion &q)
    {
        w.WriteF32(q.GetX());
        w.WriteF32(q.GetY());
        w.WriteF32(q.GetZ());
        w.WriteF32(q.GetW());
    }

    inline Math::Quaternion ReadQuat(BufferReader &r)
    {
        const float x = r.ReadF32();
        const float y = r.ReadF32();
        const float z = r.ReadF32();
        const float w = r.ReadF32();
        return Math::Quaternion(w, x, y, z);
    }

    /// mat4: 16 floats, column-major (element col * 4 + row). Matrix stores rows (Data() is row-major), so this writes
    /// its transpose; with column vectors, the translation (column 3) is elements 12, 13 and 14 on the wire.
    inline void WriteMat4(BufferWriter &w, const Math::Matrix<float, 4, 4> &m)
    {
        for (std::size_t col = 0; col < 4; ++col)
        {
            for (std::size_t row = 0; row < 4; ++row)
            {
                w.WriteF32(m(row, col));
            }
        }
    }

    inline Math::Matrix<float, 4, 4> ReadMat4(BufferReader &r)
    {
        Math::Matrix<float, 4, 4> m;
        for (std::size_t col = 0; col < 4; ++col)
        {
            for (std::size_t row = 0; row < 4; ++row)
            {
                m(row, col) = r.ReadF32();
            }
        }
        return m;
    }

    /// json: a string holding the value's compact JSON text (keys sorted, as nlohmann::json keeps them). Invalid
    /// UTF-8 in a string value is replaced (U+FFFD) rather than throwing. Dumped without recursion (the same text as
    /// nlohmann's dump): a response can carry component data, which can nest as deep as scene JSON may.
    inline void WriteJson(BufferWriter &w, const nlohmann::json &value)
    {
        w.WriteString(N2Engine::JsonLimits::IterativeDump(value, -1, ' ', false,
                                                          nlohmann::json::error_handler_t::replace));
    }

    /// Throws nlohmann::json::parse_error for text that isn't JSON (ExecuteCommand turns it into an Error response)
    inline nlohmann::json ReadJson(BufferReader &r)
    {
        return nlohmann::json::parse(r.ReadString());
    }

    /// The deepest nesting, and the most values, a json field a client sends may have where the host keeps the value
    /// (a component's fields, the project's settings): deeper text is refused before it is parsed, since a tree
    /// 100 000 deep would overflow the stack of every recursive walk that copies, saves or dumps it.
    inline constexpr std::size_t MaxJsonDepth = 64;
    inline constexpr std::size_t MaxJsonValues = 200000;

    /// Throws std::runtime_error when the JSON text nests deeper than maxDepth (counting [ and { outside strings).
    /// The scanner lives in the engine (JsonLimits.hpp), which also checks scene, prefab and snapshot text with it.
    using N2Engine::JsonLimits::CheckJsonDepth;

    /// ReadJson with the limits above: nesting checked before parsing, the number of values after. Throws
    /// std::runtime_error (an Error response) for either, and nlohmann::json::parse_error for text that isn't JSON.
    inline nlohmann::json ReadBoundedJson(BufferReader &r)
    {
        const std::string text = r.ReadString();
        CheckJsonDepth(text, MaxJsonDepth);
        nlohmann::json value = nlohmann::json::parse(text);

        std::size_t count = 0;
        std::vector<const nlohmann::json *> pending{&value};
        while (!pending.empty())
        {
            const nlohmann::json *item = pending.back();
            pending.pop_back();
            if (++count > MaxJsonValues)
                throw std::runtime_error("the JSON has more than " + std::to_string(MaxJsonValues) + " values");
            if (item->is_structured())
            {
                for (const nlohmann::json &child : *item)
                    pending.push_back(&child);
            }
        }
        return value;
    }

    /// A trailing request field added in a later minor version (protocol.json's encoding.versioning): a client of an
    /// older minor version doesn't send it, so it is read only when the payload has bytes left, and is fallback
    /// otherwise. Every request field added to an existing command must be read this way. For example:
    ///     cmd.keepWorldTransform = ReadTrailing(r, &BufferReader::ReadBool, true);
    template <typename T, typename Read>
    T ReadTrailing(BufferReader &r, Read read, T fallback)
    {
        if (!r.HasData())
            return fallback;
        return static_cast<T>(std::invoke(read, r));
    }

    // ==================== Command Deserializers ====================
    // One per command with a request in protocol.json, named <Command>Cmd with its fields, like the
    // generated clients/cpp/Protocol.generated.hpp (which only declares the structs)

    struct SetEditorViewOptionsCmd
    {
        bool wireframe = false;
        /// Since 1.46.0 (absent from an older client's request: false, 0, 0): draw the screen-space canvases in the world,
        /// laid out for a screen of uiWidth x uiHeight (0 x 0: the viewport's size)
        bool ui = false;
        uint32_t uiWidth = 0;
        uint32_t uiHeight = 0;

        /// The largest uiWidth or uiHeight
        static constexpr uint32_t MaxUISize = 16384;

        static SetEditorViewOptionsCmd Deserialize(BufferReader &r)
        {
            const auto readFlag = [&r](const char *what)
            {
                const auto flag = r.ReadU8();
                if (flag > 1)
                    throw std::invalid_argument(std::string(what) + " must be a boolean");
                return flag != 0;
            };
            SetEditorViewOptionsCmd cmd;
            cmd.wireframe = readFlag("wireframe");
            // Since 1.46.0: the three come together, or not at all
            if (r.HasData())
            {
                cmd.ui = readFlag("ui");
                cmd.uiWidth = r.ReadU32();
                cmd.uiHeight = r.ReadU32();
            }
            return cmd;
        }
    };
    struct CheckLuaSyntaxCmd
    {
        std::string text, chunkName;
        static CheckLuaSyntaxCmd Deserialize(BufferReader &r)
        {
            CheckLuaSyntaxCmd cmd;
            const auto size = r.ReadU32();
            if (size > 4 * 1024 * 1024)
                throw std::invalid_argument("Lua syntax input exceeds 4 MiB");
            const auto bytes = r.ReadBytes(size);
            cmd.text.assign(bytes.begin(), bytes.end());
            const auto nameSize = r.ReadU32();
            if (nameSize > 256)
                throw std::invalid_argument("Lua chunk name exceeds 256 bytes");
            const auto name = r.ReadBytes(nameSize);
            cmd.chunkName.assign(name.begin(), name.end());
            return cmd;
        }
    };
    struct GetAssetPreviewCmd
    {
        std::string uuidOrPath;
        std::uint32_t maxSize = 256;
        static GetAssetPreviewCmd Deserialize(BufferReader &r)
        {
            GetAssetPreviewCmd cmd;
            cmd.uuidOrPath = r.ReadString();
            cmd.maxSize = r.ReadU32();
            return cmd;
        }
    };

    struct SetViewportSizeCmd
    {
        int32_t width;
        int32_t height;

        static SetViewportSizeCmd Deserialize(BufferReader &r)
        {
            return {r.ReadI32(), r.ReadI32()};
        }
    };

    struct HelloCmd
    {
        /// For logs only
        std::string clientName;
        /// The protocol version the client speaks: "major.minor.patch"
        std::string protocolVersion;
        /// The host's access token, or empty
        std::string token;
        /// Since 1.11.0, a trailing field (false when the client doesn't send it): the client understands ErrorCoded, so
        /// the host answers a refused command with it instead of a plain Error
        bool errorCodes = false;
        /// Since 1.12.0, a trailing field (empty when the client doesn't send it, which is also how a client says it
        /// has no user): the user whose token this is, for a host with a tokens file. A client that sends it must send
        /// errorCodes first.
        std::string user;
        /// Since 1.22.0, a trailing field (false when the client doesn't send it): the client is an agent that yields to
        /// people. It never takes over or preempts a session, and any non-yielding client preempts its session. A client
        /// that sends it must send errorCodes and user first.
        bool yield = false;

        static HelloCmd Deserialize(BufferReader &r)
        {
            // Braced initialisation evaluates left to right, so the fields are read in order
            HelloCmd cmd{r.ReadString(), r.ReadString(), r.ReadString(), false, {}, false};
            cmd.errorCodes = ReadTrailing(r, &BufferReader::ReadBool, false);
            cmd.user = ReadTrailing(r, &BufferReader::ReadString, std::string{});
            cmd.yield = ReadTrailing(r, &BufferReader::ReadBool, false);
            return cmd;
        }
    };

    struct PollEventsCmd
    {
        /// The epoch afterSeq belongs to (the previous poll's epoch), or 0 when the client doesn't know it
        uint32_t epoch;
        /// The last seq the client has seen (the previous poll's nextSeq), or 0 for everything the server still has
        uint32_t afterSeq;
        /// The most events to return (the server caps it; 0 returns none and skips to the newest)
        uint32_t maxEvents;

        static PollEventsCmd Deserialize(BufferReader &r)
        {
            return {r.ReadU32(), r.ReadU32(), r.ReadU32()};
        }
    };

    struct RenderFrameIfChangedCmd
    {
        /// The revision of the frame the client holds, or 0 for none
        uint32_t sinceRevision;

        static RenderFrameIfChangedCmd Deserialize(BufferReader &r)
        {
            return {r.ReadU32()};
        }
    };

    struct SetEditorCameraCmd
    {
        Math::Vector3 position;
        Math::Quaternion rotation;
        float fovY;
        bool orthographic;
        float orthoSize;
        float nearPlane;
        float farPlane;

        static SetEditorCameraCmd Deserialize(BufferReader &r)
        {
            // Read in order, one statement each (the arguments of a call have no defined order)
            SetEditorCameraCmd cmd;
            cmd.position = ReadVec3(r);
            cmd.rotation = ReadQuat(r);
            cmd.fovY = r.ReadF32();
            cmd.orthographic = r.ReadBool();
            cmd.orthoSize = r.ReadF32();
            cmd.nearPlane = r.ReadF32();
            cmd.farPlane = r.ReadF32();
            return cmd;
        }
    };

    struct PickEntityCmd
    {
        /// Pixels in the viewport, the origin at its top-left corner, y down
        float x;
        float y;
        bool includeInactive;

        static PickEntityCmd Deserialize(BufferReader &r)
        {
            PickEntityCmd cmd;
            cmd.x = r.ReadF32();
            cmd.y = r.ReadF32();
            cmd.includeInactive = r.ReadBool();
            return cmd;
        }
    };

    /// Since 1.47.0
    struct PickEntitiesCmd
    {
        /// The most hits answered (PickEntities answers at most MaxHits, whatever this asks)
        static constexpr uint32_t MaxHits = 64;

        /// Pixels in the viewport, the origin at its top-left corner, y down (as PickEntity's)
        float x;
        float y;
        bool includeInactive;
        uint32_t maxHits;

        static PickEntitiesCmd Deserialize(BufferReader &r)
        {
            PickEntitiesCmd cmd;
            cmd.x = r.ReadF32();
            cmd.y = r.ReadF32();
            cmd.includeInactive = r.ReadBool();
            cmd.maxHits = r.ReadU32();
            return cmd;
        }
    };

    struct WritePlaySnapshotCmd
    {
        /// A res:// scene path, or empty for the open scene
        std::string scenePath;

        static WritePlaySnapshotCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct SetPausedCmd
    {
        bool paused;

        static SetPausedCmd Deserialize(BufferReader &r)
        {
            return {r.ReadBool()};
        }
    };

    struct GetEngineStatsCmd
    {
        /// The newest frame the client has seen (the last answer's frame), or 0 for every frame the host holds
        uint32_t sinceFrame;

        static GetEngineStatsCmd Deserialize(BufferReader &r)
        {
            return {r.ReadU32()};
        }
    };

    struct StepCmd
    {
        uint32_t frames;

        static StepCmd Deserialize(BufferReader &r)
        {
            return {r.ReadU32()};
        }
    };

    struct SendInputCmd
    {
        /// A JSON array of InputEvent objects (the handler checks its shape and size)
        nlohmann::json events;

        static SendInputCmd Deserialize(BufferReader &r)
        {
            SendInputCmd cmd;
            cmd.events = ReadBoundedJson(r);
            return cmd;
        }
    };

    struct GetEntityBoundsCmd
    {
        /// A JSON array of GameObject UUID strings (the handler checks its shape and size)
        nlohmann::json entityIds;

        static GetEntityBoundsCmd Deserialize(BufferReader &r)
        {
            GetEntityBoundsCmd cmd;
            cmd.entityIds = ReadBoundedJson(r);
            return cmd;
        }
    };

    struct ListAssetsCmd
    {
        /// A res:// folder; "res://" or empty for the assets folder
        std::string folder;
        /// Everything below the folder, not only its own files and subfolders
        bool recursive;

        static ListAssetsCmd Deserialize(BufferReader &r)
        {
            ListAssetsCmd cmd;
            cmd.folder = r.ReadString();
            cmd.recursive = r.ReadBool();
            return cmd;
        }
    };

    struct GetAssetInfoCmd
    {
        /// A res:// path or an asset's UUID string
        std::string uuidOrPath;

        static GetAssetInfoCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct GetShaderInfoCmd
    {
        /// A res:// path or the UUID string of a Shader asset
        std::string uuidOrPath;

        static GetShaderInfoCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    /// BuildDoctor (since 1.38.0)
    struct BuildDoctorCmd
    {
        /// A target name of BuildList
        std::string target;

        static BuildDoctorCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    /// BuildStart (since 1.38.0): one target of the open project, and nothing else a client could name
    struct BuildStartCmd
    {
        std::string target;
        /// "" (the project's own), "debug" or "release"
        std::string config;
        /// Since 1.40.0: "" (no archive), "zip" or "7z": n2build packs the package into an archive BuildArtifact can read
        std::string archive;
        /// Since 1.42.0, the web target only: serve the package on the host's loopback address once it is built
        bool serve = false;

        static BuildStartCmd Deserialize(BufferReader &r)
        {
            BuildStartCmd cmd;
            cmd.target = r.ReadString();
            cmd.config = r.ReadString();
            // Since 1.40.0: absent from an older client's request
            if (r.HasData())
            {
                cmd.archive = r.ReadString();
            }
            // Since 1.42.0: absent from an older client's request
            if (r.HasData())
            {
                cmd.serve = r.ReadBool();
            }
            return cmd;
        }
    };

    /// BuildArtifact (since 1.40.0): one chunk of the last build's archive
    struct BuildArtifactCmd
    {
        /// The BuildState.id the client is downloading, or 0 for the last build; another build's id is refused
        uint32_t buildId;
        /// Where in the archive this chunk starts
        uint32_t offset;
        /// At most this many bytes (the host answers at most 4 MiB)
        uint32_t maxBytes;

        static BuildArtifactCmd Deserialize(BufferReader &r)
        {
            BuildArtifactCmd cmd;
            cmd.buildId = r.ReadU32();
            cmd.offset = r.ReadU32();
            cmd.maxBytes = r.ReadU32();
            return cmd;
        }
    };

    /// StartProfile (since 1.54.0): what to record, a ProfileOptions object
    struct StartProfileCmd
    {
        nlohmann::json options;

        static StartProfileCmd Deserialize(BufferReader &r)
        {
            return {ReadBoundedJson(r)};
        }
    };

    /// GetProfile (since 1.54.0): the state of the host's recording, and bytes of the finished capture
    struct GetProfileCmd
    {
        /// ProfileInfo.id of the recording, or 0 for the newest
        uint32_t id;
        uint32_t offset;
        /// 0: the state alone. The host answers at most 4 MiB
        uint32_t maxBytes;

        static GetProfileCmd Deserialize(BufferReader &r)
        {
            GetProfileCmd cmd;
            cmd.id = r.ReadU32();
            cmd.offset = r.ReadU32();
            cmd.maxBytes = r.ReadU32();
            return cmd;
        }
    };

    /// PluginStoreStart (since 1.53.0): a plugin's name and version, never where it comes from
    struct PluginStoreStartCmd
    {
        /// "installed", "available", "preview", "add", "remove" or "cancel"
        std::string action;
        std::string name;
        std::string version;

        static PluginStoreStartCmd Deserialize(BufferReader &r)
        {
            PluginStoreStartCmd cmd;
            cmd.action = r.ReadString();
            cmd.name = r.ReadString();
            cmd.version = r.ReadString();
            return cmd;
        }
    };

    /// BuildDelete (since 1.41.0): the ids BuildFiles listed, and nothing else a client could name
    struct BuildDeleteCmd
    {
        /// A JSON array of strings (the handler checks its shape and size)
        nlohmann::json ids;

        static BuildDeleteCmd Deserialize(BufferReader &r)
        {
            BuildDeleteCmd cmd;
            cmd.ids = ReadBoundedJson(r);
            return cmd;
        }
    };

    /// PortData (since 1.43.0): bytes for the game on one stream, and how many of the game's the client takes back
    struct PortDataCmd
    {
        /// The stream (PortOpen's id); 0 only asks which streams are ready
        uint32_t stream;
        /// At most this many of the game's bytes in the answer (the host cuts it further)
        uint32_t maxBytes;
        /// Towards the game: the rest of the payload
        std::vector<uint8_t> data;

        static PortDataCmd Deserialize(BufferReader &r)
        {
            PortDataCmd cmd;
            cmd.stream = r.ReadU32();
            cmd.maxBytes = r.ReadU32();
            const std::span<const uint8_t> rest = r.ReadBytes(r.Remaining());
            cmd.data.assign(rest.begin(), rest.end());
            return cmd;
        }
    };

    /// PortClose (since 1.43.0)
    struct PortCloseCmd
    {
        uint32_t stream;

        static PortCloseCmd Deserialize(BufferReader &r)
        {
            PortCloseCmd cmd;
            cmd.stream = r.ReadU32();
            return cmd;
        }
    };

    /// PortOpen's one field (since 1.44.0; a client of an older minor version sends none): which server on the host's
    /// loopback the stream reaches, empty or "build" the served build, "play" the remote play's stream
    struct PortOpenCmd
    {
        std::string target;

        static PortOpenCmd Deserialize(BufferReader &r)
        {
            PortOpenCmd cmd;
            cmd.target = ReadTrailing(r, &BufferReader::ReadString, std::string{});
            return cmd;
        }
    };

    /// RemotePlayStart (since 1.44.0). An empty codec and a 0 number are the defaults
    struct RemotePlayStartCmd
    {
        std::string scenePath;
        std::string codec;
        uint32_t width;
        uint32_t height;
        uint32_t fps;
        uint32_t bitrateKbps;

        static RemotePlayStartCmd Deserialize(BufferReader &r)
        {
            RemotePlayStartCmd cmd;
            cmd.scenePath = r.ReadString();
            cmd.codec = r.ReadString();
            cmd.width = r.ReadU32();
            cmd.height = r.ReadU32();
            cmd.fps = r.ReadU32();
            cmd.bitrateKbps = r.ReadU32();
            return cmd;
        }
    };

    /// GetBuildState (since 1.38.0)
    struct GetBuildStateCmd
    {
        /// The newest log line the client has seen (its seq), or 0 for every line the host holds
        uint32_t afterSeq;

        static GetBuildStateCmd Deserialize(BufferReader &r)
        {
            return {r.ReadU32()};
        }
    };

    struct SetImportSettingsCmd
    {
        /// A res:// path to an indexed asset
        std::string path;
        /// The new import settings: a JSON object (the handler checks its shape and size)
        nlohmann::json customData;

        static SetImportSettingsCmd Deserialize(BufferReader &r)
        {
            SetImportSettingsCmd cmd;
            cmd.path = r.ReadString();
            cmd.customData = ReadBoundedJson(r);
            return cmd;
        }
    };

    struct ReadTextAssetCmd
    {
        std::string path;

        static ReadTextAssetCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct WriteTextAssetCmd
    {
        std::string path;
        std::string text;

        static WriteTextAssetCmd Deserialize(BufferReader &r)
        {
            WriteTextAssetCmd cmd;
            cmd.path = r.ReadString();
            cmd.text = r.ReadString();
            return cmd;
        }
    };

    struct CreateScriptAssetCmd
    {
        /// A res:// path ending in .lua
        std::string path;
        /// The script's class name (empty: the file's name)
        std::string className;

        static CreateScriptAssetCmd Deserialize(BufferReader &r)
        {
            CreateScriptAssetCmd cmd;
            cmd.path = r.ReadString();
            cmd.className = r.ReadString();
            return cmd;
        }
    };

    struct CreateFolderCmd
    {
        std::string path;

        static CreateFolderCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct SetCameraPositionCmd
    {
        float x, y, z;

        static SetCameraPositionCmd Deserialize(BufferReader &r)
        {
            return {r.ReadF32(), r.ReadF32(), r.ReadF32()};
        }
    };

    struct CreateSceneCmd
    {
        std::string name;

        static CreateSceneCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct LoadSceneCmd
    {
        /// The scene's JSON text (not a path)
        std::string sceneJson;

        static LoadSceneCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct DeleteSceneCmd
    {
        /// Scene file relative to the scenes directory (see EditorServer::ResolveSceneFile), not a path
        std::string sceneName;

        static DeleteSceneCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct OpenSceneCmd
    {
        /// The scene file: a res:// path ending in .scene
        std::string path;

        static OpenSceneCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct SaveSceneToFileCmd
    {
        /// Where to save: a res:// path ending in .scene, or empty for the open scene's own file
        std::string path;

        static SaveSceneToFileCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct NewSceneCmd
    {
        /// The new scene's file (a res:// path ending in .scene, which mustn't exist yet), or empty for a scene with
        /// no file until it is saved
        std::string path;
        /// The scene's name; empty: the file's name without its extension ("Untitled" without a path)
        std::string name;

        static NewSceneCmd Deserialize(BufferReader &r)
        {
            // Braced initialisation evaluates left to right, so the fields are read in order
            return {r.ReadString(), r.ReadString()};
        }
    };

    struct SetProjectSettingsCmd
    {
        /// A JSON merge patch (RFC 7386) for the project file's settings object
        nlohmann::json settings;

        static SetProjectSettingsCmd Deserialize(BufferReader &r)
        {
            return {ReadBoundedJson(r)};
        }
    };

    struct SetBuildTargetsCmd
    {
        /// A JSON merge patch (RFC 7386) for the project file's build.targets object (since 1.29.0)
        nlohmann::json targets;

        static SetBuildTargetsCmd Deserialize(BufferReader &r)
        {
            return {ReadBoundedJson(r)};
        }
    };

    struct SetBuildSettingsCmd
    {
        /// A JSON merge patch (RFC 7386) for the project's build-wide settings; strictFp (bool, or null for auto; since 1.30.0) and icon (a res:// .png path, or null; since 1.36.0)
        nlohmann::json settings;

        static SetBuildSettingsCmd Deserialize(BufferReader &r)
        {
            return {ReadBoundedJson(r)};
        }
    };

    struct SetStartupSceneCmd
    {
        /// A res:// path to an existing .scene file, or empty for none
        std::string path;

        static SetStartupSceneCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct CreateEntityCmd
    {
        std::string name;

        static CreateEntityCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct DestroyEntityCmd
    {
        /// The GameObject's UUID string
        std::string entityId;

        static DestroyEntityCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct GetEntityTransformCmd
    {
        /// The GameObject's UUID string
        std::string entityId;

        static GetEntityTransformCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct CreateEntityExCmd
    {
        /// The new object's name; empty: the preset's (or "GameObject")
        std::string name;
        /// The parent's UUID string, or empty for a root of the scene
        std::string parentId;
        /// The place among the siblings; negative (-1) or past the last: the last place
        int32_t siblingIndex;
        /// What the object starts with: "" or "Empty", "Cube", "Sphere", "Quad", "Light", "DirectionalLight",
        /// "PointLight" or "SpotLight"
        std::string preset;

        static CreateEntityExCmd Deserialize(BufferReader &r)
        {
            // Braced initialisation evaluates left to right, so the fields are read in order
            return {r.ReadString(), r.ReadString(), r.ReadI32(), r.ReadString()};
        }
    };

    struct SetEntityParentCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// The new parent's UUID string, or empty for a root of the scene
        std::string parentId;
        /// The place among the new siblings; negative (-1) or past the last: the last place
        int32_t siblingIndex;
        /// Whether the object keeps its world transform (its local one changes) rather than its local transform
        bool keepWorldTransform;

        static SetEntityParentCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            std::string parent = r.ReadString();
            const int32_t index = r.ReadI32();
            const bool keep = r.ReadBool();
            return {std::move(id), std::move(parent), index, keep};
        }
    };

    struct SetEntityPropertiesCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// An object with any of name (string), active (bool), tag (string), layer (integer 0 to 31)
        nlohmann::json properties;

        static SetEntityPropertiesCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            nlohmann::json properties = ReadJson(r);
            return {std::move(id), std::move(properties)};
        }
    };

    struct DuplicateEntityCmd
    {
        /// The GameObject's UUID string
        std::string entityId;

        static DuplicateEntityCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct CreatePrefabCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// A res:// path ending in .prefab
        std::string path;
        /// Replace the file when it exists
        bool overwrite = false;

        static CreatePrefabCmd Deserialize(BufferReader &r)
        {
            CreatePrefabCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.path = r.ReadString();
            cmd.overwrite = r.ReadBool();
            return cmd;
        }
    };

    struct InstantiatePrefabCmd
    {
        /// A prefab asset's UUID string or its res:// path
        std::string uuidOrPath;
        /// The parent's UUID string, or empty for a root of the scene
        std::string parentId;
        /// The place among the siblings; negative (-1) or past the last: the last place
        int32_t siblingIndex = -1;
        /// Whether `position` is used
        bool hasPosition = false;
        /// Where the instance's root goes in the world, when hasPosition
        Math::Vector3 position;

        static InstantiatePrefabCmd Deserialize(BufferReader &r)
        {
            // Read in order, one statement each (the arguments of a call have no defined order)
            InstantiatePrefabCmd cmd;
            cmd.uuidOrPath = r.ReadString();
            cmd.parentId = r.ReadString();
            cmd.siblingIndex = r.ReadI32();
            cmd.hasPosition = r.ReadBool();
            cmd.position = ReadVec3(r);
            return cmd;
        }
    };

    struct ApplyPrefabCmd
    {
        /// The GameObject's UUID string
        std::string entityId;

        static ApplyPrefabCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct UnpackPrefabCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// Also unpack the prefab instances inside it, at any depth (since 1.34.0; trailing, default false)
        bool completely = false;

        static UnpackPrefabCmd Deserialize(BufferReader &r)
        {
            UnpackPrefabCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.completely = ReadTrailing(r, &BufferReader::ReadBool, false);
            return cmd;
        }
    };

    struct GetPrefabOverridesCmd
    {
        /// Any object of a prefab instance (since 1.33.0): the answer is for the outermost link it is in
        std::string entityId;

        static GetPrefabOverridesCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct RevertPrefabOverridesCmd
    {
        /// Any object of a prefab instance (since 1.33.0)
        std::string entityId;
        /// What to revert: [{all: true}], or entries {source, component?, path?} (overrides), {removedObject},
        /// {removedComponent}, {addedChild}, {addedComponent} naming entries of GetPrefabOverrides' instance
        nlohmann::json targets;

        static RevertPrefabOverridesCmd Deserialize(BufferReader &r)
        {
            RevertPrefabOverridesCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.targets = ReadBoundedJson(r);
            return cmd;
        }
    };

    struct ApplyPrefabOverridesCmd
    {
        /// Any object of a prefab instance (since 1.34.0)
        std::string entityId;
        /// What to apply: entries as RevertPrefabOverrides' targets
        nlohmann::json targets;
        /// Which prefab of the link path receives them: 0 the outermost instance's prefab, 1 the prefab of the link
        /// inside it that holds the target, and so on; -1 the innermost prefab that holds each target
        int32_t level = -1;

        static ApplyPrefabOverridesCmd Deserialize(BufferReader &r)
        {
            ApplyPrefabOverridesCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.targets = ReadBoundedJson(r);
            cmd.level = r.ReadI32();
            return cmd;
        }
    };

    /// OpenPrefabStage (since 1.26.0)
    struct OpenPrefabStageCmd
    {
        /// A prefab asset's UUID string or its res:// path
        std::string uuidOrPath;
        /// "isolated" or "context"
        std::string mode;
        /// Context placement: an instance of the prefab in the open scene; empty for the first one found
        std::string anchorEntityId;

        static OpenPrefabStageCmd Deserialize(BufferReader &r)
        {
            OpenPrefabStageCmd cmd;
            cmd.uuidOrPath = r.ReadString();
            cmd.mode = r.ReadString();
            cmd.anchorEntityId = r.ReadString();
            return cmd;
        }
    };

    /// SetPrefabStageMode (since 1.26.0)
    struct SetPrefabStageModeCmd
    {
        /// "isolated" or "context"
        std::string mode;

        static SetPrefabStageModeCmd Deserialize(BufferReader &r)
        {
            SetPrefabStageModeCmd cmd;
            cmd.mode = r.ReadString();
            return cmd;
        }
    };

    /// ClosePrefabStage (since 1.26.0)
    struct ClosePrefabStageCmd
    {
        /// Close even with unsaved changes (they are dropped)
        bool discard = false;

        static ClosePrefabStageCmd Deserialize(BufferReader &r)
        {
            ClosePrefabStageCmd cmd;
            cmd.discard = r.ReadBool();
            return cmd;
        }
    };

    struct MoveAssetCmd
    {
        /// A JSON array of AssetMove objects {from, to} (the handler checks its shape and size)
        nlohmann::json moves;

        static MoveAssetCmd Deserialize(BufferReader &r)
        {
            MoveAssetCmd cmd;
            cmd.moves = ReadBoundedJson(r);
            return cmd;
        }
    };

    struct SetPhysicsBackendCmd
    {
        /// "physx" or "jolt" (any case; the host saves it in lower case)
        std::string backend;

        static SetPhysicsBackendCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct SetNetworkSettingsCmd
    {
        /// "none", "authoritative" or "deterministic" (any case), or empty to keep the preset
        std::string preset;
        /// A JSON merge patch for the tunable settings of the network block (an object; {} for none)
        nlohmann::json settings;

        static SetNetworkSettingsCmd Deserialize(BufferReader &r)
        {
            SetNetworkSettingsCmd cmd;
            cmd.preset = r.ReadString();
            cmd.settings = ReadBoundedJson(r);
            return cmd;
        }
    };

    struct GetNetworkValidationCmd
    {
        /// The preset to check, or empty for the project's own
        std::string preset;

        static GetNetworkValidationCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct SerializeEntitiesCmd
    {
        /// A JSON array of the objects' UUID strings (checked by the handler)
        nlohmann::json ids;

        static SerializeEntitiesCmd Deserialize(BufferReader &r)
        {
            return {ReadBoundedJson(r)};
        }
    };

    struct InstantiateEntitiesCmd
    {
        /// The ClipboardPayload as JSON text, parsed by the handler after its size and nesting are checked
        std::string clipboard;
        /// The parent's UUID string, or empty for a root of the scene
        std::string parentId;
        /// The place among the siblings; negative (-1) or past the last: the last place
        int32_t siblingIndex = -1;
        /// Keep a reference to an object or component outside the payload when the open scene has it
        bool keepExternalRefs = false;

        static InstantiateEntitiesCmd Deserialize(BufferReader &r)
        {
            InstantiateEntitiesCmd cmd;
            cmd.clipboard = r.ReadString();
            cmd.parentId = r.ReadString();
            cmd.siblingIndex = r.ReadI32();
            cmd.keepExternalRefs = r.ReadBool();
            return cmd;
        }
    };

    struct GetEntityCmd
    {
        /// The GameObject's UUID string
        std::string entityId;

        static GetEntityCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct SetLocalTransformCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// Relative to its parent (to the scene for a root)
        Math::Vector3 position;
        Math::Quaternion rotation;
        Math::Vector3 scale;

        static SetLocalTransformCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            const Math::Vector3 pos = ReadVec3(r);
            const Math::Quaternion rot = ReadQuat(r);
            const Math::Vector3 scl = ReadVec3(r);
            return {std::move(id), pos, rot, scl};
        }
    };

    struct AddComponentCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// A name from GetComponentTypes
        std::string typeName;

        static AddComponentCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            std::string type = r.ReadString();
            return {std::move(id), std::move(type)};
        }
    };

    struct RemoveComponentCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// The component's UUID string
        std::string componentId;

        static RemoveComponentCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            std::string component = r.ReadString();
            return {std::move(id), std::move(component)};
        }
    };

    struct SetComponentFieldsCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// The component's UUID string
        std::string componentId;
        /// A partial object in the shape GetComponent returns: only its keys are set
        nlohmann::json values;

        static SetComponentFieldsCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            std::string component = r.ReadString();
            nlohmann::json values = ReadBoundedJson(r);
            return {std::move(id), std::move(component), std::move(values)};
        }
    };

    /// Since 1.48.0
    struct ListStoreEntitiesCmd
    {
        /// The most handles answered, whatever maxEntities asks
        static constexpr uint32_t MaxEntities = 1000;

        /// A JSON array of component names (the handler checks its shape)
        nlohmann::json components;
        uint32_t maxEntities;

        static ListStoreEntitiesCmd Deserialize(BufferReader &r)
        {
            ListStoreEntitiesCmd cmd;
            cmd.components = ReadBoundedJson(r);
            cmd.maxEntities = r.ReadU32();
            return cmd;
        }
    };

    /// Since 1.48.0
    struct GetStoreEntitiesCmd
    {
        static constexpr std::size_t MaxEntities = 256;

        /// A JSON array of handles, "slot:generation" (the handler checks its shape and size)
        nlohmann::json entities;

        static GetStoreEntitiesCmd Deserialize(BufferReader &r)
        {
            GetStoreEntitiesCmd cmd;
            cmd.entities = ReadBoundedJson(r);
            return cmd;
        }
    };

    /// Since 1.48.0
    struct SetStoreEntityComponentCmd
    {
        /// "slot:generation"
        std::string entity;
        /// A component's name
        std::string component;
        /// The fields to set, the value of a whole component, or true
        nlohmann::json value;

        static SetStoreEntityComponentCmd Deserialize(BufferReader &r)
        {
            SetStoreEntityComponentCmd cmd;
            cmd.entity = r.ReadString();
            cmd.component = r.ReadString();
            cmd.value = ReadBoundedJson(r);
            return cmd;
        }
    };

    /// Since 1.49.0
    struct BakeNavMeshCmd
    {
        std::string entityId;
        /// A NavMeshSurface's UUID string
        std::string componentId;
        /// The res:// path of the .navmesh file; empty: the one the surface has, or a new one
        std::string path;
        bool overwrite;

        static BakeNavMeshCmd Deserialize(BufferReader &r)
        {
            BakeNavMeshCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.componentId = r.ReadString();
            cmd.path = r.ReadString();
            cmd.overwrite = r.ReadBool();
            return cmd;
        }
    };

    /// Since 1.49.0
    struct GetNavMeshCmd
    {
        /// The most triangles answered, whatever maxTriangles asks
        static constexpr uint32_t MaxTriangles = 200000;

        std::string entityId;
        std::string componentId;
        uint32_t maxTriangles;

        static GetNavMeshCmd Deserialize(BufferReader &r)
        {
            GetNavMeshCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.componentId = r.ReadString();
            cmd.maxTriangles = r.ReadU32();
            return cmd;
        }
    };

    /// Since 1.50.0
    struct GetDecisionsCmd
    {
        std::string entityId;
        /// A LuaComponent's UUID string
        std::string componentId;

        static GetDecisionsCmd Deserialize(BufferReader &r)
        {
            GetDecisionsCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.componentId = r.ReadString();
            return cmd;
        }
    };

    /// Since 1.51.0
    struct GetAnimationsCmd
    {
        std::string entityId;
        /// An Animator's UUID string
        std::string componentId;

        static GetAnimationsCmd Deserialize(BufferReader &r)
        {
            GetAnimationsCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.componentId = r.ReadString();
            return cmd;
        }
    };

    /// Since 1.51.0
    struct PreviewAnimationCmd
    {
        std::string entityId;
        std::string componentId;
        /// The clip's name; empty: no preview
        std::string clip;
        float time;

        static PreviewAnimationCmd Deserialize(BufferReader &r)
        {
            PreviewAnimationCmd cmd;
            cmd.entityId = r.ReadString();
            cmd.componentId = r.ReadString();
            cmd.clip = r.ReadString();
            cmd.time = r.ReadF32();
            return cmd;
        }
    };

    struct GetComponentCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// The component's UUID string
        std::string componentId;

        static GetComponentCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            std::string component = r.ReadString();
            return {std::move(id), std::move(component)};
        }
    };

    struct GetLuaFieldsCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        /// The LuaComponent's UUID string
        std::string componentId;

        static GetLuaFieldsCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            std::string component = r.ReadString();
            return {std::move(id), std::move(component)};
        }
    };

    struct BeginEditGroupCmd
    {
        /// What the group's undo step is called (an Edit menu shows it)
        std::string label;

        static BeginEditGroupCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    struct CreateScriptCmd
    {
        std::string name;

        static CreateScriptCmd Deserialize(BufferReader &r)
        {
            return {r.ReadString()};
        }
    };

    /// The most UUID strings InvokeMenuItem's selection may hold (the same bound as MaxBoundsEntityIds)
    inline constexpr std::size_t MaxInvokeSelection = 4096;

    struct InvokeMenuItemCmd
    {
        /// The item's id (GetEditorUi's menuItems[].id)
        std::string itemId;
        /// A JSON array of the UUID strings of the client's selection
        nlohmann::json selection;
        /// A JSON object with the values of the item's form
        nlohmann::json params;
        /// The uiRevision of the GetEditorUi the request was built from
        uint32_t uiRevision;

        static InvokeMenuItemCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            nlohmann::json selection = ReadBoundedJson(r);
            nlohmann::json params = ReadBoundedJson(r);
            const uint32_t revision = r.ReadU32();
            return {std::move(id), std::move(selection), std::move(params), revision};
        }
    };

    struct InvokeInspectorActionCmd
    {
        /// The UUID string of the component the client's inspector shows (it must be of the section's componentType)
        std::string componentId;
        /// The button's id (GetEditorUi's inspectorSections[].buttons[].id)
        std::string actionId;
        /// A JSON object with the values of the button's form
        nlohmann::json params;
        /// The uiRevision of the GetEditorUi the request was built from
        uint32_t uiRevision;

        static InvokeInspectorActionCmd Deserialize(BufferReader &r)
        {
            std::string component = r.ReadString();
            std::string action = r.ReadString();
            nlohmann::json params = ReadBoundedJson(r);
            const uint32_t revision = r.ReadU32();
            return {std::move(component), std::move(action), std::move(params), revision};
        }
    };

    struct SetEntityTransformCmd
    {
        /// The GameObject's UUID string
        std::string entityId;
        Math::Vector3 position;
        Math::Vector3 rotation; // Euler angles
        Math::Vector3 scale;

        static SetEntityTransformCmd Deserialize(BufferReader &r)
        {
            std::string id = r.ReadString();
            const Math::Vector3 pos = ReadVec3(r);
            const Math::Vector3 rot = ReadVec3(r);
            const Math::Vector3 scl = ReadVec3(r);
            return {std::move(id), pos, rot, scl};
        }
    };

    // ==================== Response Builders ====================

    inline void WriteOk(BufferWriter &w)
    {
        w.WriteU8(static_cast<uint8_t>(ResponseType::Ok));
        w.WriteU32(0);
    }

    /// Error's payload is the message's raw bytes, not a length-prefixed string: the documented special case, kept for
    /// compatibility (protocol.json's encoding.errorPayload)
    inline void WriteError(BufferWriter &w, const std::string &msg = "")
    {
        w.WriteU8(static_cast<uint8_t>(ResponseType::Error));
        w.WriteU32(static_cast<uint32_t>(msg.size()));
        for (char c : msg) w.WriteU8(static_cast<uint8_t>(c));
    }

    /// The stable codes of ErrorCoded (protocol.json's errorCodes): a client branches on them
    inline constexpr std::string_view ErrorCodeReadOnly = "readOnly";
    /// Since 1.12.0: the role bound to the connection may not run the command (a host with a tokens file)
    inline constexpr std::string_view ErrorCodeForbidden = "forbidden";
    /// Since 1.13.0: the host is serving another session and this client is turned away at Hello (it does not outrank
    /// that session and is not the same user): the connection is closed after the answer
    inline constexpr std::string_view ErrorCodeBusy = "busy";
    /// Since 1.14.0: the host was not started with --editor-extensions, so it has no editor extensions to reload or run
    inline constexpr std::string_view ErrorCodeExtensionsDisabled = "extensionsDisabled";
    /// Since 1.14.0: an extension's call failed (a Lua error, a budget trip, a result of the wrong shape, or an error of
    /// a command it sent). InvokeMenuItem answers it, since 1.15.0, and InvokeInspectorAction, since 1.16.0, after taking
    /// back what the call changed.
    inline constexpr std::string_view ErrorCodeExtensionFailed = "extensionFailed";
    /// Since 1.14.0: the extension failed too often in a short time, ran out of its budget or stopped answering, and is
    /// disabled until the extensions are reloaded. InvokeMenuItem answers it, since 1.15.0 (InvokeInspectorAction since
    /// 1.16.0).
    inline constexpr std::string_view ErrorCodeExtensionFaulted = "extensionFaulted";
    /// Since 1.15.0: InvokeMenuItem's (since 1.16.0 also InvokeInspectorAction's) uiRevision is not the host's current one
    inline constexpr std::string_view ErrorCodeStaleUiRevision = "staleUiRevision";
    /// Since 1.15.0: InvokeMenuItem (since 1.16.0 also InvokeInspectorAction) while the client has an edit group open
    inline constexpr std::string_view ErrorCodeEditGroupOpen = "editGroupOpen";
    /// Since 1.26.0: a prefab stage is open, and the command would save, open, swap or play the scene (or is a write sent
    /// by an editor extension): close the stage first
    inline constexpr std::string_view ErrorCodeStageOpen = "stageOpen";
    /// Since 1.26.0: ClosePrefabStage without discard while the stage has unsaved changes
    inline constexpr std::string_view ErrorCodeUnsavedChanges = "unsavedChanges";
    /// Since 1.26.0: SavePrefabStage while an object under the stage's root is linked to the prefab being edited
    inline constexpr std::string_view ErrorCodePrefabCycle = "prefabCycle";

    /// ErrorCoded (since 1.11.0), sent only to a client that asked for it with Hello's errorCodes: the message an Error
    /// would carry, then a code. Unlike Error's, its payload is two length-prefixed strings.
    inline void WriteErrorCoded(BufferWriter &w, std::string_view message, std::string_view code)
    {
        BufferWriter payload;
        payload.WriteString(std::string{message});
        payload.WriteString(std::string{code});

        w.WriteU8(static_cast<uint8_t>(ResponseType::ErrorCoded));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    inline void WriteCameraPosition(BufferWriter &w, float x, float y, float z)
    {
        w.WriteU8(static_cast<uint8_t>(ResponseType::CameraPosition));
        w.WriteU32(12);
        w.WriteF32(x);
        w.WriteF32(y);
        w.WriteF32(z);
    }

    /// RenderFrameIfChanged's response: the frame revision, whether this is a frame (modified) or only the news that
    /// the client's is current, the viewport size, then the pixels (RGBA8, top row first, as FrameData's) to the end of
    /// the payload; none when modified is false
    inline void WriteFrameUpdate(BufferWriter &w, const uint32_t revision, const bool modified, const uint32_t width,
                                 const uint32_t height, std::span<const uint8_t> pixels)
    {
        w.WriteU8(static_cast<uint8_t>(ResponseType::FrameUpdate));
        w.WriteU32(13 + static_cast<uint32_t>(pixels.size()));
        w.WriteU32(revision);
        w.WriteBool(modified);
        w.WriteU32(width);
        w.WriteU32(height);
        w.WriteBytes(pixels);
    }

    /// GetEditorCamera's response: the camera's fields (SetEditorCamera's) then the view and projection matrices
    inline void WriteEditorCamera(BufferWriter &w, const Math::Vector3 &position, const Math::Quaternion &rotation,
                                  const float fovY, const bool orthographic, const float orthoSize,
                                  const float nearPlane, const float farPlane, const Math::Matrix<float, 4, 4> &view,
                                  const Math::Matrix<float, 4, 4> &projection)
    {
        BufferWriter payload;
        WriteVec3(payload, position);
        WriteQuat(payload, rotation);
        payload.WriteF32(fovY);
        payload.WriteBool(orthographic);
        payload.WriteF32(orthoSize);
        payload.WriteF32(nearPlane);
        payload.WriteF32(farPlane);
        WriteMat4(payload, view);
        WriteMat4(payload, projection);

        w.WriteU8(static_cast<uint8_t>(ResponseType::EditorCamera));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// PickEntity's response: the object's UUID string (empty for none), where the ray met it, how far along the ray,
    /// and (since 1.27.0, an optional trailing field) the unit surface normal there facing the camera, zero for a miss
    inline void WritePickResult(BufferWriter &w, const std::string &entityId, const Math::Vector3 &point,
                                const float distance, const Math::Vector3 &normal)
    {
        BufferWriter payload;
        payload.WriteString(entityId);
        WriteVec3(payload, point);
        payload.WriteF32(distance);
        WriteVec3(payload, normal);

        w.WriteU8(static_cast<uint8_t>(ResponseType::PickResult));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// PickEntities's response (since 1.47.0): a JSON array of {entityId, point, distance, normal}, nearest first
    inline void WritePickResults(BufferWriter &w, const nlohmann::json &hits)
    {
        BufferWriter payload;
        WriteJson(payload, hits);

        w.WriteU8(static_cast<uint8_t>(ResponseType::PickResults));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// WritePlaySnapshot's response: the snapshot file's absolute path
    inline void WritePlaySnapshot(BufferWriter &w, const std::string &file)
    {
        BufferWriter payload;
        payload.WriteString(file);

        w.WriteU8(static_cast<uint8_t>(ResponseType::PlaySnapshot));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetPlayState's response
    inline void WritePlayState(BufferWriter &w, const std::string &state, const uint32_t frame, const float time)
    {
        BufferWriter payload;
        payload.WriteString(state);
        payload.WriteU32(frame);
        payload.WriteF32(time);

        w.WriteU8(static_cast<uint8_t>(ResponseType::PlayState));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetEntityBounds's response: a JSON array of {id, min, max}
    inline void WriteBounds(BufferWriter &w, const nlohmann::json &bounds)
    {
        BufferWriter payload;
        WriteJson(payload, bounds);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Bounds));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// ListAssets's response: a JSON array of folder paths, then a JSON array of AssetInfo objects
    inline void WriteAssetList(BufferWriter &w, const nlohmann::json &folders, const nlohmann::json &assets)
    {
        BufferWriter payload;
        WriteJson(payload, folders);
        WriteJson(payload, assets);

        w.WriteU8(static_cast<uint8_t>(ResponseType::AssetList));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetAssetInfo's response: one AssetDetails object
    inline void WriteAssetDetail(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::AssetDetail));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetShaderInfo's response (since 1.32.0): one ShaderInfo object
    inline void WriteShaderInfo(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::ShaderInfo));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetPlugins's response (since 1.37.0): one PluginsInfo object
    inline void WritePlugins(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Plugins));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// The response of the five build commands (since 1.38.0): one BuildInfo object
    inline void WriteBuild(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Build));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// The response of BuildArtifact (since 1.40.0): a BuildArtifactInfo object (a length-prefixed string), then the
    /// chunk's bytes to the end of the payload
    inline void WriteBuildArtifact(BufferWriter &w, const nlohmann::json &info, std::span<const uint8_t> data)
    {
        BufferWriter head;
        WriteJson(head, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::BuildArtifact));
        w.WriteU32(static_cast<uint32_t>(head.Size() + data.size()));
        w.WriteBytes(head.Data());
        w.WriteBytes(data);
    }

    /// The response of StartProfile, StopProfile and GetProfile (since 1.54.0): a ProfileInfo object (a length-prefixed
    /// string), then the capture's bytes to the end of the payload
    inline void WriteProfile(BufferWriter &w, const nlohmann::json &info, std::span<const uint8_t> data)
    {
        BufferWriter head;
        WriteJson(head, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Profile));
        w.WriteU32(static_cast<uint32_t>(head.Size() + data.size()));
        w.WriteBytes(head.Data());
        w.WriteBytes(data);
    }

    /// PluginStoreStart and GetPluginStore (since 1.53.0): a PluginStoreInfo object
    inline void WritePluginStore(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::PluginStore));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// The response of PortOpen, PortData and PortClose (since 1.43.0): a PortInfo object (a length-prefixed string), then
    /// the game's bytes to the end of the payload
    /// RemotePlayStart, RemotePlayStop and GetRemotePlay (since 1.44.0): a RemotePlayInfo object
    inline void WriteRemotePlay(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter head;
        WriteJson(head, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::RemotePlay));
        w.WriteU32(static_cast<uint32_t>(head.Size()));
        w.WriteBytes(head.Data());
    }

    inline void WritePort(BufferWriter &w, const nlohmann::json &info, std::span<const uint8_t> data)
    {
        BufferWriter head;
        WriteJson(head, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Port));
        w.WriteU32(static_cast<uint32_t>(head.Size() + data.size()));
        w.WriteBytes(head.Data());
        w.WriteBytes(data);
    }

    /// ReadTextAsset's response: the file's text
    inline void WriteTextData(BufferWriter &w, const std::string &text)
    {
        BufferWriter payload;
        payload.WriteString(text);

        w.WriteU8(static_cast<uint8_t>(ResponseType::TextData));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// CreateScriptAsset's response: the new file's res:// path and its UUID string
    inline void WriteAssetCreated(BufferWriter &w, const std::string &path, const std::string &uuid)
    {
        BufferWriter payload;
        payload.WriteString(path);
        payload.WriteString(uuid);

        w.WriteU8(static_cast<uint8_t>(ResponseType::AssetCreated));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    inline void WriteEntityCreated(BufferWriter &w, std::string entityId)
    {
        w.WriteU8(static_cast<uint8_t>(ResponseType::EntityCreated));
        w.WriteU32(static_cast<uint32_t>(4 + entityId.size()));
        w.WriteString(entityId);
    }

    /// SerializeEntities' response: the ClipboardPayload as one JSON value
    inline void WriteSerializedEntities(BufferWriter &w, const nlohmann::json &clipboard)
    {
        BufferWriter payload;
        WriteJson(payload, clipboard);
        w.WriteU8(static_cast<uint8_t>(ResponseType::SerializedEntities));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// InstantiateEntities' response: a JSON array of the new topmost objects' UUID strings
    inline void WriteEntitiesCreated(BufferWriter &w, const nlohmann::json &ids)
    {
        BufferWriter payload;
        WriteJson(payload, ids);
        w.WriteU8(static_cast<uint8_t>(ResponseType::EntitiesCreated));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetEngineStats' response (since 1.28.0): the EngineStats as one JSON value
    inline void WriteEngineStats(BufferWriter &w, const nlohmann::json &stats)
    {
        BufferWriter payload;
        WriteJson(payload, stats);
        w.WriteU8(static_cast<uint8_t>(ResponseType::EngineStats));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetPrefabOverrides' response (since 1.33.0): the PrefabOverridesInfo as one JSON value
    inline void WritePrefabOverrides(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);
        w.WriteU8(static_cast<uint8_t>(ResponseType::PrefabOverrides));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// The prefab stage commands' response (since 1.26.0): the PrefabStageInfo as one JSON value
    inline void WritePrefabStageInfo(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);
        w.WriteU8(static_cast<uint8_t>(ResponseType::PrefabStageInfo));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// MoveAsset's response: the AssetsMovedResult {moved, warnings} as one JSON value
    inline void WriteAssetsMoved(BufferWriter &w, const nlohmann::json &result)
    {
        BufferWriter payload;
        WriteJson(payload, result);
        w.WriteU8(static_cast<uint8_t>(ResponseType::AssetsMoved));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetPhysicsBackends' and SetPhysicsBackend's response: the PhysicsBackendsInfo as one JSON value
    inline void WritePhysicsBackends(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);
        w.WriteU8(static_cast<uint8_t>(ResponseType::PhysicsBackends));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetNetworkSettings' and SetNetworkSettings' response: the NetworkSettingsInfo as one JSON value
    inline void WriteNetworkSettings(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);
        w.WriteU8(static_cast<uint8_t>(ResponseType::NetworkSettings));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetNetworkValidation's response: the NetworkValidationReport as one JSON value
    inline void WriteNetworkValidation(BufferWriter &w, const nlohmann::json &report)
    {
        BufferWriter payload;
        WriteJson(payload, report);
        w.WriteU8(static_cast<uint8_t>(ResponseType::NetworkValidation));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    inline void WriteFrameData(BufferWriter &w, uint32_t width, uint32_t height, std::span<const uint8_t> pixels)
    {
        w.WriteU8(static_cast<uint8_t>(ResponseType::FrameData));
        w.WriteU32(8 + static_cast<uint32_t>(pixels.size()));
        w.WriteU32(width);
        w.WriteU32(height);
        w.WriteBytes(pixels);
    }

    /// GetAudio's response: sampleRate, channels, sampleFormat ("float32" or "int16"), frameCount, droppedFrames,
    /// then the samples as raw bytes to the end of the payload (like FrameData's pixels): frameCount * channels
    /// interleaved little-endian samples
    inline void WriteAudioSamples(BufferWriter &w, uint32_t sampleRate, uint32_t channels,
                                  const std::string &sampleFormat, uint32_t frameCount, uint32_t droppedFrames,
                                  std::span<const uint8_t> samples)
    {
        BufferWriter header;
        header.WriteU32(sampleRate);
        header.WriteU32(channels);
        header.WriteString(sampleFormat);
        header.WriteU32(frameCount);
        header.WriteU32(droppedFrames);

        w.WriteU8(static_cast<uint8_t>(ResponseType::AudioSamples));
        w.WriteU32(static_cast<uint32_t>(header.Size() + samples.size()));
        w.WriteBytes(header.Data());
        w.WriteBytes(samples);
    }

    inline void WriteSceneData(BufferWriter &w, const std::string &jsonString)
    {
        BufferWriter payload;
        payload.WriteString(jsonString);

        w.WriteU8(static_cast<uint8_t>(ResponseType::SceneData));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// One SubsystemStatus as it goes on the wire (the state by name)
    struct SubsystemStatusEntry
    {
        std::string name;
        std::string state;
        std::string detail;
    };

    /// healthy (bool), count (u32), then per subsystem: name, state ("Running", "Failed", ...), detail
    inline void WriteEngineHealth(BufferWriter &w, bool healthy, std::span<const SubsystemStatusEntry> subsystems)
    {
        BufferWriter payload;
        payload.WriteBool(healthy);
        payload.WriteU32(static_cast<uint32_t>(subsystems.size()));
        for (const SubsystemStatusEntry &status : subsystems)
        {
            payload.WriteString(status.name);
            payload.WriteString(status.state);
            payload.WriteString(status.detail);
        }

        w.WriteU8(static_cast<uint8_t>(ResponseType::EngineHealth));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    inline void WriteEngineHealth(BufferWriter &w, const N2Engine::EngineHealth &health)
    {
        std::vector<SubsystemStatusEntry> subsystems;
        subsystems.reserve(health.subsystems.size());
        for (const N2Engine::SubsystemStatus &status : health.subsystems)
        {
            subsystems.push_back({status.name, std::string{ToString(status.state)}, status.detail});
        }
        WriteEngineHealth(w, health.IsHealthy(), subsystems);
    }

    /// GetEntityTransform's response: world position, rotation (Euler angles) and scale
    inline void WriteEntityTransform(BufferWriter &w, const Math::Vector3 &position, const Math::Vector3 &rotation,
                                     const Math::Vector3 &scale)
    {
        w.WriteU8(static_cast<uint8_t>(ResponseType::EntityTransform));
        w.WriteU32(36); // 9 floats
        WriteVec3(w, position);
        WriteVec3(w, rotation);
        WriteVec3(w, scale);
    }

    /// One GameObject in GetAllEntities' list
    struct EntityInfo
    {
        /// The GameObject's UUID string
        std::string id;
        std::string name;
    };

    /// count (u32), then each entity's id and name
    inline void WriteEntityList(BufferWriter &w, std::span<const EntityInfo> entities)
    {
        BufferWriter payload;
        payload.WriteU32(static_cast<uint32_t>(entities.size()));
        for (const EntityInfo &entity : entities)
        {
            payload.WriteString(entity.id);
            payload.WriteString(entity.name);
        }

        w.WriteU8(static_cast<uint8_t>(ResponseType::EntityList));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// Hello's response: the server's protocol and engine versions, its optional features (a JSON array of names),
    /// whether it has a project, since 1.11.0 whether it is read-only (--read-only) and, since 1.12.0, the user and role
    /// bound to the connection (empty user and the role "admin" on a host that has no tokens file)
    inline void WriteServerInfo(BufferWriter &w, std::string_view protocolVersion, std::string_view engineVersion,
                                const nlohmann::json &capabilities, bool projectLoaded, bool readOnly,
                                std::string_view user, std::string_view role)
    {
        BufferWriter payload;
        payload.WriteString(std::string{protocolVersion});
        payload.WriteString(std::string{engineVersion});
        WriteJson(payload, capabilities);
        payload.WriteBool(projectLoaded);
        payload.WriteBool(readOnly);
        payload.WriteString(std::string{user});
        payload.WriteString(std::string{role});

        w.WriteU8(static_cast<uint8_t>(ResponseType::ServerInfo));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// PollEvents' response: epoch, nextSeq, dropped, then the events as one JSON array of EditorEvent objects
    inline void WriteEvents(BufferWriter &w, uint32_t epoch, uint32_t nextSeq, uint32_t dropped,
                            const nlohmann::json &events)
    {
        BufferWriter payload;
        payload.WriteU32(epoch);
        payload.WriteU32(nextSeq);
        payload.WriteU32(dropped);
        WriteJson(payload, events);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Events));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// OpenScene's, NewScene's, SaveSceneToFile's and GetOpenScene's response: the open scene's file (a res:// path,
    /// or empty when it has none), its name and UUID, the scene revision and the revision last saved (or opened)
    inline void WriteSceneInfo(BufferWriter &w, const std::string &path, const std::string &name,
                               const std::string &uuid, uint32_t revision, uint32_t savedRevision)
    {
        BufferWriter payload;
        payload.WriteString(path);
        payload.WriteString(name);
        payload.WriteString(uuid);
        payload.WriteU32(revision);
        payload.WriteU32(savedRevision);

        w.WriteU8(static_cast<uint8_t>(ResponseType::SceneInfo));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetProjectInfo's, SetProjectSettings' and SetStartupScene's response: the project's folder and its user://
    /// folder (both absolute, UTF-8), and its project.n2proj as JSON
    inline void WriteProjectInfo(BufferWriter &w, const std::string &rootPath, const std::string &userDataPath,
                                 const nlohmann::json &project)
    {
        BufferWriter payload;
        payload.WriteString(rootPath);
        payload.WriteString(userDataPath);
        WriteJson(payload, project);

        w.WriteU8(static_cast<uint8_t>(ResponseType::ProjectInfo));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetHierarchy's response: the scene revision the nodes were read at, then the nodes as one JSON array of
    /// HierarchyNode objects
    inline void WriteHierarchy(BufferWriter &w, uint32_t revision, const nlohmann::json &nodes)
    {
        BufferWriter payload;
        payload.WriteU32(revision);
        WriteJson(payload, nodes);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Hierarchy));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetEntity's response: the entity as one JSON object (EntityDetails), then its world matrix
    inline void WriteEntityData(BufferWriter &w, const nlohmann::json &entity,
                                const Math::Matrix<float, 4, 4> &worldMatrix)
    {
        BufferWriter payload;
        WriteJson(payload, entity);
        WriteMat4(payload, worldMatrix);

        w.WriteU8(static_cast<uint8_t>(ResponseType::EntityData));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetComponentTypes' response: the types as one JSON array of ComponentSchema objects
    inline void WriteComponentTypes(BufferWriter &w, const nlohmann::json &types)
    {
        BufferWriter payload;
        WriteJson(payload, types);

        w.WriteU8(static_cast<uint8_t>(ResponseType::ComponentTypes));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// AddComponent's response: the new component's UUID string, then its saved values as JSON
    inline void WriteComponentAdded(BufferWriter &w, const std::string &componentId, const nlohmann::json &values)
    {
        BufferWriter payload;
        payload.WriteString(componentId);
        WriteJson(payload, values);

        w.WriteU8(static_cast<uint8_t>(ResponseType::ComponentAdded));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// SetComponentFields' and GetComponent's response: the component's saved values as JSON
    inline void WriteComponentData(BufferWriter &w, const nlohmann::json &values)
    {
        BufferWriter payload;
        WriteJson(payload, values);

        w.WriteU8(static_cast<uint8_t>(ResponseType::ComponentData));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetLuaFields' response: a ComponentSchema as JSON
    inline void WriteLuaFields(BufferWriter &w, const nlohmann::json &schema)
    {
        BufferWriter payload;
        WriteJson(payload, schema);

        w.WriteU8(static_cast<uint8_t>(ResponseType::LuaFields));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetEntityComponentTypes' response (since 1.48.0): an EntityComponentTypesInfo as JSON
    inline void WriteEntityComponentTypes(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::EntityComponentTypes));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// ListStoreEntities' response (since 1.48.0): a StoreEntityListInfo as JSON
    inline void WriteStoreEntityList(BufferWriter &w, const nlohmann::json &list)
    {
        BufferWriter payload;
        WriteJson(payload, list);

        w.WriteU8(static_cast<uint8_t>(ResponseType::StoreEntityList));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetStoreEntities' and SetStoreEntityComponent's response (since 1.48.0): a JSON array of StoreEntityInfo objects
    inline void WriteStoreEntities(BufferWriter &w, const nlohmann::json &entities)
    {
        BufferWriter payload;
        WriteJson(payload, entities);

        w.WriteU8(static_cast<uint8_t>(ResponseType::StoreEntities));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetNavMesh's response (since 1.49.0): a NavMeshInfo as JSON, then nine float32 a triangle
    inline void WriteNavMesh(BufferWriter &w, const nlohmann::json &info, std::span<const std::uint8_t> triangles)
    {
        BufferWriter payload;
        WriteJson(payload, info);
        payload.WriteBytes(triangles);

        w.WriteU8(static_cast<uint8_t>(ResponseType::NavMesh));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetAnimations' response (since 1.51.0): an AnimationsInfo as JSON
    inline void WriteAnimations(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Animations));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetDecisions' response (since 1.50.0): a JSON array of DecisionInfo objects
    inline void WriteDecisions(BufferWriter &w, const nlohmann::json &decisions)
    {
        BufferWriter payload;
        WriteJson(payload, decisions);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Decisions));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// ListEditorExtensions' and ReloadEditorExtensions' response: an EditorExtensionsInfo as JSON
    inline void WriteEditorExtensions(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::EditorExtensions));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetEditorUi's response: an EditorUiInfo as JSON
    inline void WriteEditorUi(BufferWriter &w, const nlohmann::json &ui)
    {
        BufferWriter payload;
        WriteJson(payload, ui);

        w.WriteU8(static_cast<uint8_t>(ResponseType::EditorUi));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// InvokeMenuItem's and InvokeInspectorAction's response: the edit result (as EditResult has it: the item's title or
    /// the button's label as the label, the revision after the call, whether a step can be undone and redone, the
    /// revision last saved) and the ExtensionResultInfo the item or button returned, as JSON
    inline void WriteExtensionResult(BufferWriter &w, const std::string &label, uint32_t revision, bool canUndo,
                                     bool canRedo, uint32_t savedRevision, const nlohmann::json &result)
    {
        BufferWriter payload;
        payload.WriteString(label);
        payload.WriteU32(revision);
        payload.WriteBool(canUndo);
        payload.WriteBool(canRedo);
        payload.WriteU32(savedRevision);
        WriteJson(payload, result);

        w.WriteU8(static_cast<uint8_t>(ResponseType::ExtensionResult));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// Undo's and Redo's response: the label of the step undone or redone, the scene revision after it, whether
    /// another step can be undone and redone, and the revision last saved (or opened)
    inline void WriteEditResult(BufferWriter &w, const std::string &label, uint32_t revision, bool canUndo,
                                bool canRedo, uint32_t savedRevision)
    {
        BufferWriter payload;
        payload.WriteString(label);
        payload.WriteU32(revision);
        payload.WriteBool(canUndo);
        payload.WriteBool(canRedo);
        payload.WriteU32(savedRevision);

        w.WriteU8(static_cast<uint8_t>(ResponseType::EditResult));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetHistory's response: how many steps are done, then the steps (oldest first) as one JSON array of
    /// HistoryEntry objects
    inline void WriteHistory(BufferWriter &w, uint32_t cursor, const nlohmann::json &entries)
    {
        BufferWriter payload;
        payload.WriteU32(cursor);
        WriteJson(payload, entries);

        w.WriteU8(static_cast<uint8_t>(ResponseType::History));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    /// GetAutosave's response: an AutosaveInfo as JSON
    inline void WriteAutosave(BufferWriter &w, const nlohmann::json &info)
    {
        BufferWriter payload;
        WriteJson(payload, info);

        w.WriteU8(static_cast<uint8_t>(ResponseType::Autosave));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }

    inline void WriteScriptData(BufferWriter &w, const std::string &scriptTemplate)
    {
        BufferWriter payload;
        payload.WriteString(scriptTemplate);

        w.WriteU8(static_cast<uint8_t>(ResponseType::ScriptData));
        w.WriteU32(static_cast<uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }
    inline void WriteLuaSyntax(BufferWriter &w, const nlohmann::json &result)
    {
        BufferWriter payload;
        WriteJson(payload, result);
        w.WriteU8(static_cast<std::uint8_t>(ResponseType::LuaSyntax));
        w.WriteU32(static_cast<std::uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }
    inline void WriteAssetPreview(BufferWriter &w, const nlohmann::json &info, std::span<const std::uint8_t> pixels)
    {
        BufferWriter payload;
        WriteJson(payload, info);
        payload.WriteBytes(pixels);
        w.WriteU8(static_cast<std::uint8_t>(ResponseType::AssetPreview));
        w.WriteU32(static_cast<std::uint32_t>(payload.Size()));
        w.WriteBytes(payload.Data());
    }
}
