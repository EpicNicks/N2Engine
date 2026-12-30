#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <future>
#include <system_error>
#include <utility>

#include "engine/Application.hpp"
#include "engine/Layers.hpp"
#include "engine/Logger.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/Time.hpp"
#include "engine/ProjectSettings.hpp"
#include "engine/Version.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/animation/PreviewPose.hpp"
#include "engine/audio/AudioSystem.hpp"
#include "engine/diagnostics/FrameStats.hpp"
#include "engine/diagnostics/ProcessMemory.hpp"
#include "engine/example/renderers/CubeRenderer.hpp"
#include "engine/input/InputTypes.hpp"
#include "engine/input/Mouse.hpp"
#include "engine/example/renderers/QuadRenderer.hpp"
#include "engine/example/renderers/SphereRenderer.hpp"
#include "engine/io/BuildTargets.hpp"
#include "engine/navigation/NavMesh.hpp"
#include "engine/navigation/NavMeshSurface.hpp"
#include "engine/io/ResourceLoader.hpp"
#include "engine/io/ResourceUUID.hpp"
#include "engine/network/NetworkObject.hpp"
#include "engine/network/NetworkSettings.hpp"
#include "engine/physics/IPhysicsBackend.hpp"
#include "engine/physics/PhysicsBackendInfo.hpp"
#include "engine/picking/ScenePicking.hpp"
#include "engine/prefabs/Prefab.hpp"
#include "engine/prefabs/PrefabFile.hpp"
#include "engine/prefabs/PrefabManager.hpp"
#include "engine/prefabs/PrefabNesting.hpp"
#include "engine/rendering/Light.hpp"
#include "engine/rendering/Mesh.hpp"
#include "engine/rendering/Shader.hpp"
#include "engine/sceneManagement/Scene.hpp"
#include "engine/sceneManagement/SceneManager.hpp"
#include "engine/scripting/LuaComponent.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/LuaScript.hpp"
#include "engine/scripting/LuaScriptTemplate.hpp"
#include "engine/ecs/EntityInspection.hpp"
#include "engine/scripting/ScriptDeclarationCache.hpp"
#include "engine/serialization/ComponentRegistry.hpp"
#include "engine/serialization/FieldInfo.hpp"
#include "engine/serialization/JsonLimits.hpp"
#include "engine/serialization/ReferenceResolver.hpp"

#include "renderer/common/FrameRows.hpp"
#include "renderer/common/Renderer.hpp"

#include "editor-server/EditorServer.hpp"
#include "editor-server/PlayStream.hpp"
#include "editor-server/EditorTls.hpp"
#include "editor-server/ExtensionHost.hpp"
#include "editor-server/NetworkPanel.hpp"
#include "editor-server/Protocol.hpp"
#include "editor-server/Commands.hpp"
#include "editor-server/Serialization.hpp"
#include "editor-server/ServerLog.hpp"
#include "editor-server/EditorTooling.hpp"

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#pragma comment(lib, "ws2_32.lib")
#define CLOSE_SOCKET closesocket
#define SOCKET_ERROR_CODE WSAGetLastError()
using NativeSocket = SOCKET;
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <csignal>
#define CLOSE_SOCKET close
#define INVALID_SOCKET -1
#define SOCKET_ERROR_CODE errno
using NativeSocket = int;
#endif

namespace N2Engine::Editor
{
    using namespace Protocol;

    namespace
    {
        // Sockets are kept as int (as before); an invalid SOCKET converts to -1
        constexpr int NoSocket = -1;

        // The kinds of pre-auth failure whose lines are coalesced (AdmitPreAuthLine): each has its own window, and the
        // name is what its summary line calls it
        constexpr std::string_view PreAuthTlsStartFailed = "TLS session not started";
        constexpr std::string_view PreAuthTlsFailed = "TLS handshake failed";
        constexpr std::string_view PreAuthTlsTimedOut = "TLS handshake timed out";
        constexpr std::string_view PreAuthHelloTimedOut = "no Hello in time";
        constexpr std::string_view PreAuthNotHello = "command before Hello";
        constexpr std::string_view PreAuthOversized = "oversized frame before Hello";
        constexpr std::string_view PreAuthUnparsable = "unparsable Hello";
        constexpr std::string_view PreAuthTokenRefused = "Hello refused: wrong token";
        constexpr std::string_view PreAuthVersionRefused = "Hello refused: protocol version";
        constexpr std::string_view PreAuthWriteStalled = "write stalled before Hello";

        /// Makes a connected socket non-blocking, so no single send or recv can outlast the deadline its caller waits on
        /// (the TLS session does the same for its own sockets)
        bool SetSocketNonBlocking(const int socket)
        {
#ifdef _WIN32
            u_long enable = 1;
            return ioctlsocket(static_cast<SOCKET>(socket), FIONBIO, &enable) == 0;
#else
            const int flags = fcntl(socket, F_GETFL, 0);
            return flags >= 0 && fcntl(socket, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
        }

        /// The TCP peer of an accepted socket (getpeername), whichever family the listener produced; Unknown when it
        /// fails (the peer may already have gone) or isn't IP
        PeerAddress ReadSocketPeer(const int socket)
        {
            sockaddr_storage storage{};
            socklen_t size = sizeof(storage);
            if (getpeername(socket, reinterpret_cast<sockaddr *>(&storage), &size) != 0)
            {
                return {};
            }
            if (storage.ss_family == AF_INET && static_cast<size_t>(size) >= sizeof(sockaddr_in))
            {
                sockaddr_in address{};
                std::memcpy(&address, &storage, sizeof(address));
                uint8_t bytes[4];
                std::memcpy(bytes, &address.sin_addr, sizeof(bytes));
                return PeerAddress::IPv4(bytes[0], bytes[1], bytes[2], bytes[3]);
            }
            if (storage.ss_family == AF_INET6 && static_cast<size_t>(size) >= sizeof(sockaddr_in6))
            {
                sockaddr_in6 address{};
                std::memcpy(&address, &storage, sizeof(address));
                std::array<uint8_t, 16> bytes{};
                std::memcpy(bytes.data(), &address.sin6_addr, bytes.size());
                return PeerAddress::IPv6(bytes);
            }
            return {};
        }

        /// The user a Hello payload names, when that is a valid user name (anything else can't be a user of a tokens
        /// file, so it is nothing to key a backoff on); nullopt for a payload that doesn't parse
        std::optional<std::string> UserNamedByHello(const std::vector<uint8_t> &payload)
        {
            try
            {
                BufferReader reader(payload);
                HelloCmd cmd = HelloCmd::Deserialize(reader);
                if (IsValidTokenUserName(cmd.user))
                {
                    return std::move(cmd.user);
                }
            }
            catch (...)
            {
                // A malformed Hello is refused by its handler; it names nobody here
            }
            return std::nullopt;
        }

        /// What a rate-limit line calls a peer: all of loopback is one subject
        std::string RateLimitSubject(const PeerAddress &peer)
        {
            return peer.IsLoopback() ? std::format("loopback (peer={})", peer.ToString())
                                     : std::format("peer={}", peer.ToString());
        }

        /// A path as UTF-8 text for the wire (string() would throw for characters the code page lacks)
        std::string Utf8(const std::filesystem::path &path)
        {
            const std::u8string text = path.u8string();
            return std::string(text.begin(), text.end());
        }

        /// A UTF-8 path from the wire as a filesystem path
        std::filesystem::path FromUtf8(const std::string &text)
        {
            return std::filesystem::path(std::u8string(text.begin(), text.end()));
        }

        std::vector<std::string> PathStrings(const std::vector<IO::ResourcePath> &paths)
        {
            std::vector<std::string> strings;
            strings.reserve(paths.size());
            for (const IO::ResourcePath &path : paths)
            {
                strings.push_back(path.ToString());
            }
            return strings;
        }

        std::expected<std::string, std::string> ReadTextFile(const std::filesystem::path &file)
        {
            std::ifstream stream(file, std::ios::binary);
            if (!stream)
            {
                // A stable reason and nothing of the host's: the caller names the file as its client knows it (a res://
                // path), and this text may reach a remote client (audit F10)
                const int code = errno;
                return std::unexpected(std::string(code == EACCES ? "permission denied"
                                                   : code == ENOENT ? "file not found"
                                                                    : "the file can't be read"));
            }
            std::ostringstream text;
            text << stream.rdbuf();
            if (stream.bad())
            {
                return std::unexpected(std::string("the file can't be read"));
            }
            return std::move(text).str();
        }

        /// A scene's JSON as its file holds it: indented by 2, ending in a newline (diffs well under version control).
        /// Dumped without recursion (the same text as nlohmann's dump): a scene can nest as deep as its cap.
        std::string SceneFileText(const nlohmann::json &scene)
        {
            return JsonLimits::IterativeDump(scene, 2, ' ', false, nlohmann::json::error_handler_t::replace) + "\n";
        }

        /// Prefab links (nested prefabs, docs/serialization.html "Prefab links"): every expanded instance in data the host
        /// writes to a project file becomes its link again (PrefabNesting::Collapse, compared with its prefab as the loader
        /// has it now). Scene JSON (rootGameObjects) or prefab JSON (rootObject, whose objects also lose leftover marks: a
        /// prefab file holds links, not marks). An instance whose prefab can't be loaded stays expanded, logged: nothing
        /// is lost, the file just holds a copy there.
        void CollapseForFile(nlohmann::json &data, const std::string_view what)
        {
            PrefabNesting::ResourcePrefabSource source;
            bool ok = true;
            if (const auto roots = data.find("rootGameObjects"); roots != data.end() && roots->is_array())
            {
                ok = PrefabNesting::Collapse(*roots, source);
            }
            if (const auto root = data.find("rootObject"); root != data.end() && root->is_object())
            {
                ok = PrefabNesting::Collapse(*root, source) && ok;
                PrefabNesting::StripMarks(*root);
            }
            if (!ok)
            {
                ServerLog::Warn(std::format("{}: an instance whose prefab can't be loaded is saved as a copy", what));
            }
        }

        /// One prefab's content as given (a file just read, or the content an instance was expanded from), the others
        /// through the loader
        class OverlayPrefabSource final : public PrefabNesting::PrefabSource
        {
        public:
            std::unordered_map<std::string, nlohmann::json> overlay; // prefab UUID text -> its rootObject

            const nlohmann::json *LoadRoot(const Math::UUID &prefab) override
            {
                if (const auto it = overlay.find(prefab.ToString()); it != overlay.end())
                {
                    return &it->second;
                }
                return _loader.LoadRoot(prefab);
            }

        private:
            PrefabNesting::ResourcePrefabSource _loader;
        };

        bool IsLinkRoot(const nlohmann::json &object)
        {
            const auto linked = object.find("prefabLinked");
            return linked != object.end() && linked->is_boolean() && linked->get<bool>();
        }

        /// The outermost link roots of a scene's JSON (a link root inside another link is part of that one), parents
        /// before children, as pointers into `scene`
        std::vector<nlohmann::json *> OutermostLinkRoots(nlohmann::json &scene)
        {
            std::vector<nlohmann::json *> found;
            std::vector<nlohmann::json *> pending;
            if (const auto roots = scene.find("rootGameObjects"); roots != scene.end() && roots->is_array())
            {
                for (auto it = roots->rbegin(); it != roots->rend(); ++it)
                {
                    pending.push_back(&*it);
                }
            }
            while (!pending.empty())
            {
                nlohmann::json *object = pending.back();
                pending.pop_back();
                if (!object->is_object())
                {
                    continue;
                }
                if (IsLinkRoot(*object) && !object->contains("prefabLink"))
                {
                    found.push_back(object);
                    continue;
                }
                if (const auto children = object->find("children"); children != object->end() && children->is_array())
                {
                    for (auto it = children->rbegin(); it != children->rend(); ++it)
                    {
                        pending.push_back(&*it);
                    }
                }
            }
            return found;
        }

        /// Whether an instance (its JSON) holds a link to one of `prefabs` (UUID texts), itself included
        bool UsesAnyPrefab(const nlohmann::json &instance, const std::unordered_map<std::string, nlohmann::json> &prefabs)
        {
            std::vector<const nlohmann::json *> pending{&instance};
            while (!pending.empty())
            {
                const nlohmann::json &object = *pending.back();
                pending.pop_back();
                if (!object.is_object())
                {
                    continue;
                }
                if (IsLinkRoot(object))
                {
                    if (const auto reference = object.find("prefabReference"); reference != object.end() && reference->is_string())
                    {
                        if (const auto uuid = Math::UUID::FromString(reference->get<std::string>()); uuid && prefabs.contains(uuid->ToString()))
                        {
                            return true;
                        }
                    }
                }
                if (const auto children = object.find("children"); children != object.end() && children->is_array())
                {
                    for (const auto &child : *children)
                    {
                        pending.push_back(&child);
                    }
                }
            }
            return false;
        }

        // ==================== Assets ====================

        /// The extensions ReadTextAsset and WriteTextAsset handle (see EditorServer::IsTextAssetPath), lower case
        constexpr std::array<std::string_view, 18> TextAssetExtensions = {
            ".lua", ".mat", ".scene", ".json", ".txt", ".md", ".csv", ".xml", ".yaml",
            ".yml", ".toml", ".ini", ".cfg", ".glsl", ".vert", ".frag", ".shader", ".n2shader"};

        std::string LowerAscii(const std::string_view text)
        {
            std::string lower(text);
            std::ranges::transform(lower, lower.begin(),
                                   [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return lower;
        }

        /// ListAssets's AssetInfo for an indexed asset (see protocol.json): its path, UUID, type, size, time and sub-assets
        nlohmann::json AssetInfoJson(const IO::AssetMetadata &meta)
        {
            nlohmann::json info{{"path", meta.resourcePath.ToString()},
                                {"uuid", meta.uuid.ToString()},
                                {"type", meta.resourceType},
                                {"size", meta.fileSize},
                                {"modified", meta.lastModified}};
            const std::vector<IO::ResourceLoader::SubAssetIndexEntry> subAssets =
                IO::ResourceLoader::Instance().GetSubAssets(meta.resourcePath);
            if (!subAssets.empty())
            {
                nlohmann::json list = nlohmann::json::array();
                for (const IO::ResourceLoader::SubAssetIndexEntry &entry : subAssets)
                {
                    list.push_back(nlohmann::json{{"key", entry.key}, {"uuid", entry.uuid.ToString()}, {"type", entry.type}});
                }
                info["subAssets"] = std::move(list);
            }
            return info;
        }

        // ==================== Hierarchy and entities ====================

        nlohmann::json Vec3Json(const Math::Vector3 &v)
        {
            return nlohmann::json{{"x", v.x}, {"y", v.y}, {"z", v.z}};
        }

        nlohmann::json QuatJson(const Math::Quaternion &q)
        {
            return nlohmann::json{{"x", q.GetX()}, {"y", q.GetY()}, {"z", q.GetZ()}, {"w", q.GetW()}};
        }

        /// The object with this UUID string in the scene, or nullptr (also for text that isn't a UUID)
        std::shared_ptr<GameObject> FindEntity(Scene &scene, const std::string &entityId)
        {
            if (const auto uuid = Math::UUID::FromString(entityId); uuid.has_value())
            {
                return scene.FindGameObjectByUUID(uuid.value());
            }
            return nullptr;
        }

        std::string NotFoundMessage(const char *what, const std::string &entityId)
        {
            return std::format("{} not found: {}", what, EditorServer::SanitizeForLog(entityId));
        }

        /// What a client is told of an exception a component's deserialiser threw. nlohmann's say what is wrong with the
        /// client's own JSON, so they stay (they name no host path); any other is the engine's own text: a remote client is
        /// told only that the component refused the value, and the text goes to the log (audit F10, ClientText)
        std::string EditExceptionText(const std::exception &error)
        {
            if (dynamic_cast<const nlohmann::json::exception *>(&error) != nullptr)
            {
                return EditorServer::SanitizeForLog(error.what(), 300);
            }
            return ClientText::Failure("", "the component refused the value", EditorServer::SanitizeForLog(error.what(), 300));
        }

        /// A response frame as a remote client may see it: an Error's or ErrorCoded's message with the host's folders
        /// replaced (ClientText::Redact). The frame of a local client, and any other kind, is returned as it is. This is
        /// the net under the sites that build their messages with care: whatever one of them lets through that names the
        /// project's folders is caught here.
        std::vector<uint8_t> RedactErrorFrame(std::vector<uint8_t> frame)
        {
            if (ClientText::IsLocal() || frame.empty())
            {
                return frame;
            }
            const uint8_t type = frame[0];
            if (type != static_cast<uint8_t>(ResponseType::Error) && type != static_cast<uint8_t>(ResponseType::ErrorCoded))
            {
                return frame;
            }
            try
            {
                BufferReader reader(frame);
                (void)reader.ReadU8();
                const std::span<const uint8_t> body = reader.ReadBytes(reader.ReadU32());
                BufferWriter out;
                if (type == static_cast<uint8_t>(ResponseType::Error))
                {
                    WriteError(out, ClientText::Redact(std::string(body.begin(), body.end())));
                }
                else
                {
                    BufferReader payload(body);
                    std::string message = payload.ReadString();
                    const std::string code = payload.ReadString();
                    WriteErrorCoded(out, ClientText::Redact(std::move(message)), code);
                }
                return out.Release();
            }
            catch (...)
            {
                // A frame that isn't what it says it is: the generic Error, never what it held
                BufferWriter out;
                WriteError(out, "Command failed");
                return out.Release();
            }
        }

        /// The UUID string of an object's parent, or empty for a root
        std::string ParentIdOf(const GameObject &gameObject)
        {
            const auto parent = gameObject.GetParent();
            return parent ? parent->GetUUID().ToString() : std::string{};
        }

        /// The fields GetHierarchy and GetEntity share (the EntityHeader of protocol.json, plus what a node adds)
        nlohmann::json HeaderJson(const GameObject &gameObject, const std::string &parentId, const size_t index,
                                  const PrefabOverrideMarks *marks = nullptr)
        {
            nlohmann::json header{
                {"id", gameObject.GetUUID().ToString()},
                {"parentId", parentId},
                {"index", index},
                {"name", gameObject.GetName()},
                {"active", gameObject.IsActive()},
                {"activeInHierarchy", gameObject.IsActiveInHierarchy()},
                {"layer", gameObject.GetLayer()},
                {"tag", gameObject.GetTag()},
            };
            // The prefab asset the object is linked to (since 1.19.0), only when it is
            if (const auto &prefab = gameObject.GetPrefabReference(); prefab.has_value())
            {
                header["prefab"] = prefab->ToString();
            }
            // How many prefab links the object is in, itself counted when it is a link's root (since 1.33.0), only when
            // it is in one
            int linkDepth = gameObject.IsPrefabLinked() || gameObject.GetPrefabLink().has_value() ? 0 : -1;
            if (linkDepth == 0)
            {
                for (const GameObject *at = &gameObject; at != nullptr;)
                {
                    if (at->IsPrefabLinked())
                    {
                        ++linkDepth;
                    }
                    const auto parent = at->GetParent();
                    at = parent.get();
                }
                if (linkDepth == 0 && gameObject.GetPrefabLink().has_value())
                {
                    linkDepth = 1;
                }
                header["linkDepth"] = linkDepth;
            }
            // How the object differs from its prefab (since 1.34.0), only when it does
            if (marks != nullptr)
            {
                const std::string id = gameObject.GetUUID().ToString();
                if (marks->overridden.contains(id))
                {
                    header["overridden"] = true;
                }
                if (marks->addedObjects.contains(id))
                {
                    header["prefabAdded"] = true;
                }
                if (const auto paths = marks->objectPaths.find(id); paths != marks->objectPaths.end())
                {
                    header["overrides"] = paths->second;
                }
            }
            return header;
        }

        /// Appends the object and, depth first, everything under it: a HierarchyNode each
        void AppendHierarchy(const GameObject &gameObject, const std::string &parentId, const size_t index,
                             nlohmann::json &nodes, const PrefabOverrideMarks *marks = nullptr)
        {
            nlohmann::json node = HeaderJson(gameObject, parentId, index, marks);
            node.erase("overrides"); // the inspector's (GetEntity), not the tree's
            nlohmann::json components = nlohmann::json::array();
            for (const auto &component : gameObject.GetAllComponents())
            {
                components.push_back(component->GetTypeName());
            }
            node["components"] = std::move(components);
            nodes.push_back(std::move(node));

            const std::string id = gameObject.GetUUID().ToString();
            size_t childIndex = 0;
            for (const auto &child : gameObject.GetChildren())
            {
                if (child && !child->IsDestroyed())
                {
                    AppendHierarchy(*child, id, childIndex, nodes, marks);
                }
                ++childIndex;
            }
        }

        /// The EntityDetails of protocol.json: header, local transform (when the object has one) and the components
        /// as they are saved
        nlohmann::json EntityDetailsJson(const GameObject &gameObject, const PrefabOverrideMarks *marks = nullptr)
        {
            nlohmann::json entity;
            entity["header"] = HeaderJson(gameObject, ParentIdOf(gameObject), gameObject.GetSiblingIndex(), marks);
            if (const Positionable *positionable = gameObject.GetPositionable())
            {
                entity["transform"] = nlohmann::json{
                    {"position", Vec3Json(positionable->GetLocalPosition())},
                    {"rotation", QuatJson(positionable->GetLocalRotation())},
                    {"scale", Vec3Json(positionable->GetLocalScale())},
                };
            }
            nlohmann::json components = nlohmann::json::array();
            for (const auto &component : gameObject.GetAllComponents())
            {
                nlohmann::json entry{
                    {"type", component->GetTypeName()},
                    {"uuid", component->GetUUID().ToString()},
                    {"values", component->Serialize()},
                };
                // Since 1.34.0: the values that differ from the prefab, and whether the instance added the component
                if (marks != nullptr)
                {
                    const std::string id = component->GetUUID().ToString();
                    if (const auto paths = marks->componentPaths.find(id); paths != marks->componentPaths.end())
                    {
                        entry["overrides"] = paths->second;
                    }
                    if (marks->addedComponents.contains(id))
                    {
                        entry["prefabAdded"] = true;
                    }
                }
                components.push_back(std::move(entry));
            }
            entity["components"] = std::move(components);
            return entity;
        }

        /// The UUID strings of the object and everything under it
        std::vector<std::string> SubtreeIds(const GameObject &gameObject)
        {
            std::vector<std::string> ids{gameObject.GetUUID().ToString()};
            for (const auto &descendant : gameObject.GetChildrenRecursive())
            {
                ids.push_back(descendant->GetUUID().ToString());
            }
            return ids;
        }

        /// What CreateEntityEx's preset adds to the new object (which always gets a transform)
        struct EntityPreset
        {
            std::string_view name;
            /// The new object's name when the request gives none
            std::string_view objectName;
            void (*addComponents)(GameObject &);
        };

        const std::vector<EntityPreset> &EntityPresets()
        {
            static const std::vector<EntityPreset> presets = {
                {"", "GameObject", [](GameObject &) {}},
                {"Empty", "GameObject", [](GameObject &) {}},
                {"Cube", "Cube", [](GameObject &object) { object.AddComponent<Example::CubeRenderer>(); }},
                {"Sphere", "Sphere", [](GameObject &object) { object.AddComponent<Example::SphereRenderer>(); }},
                {"Quad", "Quad", [](GameObject &object) { object.AddComponent<Example::QuadRenderer>(); }},
                {"Light", "Light", [](GameObject &object) { object.AddComponent<Rendering::Light>(); }},
                {"DirectionalLight", "Directional Light", [](GameObject &object)
                {
                    object.AddComponent<Rendering::Light>()->type = Rendering::LightType::Directional;
                }},
                {"PointLight", "Point Light", [](GameObject &object)
                {
                    object.AddComponent<Rendering::Light>()->type = Rendering::LightType::Point;
                }},
                {"SpotLight", "Spot Light", [](GameObject &object)
                {
                    object.AddComponent<Rendering::Light>()->type = Rendering::LightType::Spot;
                }},
            };
            return presets;
        }

        std::string CopyName(std::string base, const std::vector<std::shared_ptr<GameObject>> &siblings);

        /// The name a duplicate of `source` gets among `siblings`, as Unity names it: "Cube" and "Cube (3)" give
        /// "Cube (1)", then "Cube (2)", ... the first of those no sibling has
        std::string DuplicateName(const GameObject &source, const std::vector<std::shared_ptr<GameObject>> &siblings)
        {
            return CopyName(source.GetName(), siblings);
        }

        /// DuplicateName for a name (also what a pasted object is named when a sibling has its name)
        std::string CopyName(std::string base, const std::vector<std::shared_ptr<GameObject>> &siblings)
        {
            // "Cube (3)" is a duplicate of "Cube", not of itself
            if (base.size() > 4 && base.back() == ')')
            {
                const size_t open = base.rfind(" (");
                if (open != std::string::npos && base.size() - open >= 4)
                {
                    const std::string_view digits = std::string_view(base).substr(open + 2, base.size() - open - 3);
                    if (!digits.empty() && std::ranges::all_of(digits, [](const char c) { return c >= '0' && c <= '9'; }))
                    {
                        base.erase(open);
                    }
                }
            }
            for (int number = 1;; ++number)
            {
                std::string candidate = std::format("{} ({})", base, number);
                const bool taken = std::ranges::any_of(siblings, [&candidate](const std::shared_ptr<GameObject> &sibling)
                {
                    return sibling && sibling->GetName() == candidate;
                });
                if (!taken)
                {
                    return candidate;
                }
            }
        }

        /// A resolver that knows every object and component of the scene, by UUID
        ReferenceResolver SceneReferences(const Scene &scene)
        {
            ReferenceResolver references;
            scene.TraverseAll([&references](const std::shared_ptr<GameObject> &gameObject)
            {
                references.RegisterGameObject(gameObject->GetUUID(), gameObject.get());
                for (const auto &component : gameObject->GetAllComponents())
                {
                    references.RegisterComponent(component->GetUUID(), component.get());
                }
            });
            return references;
        }

        // ==================== Copy and paste (EN2) ====================

        constexpr std::size_t MaxSerializeIds = 4096;
        constexpr std::size_t MaxClipboardRoots = 1024;
        constexpr std::size_t MaxClipboardObjects = 10000;
        constexpr std::size_t MaxClipboardBytes = 16u * 1024u * 1024u;
        constexpr std::size_t MaxClipboardValues = 4u * 1000u * 1000u;
        constexpr std::string_view ClipboardFormat = "n2engine.entities";

        /// The name an object pasted among `siblings` gets: its own when no sibling has it, else a copy's name
        std::string PasteName(const std::string &name, const std::vector<std::shared_ptr<GameObject>> &siblings)
        {
            const bool taken = std::ranges::any_of(siblings, [&name](const std::shared_ptr<GameObject> &sibling)
            {
                return sibling && sibling->GetName() == name;
            });
            return taken ? CopyName(name, siblings) : name;
        }

        /// One undo step out of several ops: undone in reverse order, redone in order
        EditOp CombineOps(std::vector<EditOp> ops)
        {
            auto shared = std::make_shared<std::vector<EditOp>>(std::move(ops));
            EditOp combined;
            combined.undo = [shared]() -> EditOutcome
            {
                EditEffect effect;
                for (auto it = shared->rbegin(); it != shared->rend(); ++it)
                {
                    auto outcome = it->undo();
                    if (!outcome)
                    {
                        return outcome;
                    }
                    effect.Merge(std::move(*outcome));
                }
                return effect;
            };
            combined.redo = [shared]() -> EditOutcome
            {
                EditEffect effect;
                for (EditOp &op : *shared)
                {
                    auto outcome = op.redo();
                    if (!outcome)
                    {
                        return outcome;
                    }
                    effect.Merge(std::move(*outcome));
                }
                return effect;
            };
            for (const EditOp &op : *shared)
            {
                combined.undoBytes += op.undoBytes;
                combined.redoBytes += op.redoBytes;
            }
            return combined;
        }

        /// What a pasted payload holds, counted without recursion
        struct ClipboardScan
        {
            std::size_t objects = 0;
            std::size_t levels = 0;
            std::size_t values = 0;
            bool badAssetPath = false;
        };

        /// Whether a res:// string stays inside the assets folder by name (every part a valid asset name, which rules
        /// out dot parts, backslashes and drives); the file system is not touched, a paste reads no file
        bool AssetPathStaysInside(const std::string_view text, const std::function<bool(std::string_view)> &validName)
        {
            std::string_view rest = text.substr(6);
            while (!rest.empty())
            {
                const std::size_t slash = rest.find('/');
                if (!validName(rest.substr(0, slash)))
                {
                    return false;
                }
                if (slash == std::string_view::npos)
                {
                    break;
                }
                rest.remove_prefix(slash + 1);
            }
            return true;
        }

        /// Counts what `whole` holds: every JSON value (and whether a res:// string leaves the assets folder), and the
        /// object trees that start at `roots` (objects inside `whole`). Used for a paste's entities and for a prefab file.
        ClipboardScan ScanTree(const nlohmann::json &whole, const std::vector<const nlohmann::json *> &roots,
                               const std::function<bool(std::string_view)> &validName)
        {
            ClipboardScan scan;
            // Every value of the payload, whatever it is for
            std::vector<const nlohmann::json *> values{&whole};
            while (!values.empty())
            {
                const nlohmann::json *value = values.back();
                values.pop_back();
                if (++scan.values > MaxClipboardValues)
                {
                    return scan;
                }
                if (value->is_string())
                {
                    const std::string &text = value->get_ref<const std::string &>();
                    if (text.starts_with("res://") && !AssetPathStaysInside(text, validName))
                    {
                        scan.badAssetPath = true;
                    }
                }
                else if (value->is_structured())
                {
                    for (const nlohmann::json &child : *value)
                    {
                        values.push_back(&child);
                    }
                }
            }
            // The object tree: every entry of "children" is an object one level down
            std::vector<std::pair<const nlohmann::json *, std::size_t>> pending;
            for (const nlohmann::json *root : roots)
            {
                pending.emplace_back(root, 1);
            }
            while (!pending.empty())
            {
                const auto [object, level] = pending.back();
                pending.pop_back();
                ++scan.objects;
                scan.levels = std::max(scan.levels, level);
                if (scan.objects > MaxClipboardObjects)
                {
                    return scan;
                }
                if (const auto children = object->find("children"); children != object->end() && children->is_array())
                {
                    for (const nlohmann::json &child : *children)
                    {
                        if (child.is_object())
                        {
                            pending.emplace_back(&child, level + 1);
                        }
                    }
                }
            }
            return scan;
        }

        /// ScanTree for a paste: `entities` is the payload's array, each entry a root
        ClipboardScan ScanClipboard(const nlohmann::json &entities, const std::function<bool(std::string_view)> &validName)
        {
            std::vector<const nlohmann::json *> roots;
            for (const nlohmann::json &root : entities)
            {
                roots.push_back(&root);
            }
            return ScanTree(entities, roots, validName);
        }

        // ==================== Components (#6, E5) ====================

        /// The component of the object with this UUID string, or nullptr (also for text that isn't a UUID)
        Component *FindComponentOn(const GameObject &entity, const std::string &componentId)
        {
            const auto uuid = Math::UUID::FromString(componentId);
            if (!uuid.has_value())
            {
                return nullptr;
            }
            for (const auto &component : entity.GetAllComponents())
            {
                if (component->GetUUID() == uuid.value())
                {
                    return component.get();
                }
            }
            return nullptr;
        }

        struct ComponentTarget
        {
            std::shared_ptr<GameObject> entity;
            Component *component = nullptr;
        };

        /// The object and the component of the loaded scene a command names, or the message that says why not
        std::expected<ComponentTarget, std::string> FindComponentTarget(const std::string &entityId,
                                                                        const std::string &componentId)
        {
            Scene *scene = SceneManager::GetCurScene();
            if (scene == nullptr)
            {
                return std::unexpected("No scene loaded");
            }
            ComponentTarget target;
            target.entity = FindEntity(*scene, entityId);
            if (target.entity == nullptr)
            {
                return std::unexpected(NotFoundMessage("Entity", entityId));
            }
            target.component = FindComponentOn(*target.entity, componentId);
            if (target.component == nullptr)
            {
                return std::unexpected(NotFoundMessage("Component", componentId));
            }
            return target;
        }

        /// The UUID strings a reference field's value names, in order, nulls left out
        std::vector<std::string> ReferencedIds(const FieldInfo &field, const nlohmann::json &value)
        {
            std::vector<std::string> ids;
            const auto add = [&ids](const nlohmann::json &one)
            {
                if (one.is_string())
                {
                    const std::string text = one.get<std::string>();
                    // Spelled the one way, so two spellings of an id compare equal
                    const auto uuid = Math::UUID::FromString(text);
                    ids.push_back(uuid.has_value() ? uuid->ToString() : text);
                }
            };
            switch (field.kind)
            {
            case FieldKind::AssetRef:
            case FieldKind::GameObjectRef:
            case FieldKind::ComponentRef:
                // Inside a container (a script's fields) a reference is {"$ref": id}
                add(field.container.empty() ? value : value.at("$ref"));
                break;
            case FieldKind::AssetRefList:
            case FieldKind::GameObjectRefList:
            case FieldKind::ComponentRefList:
                for (const nlohmann::json &one : value)
                {
                    add(one);
                }
                break;
            case FieldKind::PrefabRef:
                // A plain UUID string, also inside a script's fields; "" is none
                if (value.is_string() && !value.get_ref<const std::string &>().empty())
                {
                    add(value);
                }
                break;
            default:
                break;
            }
            return ids;
        }

        /// The references of a value that the scene (or the project's assets) can already be seen not to satisfy:
        /// an object or component that isn't in the scene, a component of another type than the field's, an asset
        /// of another type than the field's. (An asset that resolves to nothing is found by the copy.)
        std::optional<std::string> CheckFieldReferences(const FieldInfo &field, const nlohmann::json &value,
                                                        const ReferenceResolver &sceneReferences)
        {
            for (const std::string &id : ReferencedIds(field, value))
            {
                const auto uuid = Math::UUID::FromString(id);
                if (!uuid.has_value())
                {
                    continue;
                }
                switch (field.kind)
                {
                case FieldKind::GameObjectRef:
                case FieldKind::GameObjectRefList:
                    if (sceneReferences.FindGameObject(uuid.value()) == nullptr)
                    {
                        return std::format("Field '{}': object {} isn't in the scene", field.name, id);
                    }
                    break;
                case FieldKind::ComponentRef:
                case FieldKind::ComponentRefList:
                {
                    const Component *target = sceneReferences.FindComponent(uuid.value());
                    if (target == nullptr)
                    {
                        return std::format("Field '{}': component {} isn't in the scene", field.name, id);
                    }
                    if (field.typeName != "Component" && ComponentRegistry::Instance().IsRegistered(field.typeName) &&
                        target->GetTypeName() != field.typeName)
                    {
                        return std::format("Component {} is a {}; field '{}' expects {}", id, target->GetTypeName(),
                                           field.name, field.typeName);
                    }
                    break;
                }
                case FieldKind::AssetRef:
                case FieldKind::AssetRefList:
                {
                    const IO::AssetMetadata *meta = IO::ResourceLoader::Instance().GetMetadata(uuid.value());
                    if (meta != nullptr && !field.assetType.empty() && meta->resourceType != field.assetType)
                    {
                        return std::format("Asset {} is a {}; field '{}' expects {}", id, meta->resourceType,
                                           field.name, field.assetType);
                    }
                    // Nothing knows the UUID (not a project file, a sub-asset, a runtime asset or a built-in mesh):
                    // refused here, since looking it up as a T would load every model of the project to look for it
                    const bool known = meta != nullptr ||
                                       IO::ResourceLoader::Instance().FindSubAssetLocation(uuid.value()) != nullptr ||
                                       IO::Resources::Instance().GetAsset<Base::Asset>(uuid.value()) != nullptr ||
                                       Rendering::Mesh::FindBuiltin(uuid.value()) != nullptr;
                    if (!known)
                    {
                        return std::format("Field '{}': no {} asset has the UUID {}", field.name,
                                           field.assetType.empty() ? std::string("such") : field.assetType, id);
                    }
                    break;
                }
                case FieldKind::PrefabRef:
                {
                    // Only an indexed .prefab asset: the host's own check of "only .prefab" (a client's picker is a
                    // convenience)
                    const IO::AssetMetadata *meta = IO::ResourceLoader::Instance().GetMetadata(uuid.value());
                    if (meta == nullptr)
                    {
                        return std::format("Field '{}': no Prefab asset has the UUID {}", field.name, id);
                    }
                    if (meta->resourceType != PrefabFile::ResourceTypeName)
                    {
                        return std::format("Asset {} is a {}; field '{}' expects Prefab", id, meta->resourceType,
                                           field.name);
                    }
                    break;
                }
                default:
                    break;
                }
            }
            return std::nullopt;
        }

        /// SetComponentFields: checks `values` (every key a field of the component, every value of its kind, every
        /// reference something the scene or project has), applies them to a copy made from a second instance of the
        /// type (a failure there, or a reference that came out other than asked for, is the answer), and only then
        /// to the component itself, which can't then fail midway. Returns the values the component saves now, and
        /// in `changedKeys` the top-level keys of `values` whose saved value moved.
        std::expected<nlohmann::json, std::string> SetComponentValues(Scene &scene, Component &component,
                                                                      const nlohmann::json &requested,
                                                                      std::vector<std::string> &changedKeys)
        {
            nlohmann::json values = requested;
            const std::vector<FieldInfo> fields = component.DescribeFields();
            if (values.is_object())
            {
                // What GetComponent returned can be sent back: a key that is no field (the uuid, a LuaComponent's
                // scriptPath, the scriptData of one without a script) is accepted when it is what the component
                // has, and refused otherwise
                const nlohmann::json current = component.Serialize();
                std::vector<std::string> echoes;
                for (const auto &[key, value] : values.items())
                {
                    const bool isField = key == "isActive" || std::ranges::any_of(fields, [&key](const FieldInfo &field)
                    {
                        return field.name == key || field.container == key;
                    });
                    if (!isField && current.contains(key) && value == current.at(key))
                    {
                        echoes.push_back(key);
                    }
                }
                for (const std::string &key : echoes)
                {
                    values.erase(key);
                }
                // The check below validates scriptData against the script the component has now; a request that
                // also changes the script would be checked against the wrong one
                if (values.contains("scriptUUID") && values.contains("scriptData") &&
                    values.at("scriptUUID") != current.value("scriptUUID", nlohmann::json()))
                {
                    return std::unexpected("Set the script (scriptUUID) and its data (scriptData) in separate requests");
                }
            }
            // Protocol 1.35.0: an optional state member (shaderState: a Sprite2D's, a UI Image's or a ParticleSystem's shader and
            // its values) is not a field, so it is checked here and taken out of the field check; the copy below applies it
            nlohmann::json optionalStates = nlohmann::json::object();
            if (values.is_object())
            {
                std::vector<std::string> taken;
                for (const auto &[key, value] : values.items())
                {
                    if (!component.HasOptionalState(key))
                    {
                        continue;
                    }
                    // Only shaderState has a validator; another optional state stays refused until it gets one
                    if (key != "shaderState")
                    {
                        return std::unexpected(std::format("'{}' can't be set from the editor", EditorServer::SanitizeForLog(key)));
                    }
                    if (!value.is_null() && !value.is_object())
                    {
                        return std::unexpected(std::format("'{}' must be an object or null", EditorServer::SanitizeForLog(key)));
                    }
                    if (value.is_object())
                    {
                        const auto shader = value.find("shader");
                        if (shader == value.end() || !shader->is_string() || !Math::UUID::FromString(shader->get<std::string>()).has_value())
                        {
                            return std::unexpected(std::format("'{}.shader' must be the UUID of a Shader asset", EditorServer::SanitizeForLog(key)));
                        }
                        const IO::AssetMetadata *meta = IO::ResourceLoader::Instance().GetMetadata(*Math::UUID::FromString(shader->get<std::string>()));
                        if (meta == nullptr || meta->resourceType != "Shader")
                        {
                            return std::unexpected(std::format("'{}.shader' names no Shader asset", EditorServer::SanitizeForLog(key)));
                        }
                        if (const auto params = value.find("params"); params != value.end() && !params->is_object())
                        {
                            return std::unexpected(std::format("'{}.params' must be an object", EditorServer::SanitizeForLog(key)));
                        }
                    }
                    optionalStates[key] = value;
                    taken.push_back(key);
                }
                for (const std::string &key : taken)
                {
                    values.erase(key);
                }
            }
            if (const auto problem = ValidateFieldValues(fields, values))
            {
                return std::unexpected(EditorServer::SanitizeForLog(*problem, 300));
            }
            for (const auto &[key, value] : optionalStates.items())
            {
                values[key] = value;
            }

            // Every field a key names, with the value it is given (a container's own fields included)
            struct Given
            {
                const FieldInfo *field;
                const nlohmann::json *value;
            };
            std::vector<Given> given;
            for (const auto &[key, value] : values.items())
            {
                if (key == "isActive")
                {
                    continue;
                }
                for (const FieldInfo &field : fields)
                {
                    if (field.container.empty() && field.name == key)
                    {
                        given.push_back({&field, &value});
                    }
                    else if (!field.container.empty() && field.container == key && value.contains(field.name))
                    {
                        given.push_back({&field, &value.at(field.name)});
                    }
                }
            }

            const ReferenceResolver sceneReferences = SceneReferences(scene);
            for (const Given &one : given)
            {
                if (const auto problem = CheckFieldReferences(*one.field, *one.value, sceneReferences))
                {
                    return std::unexpected(EditorServer::SanitizeForLog(*problem, 300));
                }
            }

            // The copy: another instance of the type, on an object in no scene, so it is never attached
            const std::shared_ptr<GameObject> holder = GameObject::Create("EditorScratch");
            const std::unique_ptr<Component> scratch = ComponentRegistry::Instance().Create(component.GetTypeName(), *holder);
            if (scratch == nullptr)
            {
                return std::unexpected(std::format("Component type '{}' isn't registered, so it can't be edited",
                                                   EditorServer::SanitizeForLog(component.GetTypeName())));
            }
            ReferenceResolver scratchReferences;
            scratchReferences.SetFallback(&sceneReferences);
            try
            {
                scratch->SetEditorFields(values, &scratchReferences);
                scratchReferences.ResolveAll();
            }
            catch (const nlohmann::json::exception &error)
            {
                return std::unexpected(EditorServer::SanitizeForLog(std::format("Invalid value: {}", error.what()), 300));
            }
            catch (const std::exception &error)
            {
                return std::unexpected(EditExceptionText(error));
            }

            // A reference the copy didn't keep (an asset that isn't there or isn't of the field's type, a component
            // that isn't a T) was dropped by its deserialiser; the request is refused rather than half kept
            const nlohmann::json copied = scratch->Serialize();
            // A shader asked for that the copy did not keep (it would not load, or its header is broken) is refused too
            for (const auto &[key, value] : optionalStates.items())
            {
                if (value.is_object() && !copied.contains(key))
                {
                    return std::unexpected(std::format("'{}': the shader could not be used (see the host's log)",
                                                       EditorServer::SanitizeForLog(key)));
                }
            }
            for (const Given &one : given)
            {
                if (!one.field->container.empty() || !copied.contains(one.field->name))
                {
                    continue;
                }
                const std::vector<std::string> asked = ReferencedIds(*one.field, *one.value);
                const std::vector<std::string> kept = ReferencedIds(*one.field, copied.at(one.field->name));
                if (asked != kept)
                {
                    const auto lost = std::ranges::find_if(asked, [&kept](const std::string &id)
                    {
                        return std::ranges::find(kept, id) == kept.end();
                    });
                    const std::string what = (one.field->kind == FieldKind::AssetRef || one.field->kind == FieldKind::AssetRefList)
                                                 ? std::format("no {} asset has the UUID {}", one.field->assetType.empty() ? std::string("such") : one.field->assetType,
                                                               lost != asked.end() ? *lost : std::string{})
                                                 : std::format("{} can't be used", lost != asked.end() ? *lost : std::string{});
                    return std::unexpected(EditorServer::SanitizeForLog(std::format("Field '{}': {}", one.field->name, what), 300));
                }
            }

            // The component itself
            const nlohmann::json before = component.Serialize();
            ReferenceResolver references;
            references.SetFallback(&sceneReferences);
            try
            {
                component.SetEditorFields(values, &references);
                references.ResolveAll();
                if (const auto active = values.find("isActive"); active != values.end())
                {
                    component.SetActive(active->get<bool>());
                }
            }
            catch (const std::exception &error)
            {
                // The copy took it, so this isn't expected: put back what was saved rather than leave half of it
                ReferenceResolver restore;
                restore.SetFallback(&sceneReferences);
                component.Deserialize(before, &restore);
                restore.ResolveAll();
                return std::unexpected(EditExceptionText(error));
            }

            nlohmann::json after = component.Serialize();
            for (const auto &[key, value] : values.items())
            {
                // An optional state missing on both sides (no shader set) did not change
                const bool changed = component.HasOptionalState(key)
                    ? before.value(key, nlohmann::json()) != after.value(key, nlohmann::json())
                    : (!before.contains(key) || !after.contains(key) || before.at(key) != after.at(key));
                if (changed)
                {
                    changedKeys.push_back(key);
                }
            }
            return after;
        }

        /// SetEntityProperties' properties, checked
        struct EntityProperties
        {
            std::optional<std::string> name;
            std::optional<bool> active;
            std::optional<std::string> tag;
            std::optional<int> layer;
        };

        std::expected<EntityProperties, std::string> ParseEntityProperties(const nlohmann::json &properties)
        {
            if (!properties.is_object())
            {
                return std::unexpected("properties must be a JSON object with any of name, active, tag and layer");
            }
            EntityProperties parsed;
            for (const auto &[key, value] : properties.items())
            {
                if (key == "name" || key == "tag")
                {
                    if (!value.is_string())
                    {
                        return std::unexpected(std::format("{} must be a string", key));
                    }
                    (key == "name" ? parsed.name : parsed.tag) = value.get<std::string>();
                }
                else if (key == "active")
                {
                    if (!value.is_boolean())
                    {
                        return std::unexpected("active must be true or false");
                    }
                    parsed.active = value.get<bool>();
                }
                else if (key == "layer")
                {
                    // Not clamped: a client that means layer 40 has a bug, and finds out
                    if (!value.is_number_integer() || value.get<int64_t>() < 0 || value.get<int64_t>() >= Layers::Count)
                    {
                        return std::unexpected(std::format("layer must be an integer from 0 to {}", Layers::Count - 1));
                    }
                    parsed.layer = static_cast<int>(value.get<int64_t>());
                }
                else
                {
                    return std::unexpected(std::format("Unknown property '{}' (the properties are name, active, tag and "
                                                       "layer)", EditorServer::SanitizeForLog(key)));
                }
            }
            return parsed;
        }

        // ==================== Undo and redo (#6, E6) ====================
        // The halves of an edit below address what they change by UUID, looked up when they run (never by pointer),
        // and set a state captured when the edit was made (not "the opposite of what was asked"), so an undo is exact
        // whatever the request did (a clamped field, a rotation that was normalised, a transform given to an object
        // that had none).

        /// The loaded scene, or the error an edit answers when it runs without one
        std::expected<Scene *, std::string> LoadedScene()
        {
            Scene *scene = SceneManager::GetCurScene();
            if (scene == nullptr)
            {
                return std::unexpected(std::string("No scene loaded"));
            }
            return scene;
        }

        std::expected<std::shared_ptr<GameObject>, std::string> LoadedEntity(const std::string &entityId)
        {
            const auto scene = LoadedScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            std::shared_ptr<GameObject> entity = FindEntity(**scene, entityId);
            if (entity == nullptr)
            {
                return std::unexpected(NotFoundMessage("Entity", entityId));
            }
            return entity;
        }

        EditEffect EffectFor(std::vector<std::string> ids)
        {
            EditEffect effect;
            effect.entityIds = std::move(ids);
            return effect;
        }

        /// JSON kept as text in a step: a parsed nlohmann::json costs several times its text, which the history's byte
        /// limit would not see, so a step holds the text (as a snapshot does) and parses it when it runs. Dumped
        /// without recursion: a step can hold a whole subtree, as deep as the hierarchy cap.
        std::shared_ptr<const std::string> DumpJson(const nlohmann::json &value)
        {
            return std::make_shared<const std::string>(
                JsonLimits::IterativeDump(value, -1, ' ', false, nlohmann::json::error_handler_t::replace));
        }

        std::expected<nlohmann::json, std::string> ParseStored(const std::string &text)
        {
            // What a step saved is the host's own text, but a deep tree is refused here too, before it is parsed
            if (JsonLimits::SceneJsonTooDeep(text))
            {
                return std::unexpected("What the edit saved can't be read back: " + JsonLimits::SceneJsonTooDeepMessage());
            }
            nlohmann::json value = nlohmann::json::parse(text, nullptr, false);
            if (value.is_discarded())
            {
                return std::unexpected(std::string("What the edit saved can't be read back"));
            }
            return value;
        }

        /// "Move Cube": a step's label, with the object's name made safe and short
        std::string Labelled(const std::string_view verb, const std::string_view name)
        {
            return std::format("{} {}", verb, EditorServer::SanitizeForLog(name, 60));
        }

        /// An object's local transform, or that it has none
        struct LocalTransformState
        {
            bool present = false;
            Math::Vector3 position{0.0f, 0.0f, 0.0f};
            Math::Quaternion rotation;
            Math::Vector3 scale{1.0f, 1.0f, 1.0f};

            /// Exactly the same, number for number: Vector3's and Quaternion's operator== allow a small difference, and a
            /// change that small is still a change (it moves the scene revision and the frame)
            [[nodiscard]] bool SameAs(const LocalTransformState &other) const
            {
                return present == other.present && position.x == other.position.x && position.y == other.position.y &&
                       position.z == other.position.z && rotation.GetX() == other.rotation.GetX() &&
                       rotation.GetY() == other.rotation.GetY() && rotation.GetZ() == other.rotation.GetZ() &&
                       rotation.GetW() == other.rotation.GetW() && scale.x == other.scale.x &&
                       scale.y == other.scale.y && scale.z == other.scale.z;
            }
        };

        /// Text for a transform: equal text for equal numbers, which is all a group needs to drop an op. It is
        /// conservative: +0 and -0 print differently, so that op is kept; two NaNs print alike, which only drops an
        /// op that undo and redo would apply as the same text-equal state anyway.
        std::shared_ptr<const std::string> Fingerprint(const LocalTransformState &state)
        {
            return std::make_shared<const std::string>(std::format(
                "{} {:a} {:a} {:a} {:a} {:a} {:a} {:a} {:a} {:a} {:a}", state.present, state.position.x, state.position.y,
                state.position.z, state.rotation.GetX(), state.rotation.GetY(), state.rotation.GetZ(),
                state.rotation.GetW(), state.scale.x, state.scale.y, state.scale.z));
        }

        LocalTransformState LocalTransformOf(const GameObject &gameObject)
        {
            LocalTransformState state;
            if (const Positionable *positionable = gameObject.GetPositionable())
            {
                state.present = true;
                state.position = positionable->GetLocalPosition();
                state.rotation = positionable->GetLocalRotation();
                state.scale = positionable->GetLocalScale();
            }
            return state;
        }

        /// Sets the local transform. A state without one (the object had none) puts the identity on an object that
        /// has one by now: a transform can't be taken away, and the identity is where an object without one is. False
        /// then: the state isn't exactly the one that was captured (the scene saves a "positionable" it didn't).
        bool ApplyLocalTransform(GameObject &gameObject, const LocalTransformState &state)
        {
            if (!state.present && gameObject.GetPositionable() == nullptr)
            {
                return true;
            }
            gameObject.CreatePositionable();
            Positionable *positionable = gameObject.GetPositionable();
            positionable->SetLocalPositionAndRotation(state.position, state.rotation);
            positionable->SetLocalScale(state.scale);
            return state.present;
        }

        /// SetLocalTransform and SetEntityTransform: coalesces with the next transform edit of the same object, and
        /// merges past other objects' in a group (dragging a selection moves several every frame)
        EditOp TransformOp(const std::string &entityId, const LocalTransformState &before,
                           const LocalTransformState &after)
        {
            const auto apply = [entityId](const LocalTransformState &state) -> EditOutcome
            {
                const auto entity = LoadedEntity(entityId);
                if (!entity)
                {
                    return std::unexpected(entity.error());
                }
                const bool exact = ApplyLocalTransform(**entity, state);
                // The children's world matrices moved with it
                EditEffect effect = EffectFor(SubtreeIds(**entity));
                effect.inexact = !exact;
                return effect;
            };
            EditOp op;
            op.undo = [apply, before]() -> EditOutcome { return apply(before); };
            op.redo = [apply, after]() -> EditOutcome { return apply(after); };
            op.coalesceKey = "transform:" + entityId;
            op.commutes = true;
            op.undoState = Fingerprint(before);
            op.redoState = Fingerprint(after);
            op.undoBytes = op.undoState->size();
            op.redoBytes = op.redoState->size();
            return op;
        }

        /// An object's name, tag, layer and own active flag
        struct PropertiesState
        {
            std::string name;
            std::string tag;
            int layer = 0;
            bool active = true;
        };

        PropertiesState PropertiesOf(const GameObject &gameObject)
        {
            return {gameObject.GetName(), gameObject.GetTag(), gameObject.GetLayer(), gameObject.IsActive()};
        }

        EditEffect ApplyProperties(GameObject &gameObject, const PropertiesState &state)
        {
            const bool activeChanged = gameObject.IsActive() != state.active;
            if (gameObject.GetName() != state.name)
            {
                gameObject.SetName(state.name);
            }
            if (gameObject.GetTag() != state.tag)
            {
                gameObject.SetTag(state.tag);
            }
            if (gameObject.GetLayer() != state.layer)
            {
                gameObject.SetLayer(state.layer);
            }
            if (activeChanged)
            {
                gameObject.SetActive(state.active);
            }
            // The active state reaches the whole subtree (activeInHierarchy), as in SetEntityProperties
            return EffectFor(activeChanged ? SubtreeIds(gameObject)
                                           : std::vector<std::string>{gameObject.GetUUID().ToString()});
        }

        /// Text for a state: equal states give equal text (the name and tag are sized, so none runs into the next)
        std::shared_ptr<const std::string> Fingerprint(const PropertiesState &state)
        {
            return std::make_shared<const std::string>(std::format("{}:{}:{}:{}:{}:{}", state.name.size(), state.name,
                                                                    state.tag.size(), state.tag, state.layer, state.active));
        }

        /// SetEntityProperties: `changed` names the properties it changed ("name", ...), so typing a name coalesces
        EditOp PropertiesOp(const std::string &entityId, const PropertiesState &before, const PropertiesState &after,
                            const std::string &changed)
        {
            const auto apply = [entityId](const PropertiesState &state) -> EditOutcome
            {
                const auto entity = LoadedEntity(entityId);
                if (!entity)
                {
                    return std::unexpected(entity.error());
                }
                return ApplyProperties(**entity, state);
            };
            EditOp op;
            op.undo = [apply, before]() -> EditOutcome { return apply(before); };
            op.redo = [apply, after]() -> EditOutcome { return apply(after); };
            op.undoBytes = before.name.size() + before.tag.size();
            op.redoBytes = after.name.size() + after.tag.size();
            op.coalesceKey = "properties:" + entityId + ":" + changed;
            op.undoState = Fingerprint(before);
            op.redoState = Fingerprint(after);
            return op;
        }

        /// Where an object is in the hierarchy: its parent (empty for a root), its place among the siblings and its
        /// local transform (reparenting can keep the world transform, which changes the local one)
        struct PlacementState
        {
            std::string parentId;
            size_t index = 0;
            LocalTransformState transform;
        };

        /// The answer when a tree would nest past the hierarchy cap (the same cap a load enforces): AddChild and
        /// SetParent refuse such a move with only a warning, so a command checks CanAddChild first and says this
        std::string TooDeepMessage(const std::string &childName, const std::string &parentName)
        {
            return std::format("Can't make '{}' a child of '{}': the hierarchy would nest more than {} levels deep",
                               EditorServer::SanitizeForLog(childName), EditorServer::SanitizeForLog(parentName),
                               JsonLimits::MaxHierarchyDepth);
        }

        PlacementState PlacementOf(const GameObject &gameObject)
        {
            return {ParentIdOf(gameObject), gameObject.GetSiblingIndex(), LocalTransformOf(gameObject)};
        }

        EditOutcome ApplyPlacement(const std::string &entityId, const PlacementState &state)
        {
            const auto scene = LoadedScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            const auto entity = LoadedEntity(entityId);
            if (!entity)
            {
                return std::unexpected(entity.error());
            }
            std::shared_ptr<GameObject> parent;
            if (!state.parentId.empty())
            {
                parent = FindEntity(**scene, state.parentId);
                if (parent == nullptr)
                {
                    return std::unexpected(NotFoundMessage("Parent", state.parentId));
                }
                if (parent == *entity || parent->IsChildOf(*entity))
                {
                    return std::unexpected(std::string("The object can't be a child of itself or of its own descendant"));
                }
            }
            if ((*entity)->GetParent() != parent)
            {
                if (parent != nullptr && !parent->CanAddChild(*entity))
                {
                    return std::unexpected(TooDeepMessage((*entity)->GetName(), parent->GetName()));
                }
                // The local transform is put back below, so the world transform needn't be kept
                (*entity)->SetParent(parent, false);
                if ((*entity)->GetParent() != parent)
                {
                    return std::unexpected(std::string("The object couldn't be moved back"));
                }
            }
            const bool exact = ApplyLocalTransform(**entity, state.transform);
            (*entity)->SetSiblingIndex(state.index);
            EditEffect effect = EffectFor(SubtreeIds(**entity));
            effect.inexact = !exact;
            return effect;
        }

        EditOp PlacementOp(const std::string &entityId, const PlacementState &before, const PlacementState &after)
        {
            EditOp op;
            op.undo = [entityId, before]() -> EditOutcome { return ApplyPlacement(entityId, before); };
            op.redo = [entityId, after]() -> EditOutcome { return ApplyPlacement(entityId, after); };
            return op;
        }

        /// Drops every reference to an object and its subtree (and to their components) that other components of the
        /// scene hold, before they are destroyed. A reference is a raw pointer that nothing tracks, so the scene would be
        /// saved (the autosave does, after every edit) and shown with pointers to freed objects. Undoing a destroy puts
        /// the references back by loading the scene as it was, which resolves them again by UUID.
        /// The UUIDs of the objects whose components hold a reference `isObject` or `isComponent` says yes to (an empty
        /// function says no to everything). With `clear` the references are dropped, as ForgetGameObjectsIf and
        /// ForgetComponentsIf do; without, they are left as they are, which finds who a change that drops them itself
        /// (RemoveComponent) will touch. `skip` is a component that isn't asked.
        std::vector<std::string> ReferenceHolders(Scene &scene, const std::function<bool(const GameObject *)> &isObject,
                                                  const std::function<bool(const Component *)> &isComponent,
                                                  const bool clear, const Component *skip = nullptr)
        {
            std::vector<std::string> holders;
            scene.TraverseAll([&](const std::shared_ptr<GameObject> &holder)
            {
                bool held = false;
                const std::function<bool(const GameObject *)> objectProbe = [&](const GameObject *candidate)
                {
                    const bool matches = isObject && isObject(candidate);
                    held = held || matches;
                    return clear && matches;
                };
                const std::function<bool(const Component *)> componentProbe = [&](const Component *candidate)
                {
                    const bool matches = isComponent && isComponent(candidate);
                    held = held || matches;
                    return clear && matches;
                };
                for (const auto &other : holder->GetAllComponents())
                {
                    if (other.get() == skip)
                    {
                        continue;
                    }
                    // Only the kind asked for: a pass over the members costs, and the other kind matches nothing
                    if (isObject)
                    {
                        other->ForgetGameObjectsIf(objectProbe);
                    }
                    if (isComponent)
                    {
                        other->ForgetComponentsIf(componentProbe);
                    }
                }
                if (held)
                {
                    holders.push_back(holder->GetUUID().ToString());
                }
            });
            return holders;
        }

        /// The objects other than the one `component` is on whose references to it a removal will clear (none unless
        /// the scene is opened for editing, the only one that clears them). Asked through ForgetComponentsIf, which is
        /// what a SerializableComponent's ForgetComponent does; a component that overrides ForgetComponent alone is
        /// cleared by the removal but not listed (see the docs).
        std::vector<std::string> HoldersOfComponent(Scene &scene, const Component &component)
        {
            if (!scene.IsEditMode())
            {
                return {};
            }
            return ReferenceHolders(scene, {}, [&component](const Component *candidate) { return candidate == &component; },
                                    false, &component);
        }

        /// Adds the ids in `more` that `ids` doesn't have
        void AppendNewIds(std::vector<std::string> &ids, std::vector<std::string> more)
        {
            std::unordered_set<std::string> known(ids.begin(), ids.end());
            for (std::string &id : more)
            {
                if (known.insert(id).second)
                {
                    ids.push_back(std::move(id));
                }
            }
        }

        /// Returns the objects that held a reference which was dropped, for the change event (the destroyed ones too,
        /// if they held one: the caller lists those already)
        std::vector<std::string> ForgetDestroyed(Scene &scene, const GameObject &root)
        {
            std::unordered_set<const GameObject *> objects{&root};
            std::unordered_set<const Component *> components;
            for (const auto &descendant : root.GetChildrenRecursive())
            {
                objects.insert(descendant.get());
            }
            for (const GameObject *object : objects)
            {
                for (const auto &component : object->GetAllComponents())
                {
                    components.insert(component.get());
                }
            }

            // One pass over the scene, and one over each holder's members, whatever the size of the subtree
            const std::function<bool(const GameObject *)> removedObject = [&objects](const GameObject *candidate)
            {
                return objects.contains(candidate);
            };
            const std::function<bool(const Component *)> removedComponent = [&components](const Component *candidate)
            {
                return components.contains(candidate);
            };
            return ReferenceHolders(scene, removedObject, removedComponent, true);
        }

        /// Destroys an object with everything under it, as DestroyEntity does
        EditOutcome DestroySubtree(const std::string &entityId)
        {
            const auto scene = LoadedScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            const auto entity = LoadedEntity(entityId);
            if (!entity)
            {
                return std::unexpected(entity.error());
            }
            std::vector<std::string> ids = SubtreeIds(**entity);
            if (!(*scene)->DestroyGameObject(*entity))
            {
                return std::unexpected(std::string("The object couldn't be destroyed"));
            }
            if ((*scene)->IsEditMode())
            {
                // The objects that held a reference to something destroyed lost it: their inspectors are stale too
                AppendNewIds(ids, ForgetDestroyed(**scene, **entity));
            }
            (*scene)->ProcessDestroyed();
            return EffectFor(std::move(ids));
        }

        /// Builds an object tree again from its saved form, with the UUIDs it had, and puts it back in its place. A
        /// reference to something outside it resolves through the scene, as for a duplicate.
        EditOutcome RestoreSubtree(const nlohmann::json &subtree, const std::string &parentId, const size_t index)
        {
            const auto scene = LoadedScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            std::shared_ptr<GameObject> parent;
            if (!parentId.empty())
            {
                parent = FindEntity(**scene, parentId);
                if (parent == nullptr)
                {
                    return std::unexpected(NotFoundMessage("Parent", parentId));
                }
            }

            const ReferenceResolver sceneReferences = SceneReferences(**scene);
            ReferenceResolver resolver;
            resolver.SetFallback(&sceneReferences);
            std::shared_ptr<GameObject> restored;
            try
            {
                restored = GameObject::Deserialize(subtree, &resolver);
                resolver.ResolveAll();
            }
            catch (const std::exception &error)
            {
                return std::unexpected(EditExceptionText(error));
            }
            if (restored == nullptr)
            {
                return std::unexpected(std::string("The object couldn't be built again"));
            }

            if (parent != nullptr)
            {
                // Its parent may have been moved deeper since: the rebuilt tree is dropped, not left in no scene
                if (!parent->CanAddChild(restored))
                {
                    return std::unexpected(TooDeepMessage(restored->GetName(), parent->GetName()));
                }
                parent->AddChild(restored, false);
                if (restored->GetParent() != parent)
                {
                    return std::unexpected(std::string("The object couldn't be put back under its parent"));
                }
            }
            else
            {
                (*scene)->AddRootGameObject(restored);
            }
            restored->SetSiblingIndex(index);
            return EffectFor(SubtreeIds(*restored));
        }

        /// CreateEntity, CreateEntityEx and DuplicateEntity: undone by destroying the new tree, redone by building it
        /// again from the saved form it had when it was made. `created` is in its place already.
        EditOp CreatedOp(const GameObject &created)
        {
            const std::string entityId = created.GetUUID().ToString();
            const std::string parentId = ParentIdOf(created);
            const size_t index = created.GetSiblingIndex();
            const auto subtree = DumpJson(created.Serialize());

            EditOp op;
            op.undo = [entityId]() -> EditOutcome { return DestroySubtree(entityId); };
            op.redo = [subtree, parentId, index]() -> EditOutcome
            {
                const auto saved = ParseStored(*subtree);
                if (!saved)
                {
                    return std::unexpected(saved.error());
                }
                return RestoreSubtree(*saved, parentId, index);
            };
            op.redoBytes = subtree->size();
            return op;
        }

        /// CreatePrefab and UnpackPrefab: the object's prefab link (prefabReference) goes from `before` to `after`, and
        /// back. The link is the only thing the step touches.
        EditOp PrefabLinkOp(const std::string &entityId, const std::optional<Math::UUID> &before,
                            const std::optional<Math::UUID> &after)
        {
            const auto apply = [entityId](const std::optional<Math::UUID> &link) -> EditOutcome
            {
                const auto entity = LoadedEntity(entityId);
                if (!entity)
                {
                    return std::unexpected(entity.error());
                }
                (*entity)->SetPrefabReference(link);
                return EffectFor({entityId});
            };
            EditOp op;
            op.undo = [apply, before]() -> EditOutcome { return apply(before); };
            op.redo = [apply, after]() -> EditOutcome { return apply(after); };
            return op;
        }

        /// Removes a component by its UUID, as RemoveComponent does
        EditOutcome RemoveComponentById(const std::string &entityId, const std::string &componentId)
        {
            const auto target = FindComponentTarget(entityId, componentId);
            if (!target)
            {
                return std::unexpected(target.error());
            }
            // Found before the removal clears what they hold
            std::vector<std::string> ids{entityId};
            if (const auto scene = LoadedScene(); scene)
            {
                AppendNewIds(ids, HoldersOfComponent(**scene, *target->component));
            }
            if (!target->entity->RemoveComponent(target->component))
            {
                return std::unexpected(std::string("The component couldn't be removed"));
            }
            return EffectFor(std::move(ids));
        }

        /// Adds a component of a type, built from the saved form it had (its UUID included), to an object
        EditOutcome AddComponentFromValues(const std::string &entityId, const std::string &typeName,
                                           const nlohmann::json &values)
        {
            const auto scene = LoadedScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            const auto entity = LoadedEntity(entityId);
            if (!entity)
            {
                return std::unexpected(entity.error());
            }
            std::unique_ptr<Component> component = ComponentRegistry::Instance().Create(typeName, **entity);
            if (component == nullptr)
            {
                return std::unexpected(std::format("Component type '{}' isn't registered",
                                                   EditorServer::SanitizeForLog(typeName)));
            }

            const ReferenceResolver sceneReferences = SceneReferences(**scene);
            ReferenceResolver resolver;
            resolver.SetFallback(&sceneReferences);
            try
            {
                if (values.contains("uuid") && values.at("uuid").is_string())
                {
                    // A reference the component holds to itself resolves to it
                    if (const auto uuid = Math::UUID::FromString(values.at("uuid").get<std::string>()); uuid.has_value())
                    {
                        resolver.RegisterComponent(uuid.value(), component.get());
                    }
                }
                component->Deserialize(values, &resolver);
                resolver.ResolveAll();
            }
            catch (const std::exception &error)
            {
                return std::unexpected(EditExceptionText(error));
            }
            if ((*entity)->AddComponent(std::move(component)) == nullptr)
            {
                return std::unexpected(std::string("The component couldn't be added"));
            }
            return EffectFor({entityId});
        }

        /// AddComponent: undone by removing the component, redone by adding one again from the values it had
        EditOp AddedComponentOp(const std::string &entityId, const std::string &componentId, const std::string &typeName,
                                const nlohmann::json &values)
        {
            const auto saved = DumpJson(values);
            EditOp op;
            op.undo = [entityId, componentId]() -> EditOutcome { return RemoveComponentById(entityId, componentId); };
            op.redo = [entityId, typeName, saved]() -> EditOutcome
            {
                const auto parsed = ParseStored(*saved);
                if (!parsed)
                {
                    return std::unexpected(parsed.error());
                }
                return AddComponentFromValues(entityId, typeName, *parsed);
            };
            op.redoBytes = saved->size();
            return op;
        }

        /// Sets a component to a saved form (what Serialize returned), references resolved through the scene, as the
        /// restore after a failed SetComponentFields does; `changed` are the keys OnEditorFieldsChanged is told of
        EditOutcome ApplyComponentState(const std::string &entityId, const std::string &componentId,
                                        const nlohmann::json &state, const std::vector<std::string> &changed)
        {
            const auto scene = LoadedScene();
            if (!scene)
            {
                return std::unexpected(scene.error());
            }
            const auto target = FindComponentTarget(entityId, componentId);
            if (!target)
            {
                return std::unexpected(target.error());
            }
            const ReferenceResolver sceneReferences = SceneReferences(**scene);
            ReferenceResolver resolver;
            resolver.SetFallback(&sceneReferences);
            // Deserialize sets the active flag without telling the component (OnActiveFlagChanged), which SetActive does
            // as SetComponentFields did: so the flag is taken out of what is deserialised and set after it
            nlohmann::json withoutActive = JsonLimits::IterativeCopy(state); // component data can nest deep
            std::optional<bool> active;
            if (withoutActive.is_object())
            {
                if (const auto flag = withoutActive.find("isActive"); flag != withoutActive.end() && flag->is_boolean())
                {
                    active = flag->get<bool>();
                    withoutActive.erase(flag);
                }
            }
            try
            {
                target->component->Deserialize(withoutActive, &resolver);
                resolver.ResolveAll();
                if (active.has_value() && target->component->IsActive() != *active)
                {
                    target->component->SetActive(*active);
                }
                target->component->OnEditorFieldsChanged(changed);
            }
            catch (const std::exception &error)
            {
                return std::unexpected(EditExceptionText(error));
            }
            return EffectFor({entityId});
        }

        /// SetComponentFields: before and after are the component's saved form; typing in one field coalesces
        EditOp ComponentFieldsOp(const std::string &entityId, const std::string &componentId,
                                 const nlohmann::json &before, const nlohmann::json &after,
                                 const std::vector<std::string> &changed, const std::string &requestedKeys)
        {
            const auto beforeState = DumpJson(before);
            const auto afterState = DumpJson(after);
            // `changed` is what the request named, the same for every edit that merges into this step (the key has it),
            // so both halves tell the component the same keys
            const auto restore = [entityId, componentId, changed](const std::string &text) -> EditOutcome
            {
                const auto state = ParseStored(text);
                if (!state)
                {
                    return std::unexpected(state.error());
                }
                return ApplyComponentState(entityId, componentId, *state, changed);
            };
            EditOp op;
            op.undo = [restore, beforeState]() -> EditOutcome { return restore(*beforeState); };
            op.redo = [restore, afterState]() -> EditOutcome { return restore(*afterState); };
            op.undoBytes = beforeState->size();
            op.redoBytes = afterState->size();
            op.coalesceKey = "fields:" + entityId + ":" + componentId + ":" + requestedKeys;
            // The saved forms are the states. Equal text drops the op; that is safe even where the dump isn't exact
            // (invalid UTF-8 is replaced): undo and redo both apply that same text, so they would set the same state
            op.undoState = beforeState;
            op.redoState = afterState;
            return op;
        }
    }

    /// The open prefab stage (protocol 1.26.0; see EditorServer::PrefabStageMode): the prefab, its mode, and everything
    /// of the open scene the stage parks while it is open, to put back at close
    struct EditorServer::PrefabStage
    {
        Math::UUID prefabUuid;
        /// The prefab file's res:// path (it follows the UUID when the file moves)
        std::string path;
        /// The prefab's name, as its file has it (Save keeps it)
        std::string name;
        PrefabStageMode mode = PrefabStageMode::Isolated;

        // The parked open scene and what goes with it
        std::unique_ptr<Scene> parkedScene;
        EditHistory parkedHistory;
        uint32_t parkedRevision = 0;
        uint32_t parkedSavedRevision = 0;
        EditorCameraState sceneCamera;
        bool parkedAutosavePending = false;
        bool parkedAutosaveProtected = false;
        bool parkedAutosaveWarned = false;
        bool parkedProtectedAutosaveWarned = false;
        std::optional<std::chrono::steady_clock::time_point> parkedLastAutosave;

        /// The editor camera each mode had when it was left (none before the mode was first shown)
        std::array<std::optional<EditorCameraState>, 2> modeCamera;
        /// Context: the instance of the prefab in the parked scene the stage is shown at (none: at the file's own place)
        std::optional<Math::UUID> anchor;
        /// Context: the root's local transform as the file has it (Save writes it), while the root is placed at the anchor
        std::optional<Transform> rootFileTransform;

        std::vector<std::string> warnings;
        /// The file as the stage last read or wrote it (size and a hash of the bytes): another change is external
        std::uintmax_t fileSize = 0;
        std::size_t fileHash = 0;
        bool externalChange = false;
        /// The prefab's asset is gone (deleted): Save is refused
        bool orphaned = false;
        /// The dirty state the last prefabStageChanged reported
        bool reportedDirty = false;
    };

    EditorServer::EditorServer()
    {
        // Every line logged while the server exists becomes a log event. The subscriber runs on the thread that logged,
        // holding the Logger's lock, so it only copies the line into the ring (under the ring's own mutex) and never logs
        // or waits on another thread (see Logger.hpp)
        _logSubscription = Logger::logEvent += [this](const std::string_view message, const Logger::LogLevel level)
        {
            try
            {
                _events.PushLog(level, message, EventRing::NowUnixMilliseconds(), Logger::CurrentSensitivity());
            }
            catch (...)
            {
                // (bad_alloc) Logging must never fail because the editor couldn't keep a copy of the line
            }
        };
    }

    EditorServer::~EditorServer()
    {
        Stop();
        // A change of the project's plugins gets a moment to end, and is taken into the project file
        if (_pluginStore)
        {
            _pluginStore->Finish();
            _pluginChangesRetryAt = {};
            TakePluginChanges();
        }
        // The keyboard this server installed goes with it
        if (Input::KeySource::Get() == &_keys)
        {
            Input::KeySource::Set(nullptr);
        }
        // Once this returns no subscriber call is running (dispatch holds the Logger's lock), so _events can go
        Logger::logEvent -= _logSubscription;
    }

    bool EditorServer::Start(int port, const std::string &bindAddress)
    {
        if (_running) return true;
        // A client Shutdown stops serving without Stop(): join that thread before starting another
        if (_serverThread.joinable()) Stop();

#ifdef _WIN32
        if (!_socketsInitialized)
        {
            WSADATA wsaData;
            if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
            {
                ServerLog::Error("WSAStartup failed");
                return false;
            }
        }
#endif
        _socketsInitialized = true;

#ifndef _WIN32
        // Belt and braces for writes that don't pass MSG_NOSIGNAL (macOS has no such flag; a library's own writes):
        // the default action for SIGPIPE would end the whole host
        std::signal(SIGPIPE, SIG_IGN);
#endif

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(static_cast<uint16_t>(port));
        if (inet_pton(AF_INET, bindAddress.c_str(), &addr.sin_addr) != 1)
        {
            ServerLog::Error("Invalid bind address (expected an IPv4 address): " + bindAddress);
            return false;
        }

        _listenSocket = static_cast<int>(socket(AF_INET, SOCK_STREAM, IPPROTO_TCP));
        if (_listenSocket == INVALID_SOCKET)
        {
            ServerLog::Error("Failed to create socket");
            _listenSocket = -1;
            return false;
        }

#ifndef _WIN32
        // Lets a restarted host rebind while the last connection is in TIME_WAIT. Not on Windows, where
        // SO_REUSEADDR allows hijacking the port, and the default already rebinds over TIME_WAIT.
        int opt = 1;
        setsockopt(_listenSocket, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#endif

        if (bind(_listenSocket, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0)
        {
            ServerLog::Error("Failed to bind to " + bindAddress + ":" + std::to_string(port));
            CLOSE_SOCKET(_listenSocket);
            _listenSocket = -1;
            return false;
        }

        // A backlog of the workers plus four: the acceptor drains it at once (accept does no handshake), so it only has to
        // absorb a burst; a connection past it is refused by the kernel
        if (listen(_listenSocket, static_cast<int>(_preAuthSlotOptions.totalSlots) + 4) < 0)
        {
            ServerLog::Error("Failed to listen");
            CLOSE_SOCKET(_listenSocket);
            _listenSocket = -1;
            return false;
        }

        // The actual port, in case port 0 asked the OS to pick one
        sockaddr_in boundAddr{};
        socklen_t boundAddrSize = sizeof(boundAddr);
        _port = getsockname(_listenSocket, reinterpret_cast<sockaddr*>(&boundAddr), &boundAddrSize) == 0
                    ? ntohs(boundAddr.sin_port)
                    : port;

        // Every run starts with empty tables; a host with no access token has no failed Hellos, so no limiter
        _rateLimiter.reset();
        if (IsRateLimiting())
        {
            _rateLimiter.emplace(_rateLimitPolicy, _rateLimitClock);
        }

        // Every run starts with empty slots and an empty bucket, and nothing in either queue
        _slots.emplace(_preAuthSlotOptions);
        _handshakeBucket.reset();
        if (_handshakeRate.has_value())
        {
            _handshakeBucket.emplace(*_handshakeRate, _handshakeClock);
        }
        _bucketReported = {};
        _lastAdmissionSummary = std::chrono::steady_clock::now();
        _preAuthLog.emplace(_preAuthLogOptions);
        {
            const std::lock_guard lock(_jobMutex);
            _jobs.clear();
        }
        {
            const std::lock_guard lock(_sessionMutex);
            _handoff.reset();
            _sessionRunning = false;
            _claimId = 0;
            _closeConnection.store(false);
            _sessionReplaced.store(false);
        }
        // A host without any token has no Hello: every client is an admin with no name, and the newest takes over
        _arbiter.emplace(!RequiresAccessToken());

        _commands.Reopen();
        _running = true;
        try
        {
            _sessionThread = std::thread(&EditorServer::SessionLoop, this);
            const size_t workers = _slots->Options().totalSlots;
            _workers.reserve(workers);
            for (size_t i = 0; i < workers; ++i)
            {
                _workers.emplace_back(&EditorServer::PreAuthWorkerLoop, this);
            }
            _serverThread = std::thread(&EditorServer::ServerLoop, this, _listenSocket);
        }
        catch (const std::system_error &e)
        {
            // A thread that can't start: undo what did start, so the host fails to listen instead of half serving
            ServerLog::Error(std::string("Failed to start the editor server's threads: ") + e.what());
            Stop();
            return false;
        }
        ServerLog::Info("Editor server listening on " + bindAddress + ":" + std::to_string(_port));
        ServerLog::Info(std::format("Pre-auth limits: {} slot(s) (at most {} per non-loopback address; loopback may use all), "
                                 "{}; one session at a time: {} (a taking-over client waits up to {} ms for the old "
                                 "session to end); any other second client waits up to {} ms and gets \"{}\"",
                                 _slots->Options().totalSlots, _slots->Options().perAddressSlots,
                                 _handshakeRate.has_value()
                                     ? std::format("handshake rate {}/s in all and {}/s per address",
                                                   _handshakeBucket->Options().globalPerSecond,
                                                   _handshakeBucket->Options().perAddressPerSecond)
                                     : std::string("no handshake rate limit"),
                                 _arbiter->NoTokenHost()
                                     ? "the newest connection takes over (no access token)"
                                     : "the same user's newest connection takes the session over, a higher role preempts it",
                                 _takeoverWait.count(), _busyGrace.count(), BusyError));
        return true;
    }

    void EditorServer::Stop()
    {
        // The network thread never blocks on a socket for long (see Connection::WaitUntilReady), so clearing _running
        // stops it within one poll interval. Closing the queue wakes it if it is waiting for a command's
        // result. A socket is only closed by the thread that owns it (as its connection ends) or, for what is left, here
        // once every thread has exited: closing or shutting down a socket another thread is blocked on doesn't reliably
        // wake it (shutdown doesn't on Windows, close doesn't on Linux).
        _running = false;
        _commands.Close();
        // Wake what waits on a condition variable (the workers for a job, the session thread for a hand-off, an offer for
        // the session to end): each also wakes on its own every PollInterval and looks at _running, so a notification
        // only makes it quicker. The lock is taken so a waiter that has just checked the flag is already waiting.
        {
            const std::lock_guard lock(_jobMutex);
        }
        _jobCv.notify_all();
        {
            const std::lock_guard lock(_sessionMutex);
        }
        _sessionCv.notify_all();

        // Joins: the acceptor first (nothing new arrives), then the workers, then the session thread. No thread waits on
        // another without also watching _running, so none of these can block for more than a poll interval (and a
        // session's wait for the main thread ends because the queue is closed).
        const auto joinsBegan = std::chrono::steady_clock::now();
        if (_serverThread.joinable())
            _serverThread.join();
        for (std::thread &worker : _workers)
        {
            if (worker.joinable())
                worker.join();
        }
        _workers.clear();
        if (_sessionThread.joinable())
            _sessionThread.join();
        StopReport report;
        report.joinTime = std::chrono::steady_clock::now() - joinsBegan;
        report.slotsHeldAfterJoins = _slots.has_value() ? _slots->InUse() : 0;

        // Connections still waiting in the queue or the hand-off slot: closed now that no thread uses a socket. Their
        // slots are released as they go.
        {
            std::deque<PreAuthJob> leftovers;
            {
                const std::lock_guard lock(_jobMutex);
                leftovers.swap(_jobs);
            }
            report.leftoverConnections += leftovers.size();
            leftovers.clear();
        }
        {
            std::optional<HandOff> leftover;
            {
                const std::lock_guard lock(_sessionMutex);
                leftover.swap(_handoff);
                _sessionRunning = false;
            }
            report.leftoverConnections += leftover.has_value() ? 1 : 0;
            leftover.reset();
        }
        report.slotsHeldAfterCleanup = _slots.has_value() ? _slots->InUse() : 0;
        if (_stopHook)
        {
            _stopHook(report);
        }

        if (_listenSocket != -1)
        {
            CLOSE_SOCKET(_listenSocket);
            _listenSocket = -1;
        }
        _port = 0;

#ifdef _WIN32
        if (_socketsInitialized)
        {
            WSACleanup();
        }
#endif
        _socketsInitialized = false;
    }

    size_t EditorServer::ProcessCommands(std::chrono::milliseconds maxWait)
    {
        TakePluginChanges();
        const size_t processed = _commands.Drain(maxWait);
        // The autosave an edit left waiting for its interval (a no-op when none is due)
        FlushAutosave();
        // Asset files changed outside the editor (a no-op unless a client is connected and the interval has passed)
        (void)PollAssetsIfDue();
        // The extension files changed outside the editor (a no-op unless --editor-extensions-watch is on)
        (void)PollEditorExtensionsIfDue();
        return processed;
    }

    void EditorServer::UpdateAudio()
    {
        if (_playMode)
        {
            return; // Application::Tick paces the audio with the game
        }
        auto &audio = Audio::AudioSystem::Instance();
        const auto now = std::chrono::steady_clock::now();
        if (_lastAudioUpdate && audio.IsLoopback())
        {
            // AdvanceStream caps one step (a stalled main thread doesn't mix minutes at once)
            audio.AdvanceStream(std::chrono::duration<double>(now - *_lastAudioUpdate).count());
            audio.Update();
        }
        _lastAudioUpdate = now;
    }

    void EditorServer::PostLog(std::string message, bool isWarning)
    {
        // Fire and forget: the future is dropped, and the line is lost if the queue is already closed
        (void)_commands.Enqueue([message = std::move(message), isWarning]
        {
            if (isWarning)
                ServerLog::Warn(message);
            else
                ServerLog::Info(message);
            return CommandQueue::Response{};
        });
    }

    void EditorServer::PostLogAndWait(std::string message, const bool isWarning)
    {
        std::future<CommandQueue::Response> written = _commands.Enqueue([message = std::move(message), isWarning]
        {
            if (isWarning)
                ServerLog::Warn(message);
            else
                ServerLog::Info(message);
            return CommandQueue::Response{};
        });
        const auto giveUpAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (_running && std::chrono::steady_clock::now() < giveUpAt)
        {
            // Ready also when the queue was closed (the task was dropped, which breaks its promise)
            if (written.wait_for(std::chrono::milliseconds(5)) == std::future_status::ready)
            {
                return;
            }
        }
    }

    bool EditorServer::SetAccessToken(std::string token)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's access token can't change while it is running");
            return false;
        }
        if (!_tokensFile.empty())
        {
            ServerLog::Warn("The editor server has a tokens file, which can't be combined with a single access token");
            return false;
        }
        _accessToken = std::move(token);
        return true;
    }

    std::expected<void, std::string> EditorServer::SetTokensFile(const std::filesystem::path &path)
    {
        if (_running)
        {
            return std::unexpected("the tokens file can't change while the server is running");
        }
        if (!_accessToken.empty())
        {
            return std::unexpected("a tokens file and a single access token (--token-env) can't be combined");
        }
        if (!EditorTlsServer::IsAvailable())
        {
            return std::unexpected("a tokens file needs a build with the TLS library, which supplies the SHA-256 of the "
                                   "token hashes (configure it with -DN2ENGINE_EDITOR_TLS=ON)");
        }
        if (path.empty())
        {
            return std::unexpected("the tokens file has no path");
        }

        std::error_code error;
        std::filesystem::path absolute = std::filesystem::absolute(path, error);
        if (error)
        {
            absolute = path;
        }
        // Looked at before it is read, so a write that lands in between makes the next check see a changed file
        const TokensFileSignature signature = StatTokensFile(absolute);
        auto table = LoadTokensFile(absolute);
        if (!table)
        {
            return std::unexpected(table.error());
        }
        {
            const std::lock_guard lock(_tokensMutex);
            _tokens = std::make_shared<const TokenTable>(std::move(*table));
        }
        _tokensFile = std::move(absolute);
        _tokensLoaded = signature;
        _tokensRejected.reset();
        return {};
    }

    std::shared_ptr<const TokenTable> EditorServer::CurrentTokens() const
    {
        const std::lock_guard lock(_tokensMutex);
        return _tokens;
    }

    bool EditorServer::HelloTokenIsValid(const std::vector<uint8_t> &payload) const
    {
        try
        {
            BufferReader reader(payload);
            const HelloCmd cmd = HelloCmd::Deserialize(reader);
            return Authenticate(cmd.token, cmd.user).has_value();
        }
        catch (...)
        {
            return false; // a malformed Hello authenticates nobody
        }
    }

    std::optional<EditorServer::ConnectionIdentity> EditorServer::Authenticate(const std::string_view token,
                                                                                const std::string_view user) const
    {
        ConnectionIdentity identity;
        if (!_tokensFile.empty())
        {
            const std::optional<TokenHash> digest = HashToken(token);
            const std::shared_ptr<const TokenTable> tokens = CurrentTokens();
            if (!digest || !tokens)
            {
                return std::nullopt;
            }
            // No user named (a client from before 1.12.0): the token is matched across every entry
            const std::optional<TokenEntry> match =
                tokens->Authenticate(*digest, user.empty() ? std::nullopt : std::optional<std::string_view>(user));
            if (!match)
            {
                return std::nullopt;
            }
            identity.authenticated = true;
            identity.user = match->user;
            identity.role = match->role;
            identity.hash = match->hash;
            identity.fromTokensFile = true;
            return identity;
        }
        if (!_accessToken.empty())
        {
            if (!TokensMatch(_accessToken, token))
            {
                return std::nullopt;
            }
            // --token-env: one synthetic user with every right
            identity.authenticated = true;
            identity.user = std::string(LegacyTokenUser);
            identity.role = TokenRole::Admin;
            return identity;
        }
        return identity;
    }

    bool EditorServer::SeesEveryEvent() const
    {
        // The role is bound by Hello on a host with authentication; a host without it has no roles, and its one local
        // user has always read everything
        return !RequiresAccessToken() || CurrentIdentity().role == TokenRole::Admin;
    }

    EditorServer::ConnectionIdentity EditorServer::CurrentIdentity() const
    {
        const std::lock_guard lock(_identityMutex);
        return _identity;
    }

    void EditorServer::SetIdentity(ConnectionIdentity identity)
    {
        const std::lock_guard lock(_identityMutex);
        _identity = std::move(identity);
    }

    void EditorServer::ClearIdentity()
    {
        const std::lock_guard lock(_identityMutex);
        _identity = ConnectionIdentity{};
    }

    void EditorServer::ReloadTokens(const bool force)
    {
        if (_tokensFile.empty())
        {
            return;
        }
        // The signature before the read: a write that lands during it changes the file past this signature, so the next
        // check reloads again instead of trusting a half-seen state
        const TokensFileSignature signature = StatTokensFile(_tokensFile);
        if (!force && (signature == _tokensLoaded || (_tokensRejected.has_value() && signature == *_tokensRejected)))
        {
            return;
        }

        auto table = LoadTokensFile(_tokensFile);
        if (!table)
        {
            // Not tried again until the file changes (or a reload is asked for), so a bad file isn't a warning per connection
            _tokensRejected = signature;
            PostLog("Couldn't reload the tokens file, so the previous tokens stay in force: " + table.error(), true);
            return;
        }
        const size_t users = table->Size();
        {
            const std::lock_guard lock(_tokensMutex);
            _tokens = std::make_shared<const TokenTable>(std::move(*table));
        }
        _tokensLoaded = signature;
        _tokensRejected.reset();
        PostLog(std::format("Reloaded the tokens file: {} user(s)", users));
        CheckIdentityAgainstTokens();
    }

    void EditorServer::CheckIdentityAgainstTokens()
    {
        // The table first, then the identity's lock: the identity is read and the close flag set in one step, so the
        // verdict is about the session that holds the identity now and can't land on the next one (BeginSessionState and
        // EndSessionState clear the identity and the flag under the same lock). Lock order: identity, never the reverse.
        const std::shared_ptr<const TokenTable> tokens = CurrentTokens();
        ConnectionIdentity identity;
        {
            const std::lock_guard lock(_identityMutex);
            if (!_identity.fromTokensFile)
            {
                return;
            }
            identity = _identity;
            const TokenEntry *entry = tokens ? tokens->Find(identity.user) : nullptr;
            if (entry != nullptr && entry->role == identity.role && TokenHashesEqual(entry->hash, identity.hash))
            {
                return;
            }
            _closeConnection.store(true);
        }
        PostLog(std::format("Closing the connection of user={} role={}: the reloaded tokens file no longer grants it",
                            identity.user, TokenRoleName(identity.role)),
                true);
    }

    void EditorServer::BeginSessionState()
    {
        // The close request is NOT cleared here: a takeover or preemption may have asked this session to end since the
        // session thread took it (SessionLoop clears the request, under the lock that request is made under, before that)
        const std::lock_guard lock(_identityMutex);
        _identity = ConnectionIdentity{};
    }

    void EditorServer::EndSessionState()
    {
        // A served game never outlives the session that started it (since 1.42.0); a build that is only compiling goes on
        if (_build)
        {
            _build->CancelServing();
        }
        // Nor does a remote play (1.44.0)
        if (_remotePlay)
        {
            _remotePlay->Stop();
        }
        // The streams to it end with it, and with the session in any case (1.43.0)
        if (_ports)
        {
            _ports->CloseAll();
        }
        const std::lock_guard lock(_identityMutex);
        _identity = ConnectionIdentity{};
        _closeConnection.store(false);
    }

    void EditorServer::ServiceTokens()
    {
        if (_tokensReloadRequested.exchange(false))
        {
            ReloadTokens(true);
        }
    }

    bool EditorServer::RoleAllows(const TokenRole role, const uint8_t commandType)
    {
        if (role == TokenRole::Admin)
        {
            return true;
        }
        // Default deny: a command nobody classified is an admin's alone
        const std::optional<CommandClass> commandClass = ClassifyCommand(commandType);
        if (!commandClass.has_value())
        {
            return false;
        }
        if (role == TokenRole::Editor)
        {
            return *commandClass != CommandClass::Admin;
        }
        return *commandClass == CommandClass::Read;
    }

    std::string EditorServer::RoleDeniedMessage(const TokenRole role, const uint8_t commandType)
    {
        return std::format("forbidden: role {} is not allowed to run {}", TokenRoleName(role), CommandName(commandType));
    }

    bool EditorServer::IsAdminOnlySettingsBlock(const std::string_view block)
    {
        return block == "determinism";
    }

    bool EditorServer::IsLocalClient() const
    {
        return !HasTokensFile() && !_callerRemote.load() && !_sessionRemote.load();
    }

    std::vector<ClientText::HostRoot> EditorServer::HostRoots() const
    {
        std::vector<ClientText::HostRoot> roots;
        if (_project)
        {
            // The assets folder is what res:// names; the rest of the project is "<project>". The res:// folder is the
            // same one SetProject gives the event ring (EventRing::SetHostRoots), so an error frame and a public log
            // line spell a project file the same way. The ring gets only that one: it writes every root it knows as
            // res://, and the other folders here are not res://.
            roots.push_back({_project->root / "assets", "res://"});
            roots.push_back({_project->root, "<project>"});
        }
        if (!_scenesDirectory.empty())
        {
            roots.push_back({_scenesDirectory, "<scenes>"});
        }
        if (const std::filesystem::path userData = IO::ResourceLoader::Instance().GetUserDataRoot(); !userData.empty())
        {
            roots.push_back({userData, "user://"});
        }
        std::error_code error;
        if (const std::filesystem::path current = std::filesystem::current_path(error);
            !error && !current.empty() && !current.relative_path().empty())
        {
            // Not when the working folder is the top of a drive or of the file system ("C:\", "/"): that would match
            // nearly anything (RedactHostPaths skips such a folder too)
            roots.push_back({current, "<host>"});
        }
        return roots;
    }

    std::string EditorServer::ClientPath(const std::filesystem::path &file) const
    {
        if (IsLocalClient())
        {
            return Utf8(file);
        }
        return _project ? ClientText::RelativeTo(file, _project->root) : std::string{};
    }

    bool EditorServer::SetRateLimiting(const bool enabled)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's rate limiting can't change while it is running");
            return false;
        }
        _rateLimiting = enabled;
        return true;
    }

    bool EditorServer::SetRateLimitPolicy(const RateLimitPolicy &policy)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's rate limit policy can't change while it is running");
            return false;
        }
        _rateLimitPolicy = policy;
        return true;
    }

    bool EditorServer::SetRateLimitClock(RateLimiter::Clock clock)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's rate limit clock can't change while it is running");
            return false;
        }
        _rateLimitClock = std::move(clock);
        return true;
    }

    bool EditorServer::SetPeerAddressProvider(PeerAddressProvider provider)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's peer address provider can't change while it is running");
            return false;
        }
        _peerAddressProvider = std::move(provider);
        return true;
    }

    std::string EditorServer::PeerSuffix() const
    {
        const std::lock_guard lock(_peerMutex);
        return _peerText.empty() ? std::string{} : " peer=" + _peerText;
    }

    void EditorServer::SetPeerText(std::string text)
    {
        const std::lock_guard lock(_peerMutex);
        _peerText = std::move(text);
    }

    std::string EditorServer::LoggableClaimedUser(const std::string_view claimed) const
    {
        if (claimed.empty() || !HasTokensFile())
        {
            return "-";
        }
        const std::shared_ptr<const TokenTable> tokens = CurrentTokens();
        if (tokens && tokens->Find(claimed) != nullptr)
        {
            return std::string{claimed};
        }
        return "?";
    }

    void EditorServer::LogRateLimitOutcome(const RateLimiter::FailureOutcome &outcome, const std::string_view user,
                                           const PeerAddress &peer)
    {
        // One line per backoff that starts, never per refused connection; no token, only the peer and the user's name
        if (outcome.address.has_value())
        {
            PostLog(std::format("Rate limit: {} is backed off for {} ms after {} failed Hellos; its connections are "
                                "closed until then", RateLimitSubject(peer), outcome.address->duration.count(),
                                outcome.address->failures),
                    true);
        }
        if (outcome.user.has_value())
        {
            PostLog(std::format("Rate limit: user={} is backed off for {} ms after {} failed Hellos naming it, from any "
                                "address; a Hello naming it is still checked (the right token gets in and clears it, a wrong one is counted) (last from peer={})",
                                LoggableClaimedUser(user), outcome.user->duration.count(), outcome.user->failures,
                                peer.ToString()),
                    true);
        }
    }

    bool EditorServer::SetHelloTimeout(std::chrono::milliseconds timeout)
    {
        if (_running || timeout <= std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's Hello timeout can't change while it is running, or be zero or negative");
            return false;
        }
        _helloTimeout = timeout;
        return true;
    }

    bool EditorServer::SetTlsHandshakeTimeout(const std::chrono::milliseconds timeout)
    {
        if (_running || timeout <= std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's TLS handshake timeout can't change while it is running, or be zero or "
                         "negative");
            return false;
        }
        _tlsHandshakeTimeout = timeout;
        return true;
    }

    bool EditorServer::SetIdleTimeout(const std::chrono::milliseconds timeout)
    {
        if (_running || timeout < std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's idle timeout can't change while it is running, or be negative");
            return false;
        }
        _idleTimeout = timeout;
        return true;
    }

    bool EditorServer::SetWriteTimeout(const std::chrono::milliseconds timeout)
    {
        if (_running || timeout <= std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's write timeout can't change while it is running, or be zero or negative");
            return false;
        }
        _writeTimeout = timeout;
        return true;
    }

    bool EditorServer::SetMaxSessionAge(const std::chrono::milliseconds age)
    {
        if (_running || age < std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's maximum session age can't change while it is running, or be negative");
            return false;
        }
        _maxSessionAge = age;
        return true;
    }

    bool EditorServer::SetConnectionClock(ConnectionClock clock)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's connection clock can't change while it is running");
            return false;
        }
        _connectionClock = std::move(clock);
        return true;
    }

    bool EditorServer::SetAcceptedSocketHook(AcceptedSocketHook hook)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's accepted-socket hook can't change while it is running");
            return false;
        }
        _acceptedSocketHook = std::move(hook);
        return true;
    }

    bool EditorServer::SetPreAuthSlots(const size_t slots)
    {
        if (_running || slots < 1 || slots > MaxPreAuthSlots)
        {
            ServerLog::Warn(std::format("The editor server's pre-auth slots can't change while it is running, and must be "
                                     "from 1 to {}",
                                     MaxPreAuthSlots));
            return false;
        }
        _preAuthSlotOptions.totalSlots = slots;
        return true;
    }

    bool EditorServer::SetPreAuthSlotsPerAddress(const size_t slots)
    {
        if (_running || slots < 1)
        {
            ServerLog::Warn("The editor server's pre-auth slots per address can't change while it is running, and must be at "
                         "least 1");
            return false;
        }
        _preAuthSlotOptions.perAddressSlots = slots;
        return true;
    }

    bool EditorServer::SetHandshakeRateLimit(std::optional<TokenBucketOptions> options, TokenBucket::Clock clock)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's handshake rate limit can't change while it is running");
            return false;
        }
        _handshakeRate = std::move(options);
        _handshakeClock = std::move(clock);
        return true;
    }

    bool EditorServer::SetBusyGrace(const std::chrono::milliseconds grace)
    {
        if (_running || grace < std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's busy grace can't change while it is running, or be negative");
            return false;
        }
        _busyGrace = grace;
        return true;
    }

    bool EditorServer::SetTakeoverWait(const std::chrono::milliseconds wait)
    {
        if (_running || wait < std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's takeover wait can't change while it is running, or be negative");
            return false;
        }
        _takeoverWait = wait;
        return true;
    }

    bool EditorServer::SetSessionStartHook(SessionStartHook hook)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's session start hook can't change while it is running");
            return false;
        }
        _sessionStartHook = std::move(hook);
        return true;
    }

    bool EditorServer::SetSessionEndHook(SessionEndHook hook)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's session end hook can't change while it is running");
            return false;
        }
        _sessionEndHook = std::move(hook);
        return true;
    }

    bool EditorServer::SetAdmissionSummaryInterval(const std::chrono::milliseconds interval)
    {
        if (_running || interval <= std::chrono::milliseconds::zero())
        {
            ServerLog::Warn("The editor server's admission summary interval can't change while it is running, or be zero or "
                         "negative");
            return false;
        }
        _admissionSummaryInterval = interval;
        return true;
    }

    bool EditorServer::SetPreHandoffHook(PreHandoffHook hook)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's pre-hand-off hook can't change while it is running");
            return false;
        }
        _preHandoffHook = std::move(hook);
        return true;
    }

    bool EditorServer::SetPreAuthLogCoalescing(const LogCoalescerOptions options)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's pre-auth log coalescing can't change while it is running");
            return false;
        }
        // Clamped as the coalescer clamps them, so the getter says what a run uses
        _preAuthLogOptions = LogCoalescer(options).Options();
        return true;
    }

    uint64_t EditorServer::PreAuthLogLinesSuppressed() const
    {
        return _running && _preAuthLog.has_value() ? _preAuthLog->TotalSuppressed() : 0;
    }

    bool EditorServer::SetStopHook(StopHook hook)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's stop hook can't change while it is running");
            return false;
        }
        _stopHook = std::move(hook);
        return true;
    }

    bool EditorServer::AdmitPreAuthLine(const std::string_view kind)
    {
        // _preAuthLog is made by Start before any thread and only replaced by the next Start, after every join
        if (!_preAuthLog.has_value())
        {
            return true;
        }
        LogCoalescer::Decision decision = _preAuthLog->Record(kind);
        if (decision.closed.has_value())
        {
            PostLog(LogCoalescer::Describe(*decision.closed, _preAuthLog->Options().burst), true);
        }
        return decision.write;
    }

    void EditorServer::PostPreAuthLogSummaries(const bool all)
    {
        if (!_preAuthLog.has_value())
        {
            return;
        }
        const std::vector<LogCoalescer::Summary> summaries = all ? _preAuthLog->TakeAll() : _preAuthLog->TakeClosed();
        for (const LogCoalescer::Summary &summary : summaries)
        {
            PostLog(LogCoalescer::Describe(summary, _preAuthLog->Options().burst), true);
        }
    }

    size_t EditorServer::PreAuthSlotsInUse() const
    {
        // _slots is made by Start and never replaced while the server runs; before that there is nothing in use
        return _running && _slots.has_value() ? _slots->InUse() : 0;
    }

    uint64_t EditorServer::PreAuthAdmittedConnections() const
    {
        return _running && _slots.has_value() ? _slots->TotalCounters().admitted : 0;
    }

    std::chrono::steady_clock::time_point EditorServer::ConnectionNow() const
    {
        return _connectionClock ? _connectionClock() : std::chrono::steady_clock::now();
    }

    void EditorServer::CountUnfinishedHello(const PeerAddress &peer)
    {
        if (!_rateLimiter.has_value())
        {
            return;
        }
        try
        {
            LogRateLimitOutcome(_rateLimiter->RecordUnfinishedHello(peer), {}, peer);
        }
        catch (...)
        {
            // A table that can't grow is not worth ending the connection loop for
        }
    }

    std::expected<void, std::string> EditorServer::EnableTls(const std::filesystem::path &directory)
    {
        if (_running)
        {
            return std::unexpected("The editor server's TLS setting can't change while it is running");
        }
        auto loaded = EditorTlsServer::Load(directory);
        if (!loaded)
        {
            return std::unexpected(loaded.error());
        }
        _tlsServer = std::move(*loaded);
        return {};
    }

    std::string EditorServer::TlsFingerprint() const
    {
        return _tlsServer ? _tlsServer->Fingerprint() : std::string{};
    }

    bool EditorServer::SetStopOnDisconnect(const bool stop)
    {
        if (_running)
        {
            ServerLog::Warn("Whether the editor server stops on disconnect can't change while it is running");
            return false;
        }
        _stopOnDisconnect = stop;
        return true;
    }

    std::string EditorServer::SanitizeForLog(std::string_view text, size_t maxBytes)
    {
        bool truncated = false;
        if (text.size() > maxBytes)
        {
            // Back up over UTF-8 continuation bytes (10xxxxxx), so the cut never splits a character
            size_t cut = maxBytes;
            while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
                --cut;
            text = text.substr(0, cut);
            truncated = true;
        }

        std::string result;
        result.reserve(text.size() + 3);
        for (const char c : text)
        {
            const auto byte = static_cast<unsigned char>(c);
            result += byte < 0x20 || byte == 0x7F ? '?' : c;
        }
        if (truncated)
            result += "...";
        return result;
    }

    std::string_view EditorServer::EngineVersion()
    {
        // The engine's own (CMake's project version), the one project files record
        return N2Engine::EngineVersion();
    }

    std::vector<std::string> EditorServer::Capabilities()
    {
        std::vector<std::string> capabilities{"editorExtensions","editorTooling","luaSyntax","assetPreviews","entityClipboard","prefabAssets","physicsBackends","networkPanel","prefabFields",
                "prefabStage","prefabStageContext","engineStats","buildTargets","buildSettings","shaders","prefabNesting",
                "prefabOverridesApply","shaderState","buildIcon","plugins","remoteBuild","buildArtifacts","buildFiles","buildServe",
                "portForward","luaFieldAnnotations","pluginStore"};
        if (IsPlayStreamAvailable())
        {
            capabilities.emplace_back("remotePlay");
        }
        return capabilities;
    }

    bool EditorServer::EnableEditorExtensions(std::filesystem::path projectRoot)
    {
        if (_running || _playMode)
        {
            ServerLog::Warn("The editor server's editor extensions can't be enabled while it is running or playing");
            return false;
        }
        _extensions = std::make_unique<ExtensionHost>(std::move(projectRoot));
        // Loaded here, before any client: the extensions are read at host start and on ReloadEditorExtensions only
        _extensions->Load();
        _extensions->SetChangedCallback([this](const uint32_t uiRevision)
        {
            _events.Push("extensionsChanged", nlohmann::json{{"uiRevision", uiRevision}});
        });
        return true;
    }

    int EditorServer::ShutdownEditorExtensions(const std::chrono::milliseconds maxWait)
    {
        return _extensions ? _extensions->Shutdown(maxWait) : 0;
    }

    bool EditorServer::TokensMatch(std::string_view accessToken, std::string_view token)
    {
        // Every byte of the access token is compared whatever the token holds; only the length is learnt early
        unsigned int difference = accessToken.size() == token.size() ? 0u : 1u;
        for (size_t i = 0; i < accessToken.size(); ++i)
        {
            const unsigned char given = i < token.size() ? static_cast<unsigned char>(token[i]) : 0;
            difference |= static_cast<unsigned char>(accessToken[i]) ^ given;
        }
        return difference == 0;
    }

    bool EditorServer::IsAllowedBeforeHello(uint8_t commandType)
    {
        return static_cast<CommandType>(commandType) == CommandType::Hello;
    }

    void EditorServer::LogAdmissionSummary(const bool force)
    {
        const auto now = std::chrono::steady_clock::now();
        if (!force && now - _lastAdmissionSummary < _admissionSummaryInterval)
        {
            return;
        }
        _lastAdmissionSummary = now;
        if (!_slots.has_value())
        {
            return;
        }
        const PreAuthSlots::Counters slotCounts = _slots->TakeCounters();
        uint64_t overRate = 0;
        if (_handshakeBucket.has_value())
        {
            const TokenBucket::Counters total = _handshakeBucket->TotalCounters();
            overRate = (total.refusedGlobal - _bucketReported.refusedGlobal) +
                       (total.refusedAddress - _bucketReported.refusedAddress);
            _bucketReported = total;
        }
        const uint64_t refused = slotCounts.refusedFull + slotCounts.refusedPerAddress + overRate;
        if (refused == 0)
        {
            return;
        }
        // One line for all of them: a refused connection writes nothing of its own (a flood would otherwise fill the
        // main thread's log queue, which has no bound)
        PostLog(std::format("Pre-auth limits: closed {} connection(s) at accept without a word since the last report: {} "
                            "with every slot taken, {} past an address's share of the slots, {} over the handshake rate",
                            refused, slotCounts.refusedFull, slotCounts.refusedPerAddress, overRate),
                true);
    }

    void EditorServer::ServerLoop(int listenSocket)
    {
        // The acceptor. It never blocks on a client: it takes the connection off the listener, decides in microseconds
        // whether it may have a slot, and hands it to a pre-auth worker. A connection refused here is closed at once and
        // writes no log line of its own ("Waiting" is written once, and again when a session ends).
        PostLog("Waiting for editor connection...");
        while (_running)
        {
            int clientSocket = NoSocket;
            {
                // A Connection around the listener only to wait on it (the same slices and stop check as any wait, and the
                // tokens file service every slice: this thread is the one that reloads it); it is never closed here. The
                // wait ends after a second on the real clock, so the summary line below is written on time when quiet.
                Connection listener(listenSocket, MakeConnectionEnv(EnvKind::Listener));
                const auto sliceEnd = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                if (listener.WaitUntilReady(false, sliceEnd))
                {
                    clientSocket = static_cast<int>(accept(listenSocket, nullptr, nullptr));
                    if (clientSocket == NoSocket && _running)
                    {
                        PostLog("Accept failed: " + std::to_string(SOCKET_ERROR_CODE), true);
                        std::this_thread::sleep_for(std::chrono::milliseconds(100)); // don't spin on a broken listener
                    }
                }
                else if (_running && std::chrono::steady_clock::now() < sliceEnd)
                {
                    // The wait failed before its time was up: the listener is broken
                    PostLog("Waiting for a connection failed: " + std::to_string(SOCKET_ERROR_CODE), true);
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
            }
            LogAdmissionSummary(false);
            PostPreAuthLogSummaries(false);
            if (clientSocket == NoSocket)
            {
                continue;
            }

            // Nothing may escape this thread (that would terminate the host): a connection that can't be admitted (say, no
            // memory for its job) is dropped, closed by its job, and the loop accepts the next
            try
            {
                AdmitAcceptedSocket(clientSocket);
            }
            catch (...)
            {
                PostLog("Dropping an editor connection after an unexpected error at accept", true);
            }
        }
        LogAdmissionSummary(true);
        PostPreAuthLogSummaries(true);
    }

    void EditorServer::AdmitAcceptedSocket(const int clientSocket)
    {
        // The connection is somebody's to close from here on: whichever way this iteration ends, the job (and its slot,
        // once it has one) goes out of scope and closes the socket before it frees the slot
        PreAuthJob job;
        job.connection.reset(new Connection(clientSocket, ConnectionEnv{}));
        Connection &connection = *job.connection;

        // Every send and recv on the connection must be able to give way to a deadline: a blocking send() of a large
        // frame to a client that isn't reading would otherwise sit in the kernel for ever, past any deadline
        if (!SetSocketNonBlocking(clientSocket))
        {
            PostLog("Dropping an editor connection: its socket couldn't be made non-blocking (error " +
                        std::to_string(SOCKET_ERROR_CODE) + ")",
                    true);
            return;
        }
        if (_acceptedSocketHook)
        {
            _acceptedSocketHook(clientSocket);
        }

        // Who connected, before anything costly. A peer that is backed off for failed Hellos is closed right here: no
        // TLS handshake, no Hello, nothing read from it. One with failures on record gets the shorter budget.
        try
        {
            connection.peer = _peerAddressProvider ? _peerAddressProvider(clientSocket) : ReadSocketPeer(clientSocket);
        }
        catch (...)
        {
            // An address nobody could read is Unknown, which is a peer like any other
        }
        std::chrono::milliseconds helloBudget = _helloTimeout;
        std::chrono::milliseconds handshakeBudget = _tlsHandshakeTimeout;
        if (_rateLimiter.has_value())
        {
            const RateLimiter::Admission admission = _rateLimiter->AdmitConnection(connection.peer);
            if (!admission.allowed)
            {
                ++_rateLimitedConnections;
                return;
            }
            if (admission.suppressed > 0)
            {
                PostLog(std::format("Rate limit: {} may connect again; {} connection(s) were closed during its backoff",
                                    RateLimitSubject(connection.peer), admission.suppressed));
            }
            if (admission.priorOffender)
            {
                helloBudget = std::min(helloBudget, _rateLimiter->Policy().priorOffenderBudget);
                handshakeBudget = std::min(handshakeBudget, _rateLimiter->Policy().priorOffenderBudget);
            }
        }

        // A pre-auth slot, or the connection is closed at once (no TLS, no line: it is counted for the summary). The
        // slot is taken before the handshake token, so a refusal for lack of a slot spends none of the rate budget.
        job.slot = _slots->TryAcquire(connection.peer);
        if (!job.slot)
        {
            ++_preAuthRefusedConnections;
            return;
        }
        // The handshake rate: the excess is closed before TLS (the slot goes back with the connection)
        if (_handshakeBucket.has_value() && !_handshakeBucket->TryTake(connection.peer))
        {
            ++_preAuthRefusedConnections;
            return;
        }

        connection.env = MakeConnectionEnv(EnvKind::PreAuth, connection.peer.ToString());
        job.helloBudget = helloBudget;
        job.handshakeBudget = handshakeBudget;
        // The tokens file is looked at before the connection's Hello is checked, so a token revoked since the last
        // connection can't be used (this thread is the one that reloads)
        ReloadTokens(false);

        // At most one job per slot, so the queue holds at most as many as there are workers
        {
            const std::lock_guard lock(_jobMutex);
            _jobs.push_back(std::move(job));
        }
        _jobCv.notify_one();
    }

    void EditorServer::PreAuthWorkerLoop()
    {
        while (_running)
        {
            PreAuthJob job;
            {
                std::unique_lock lock(_jobMutex);
                _jobCv.wait_for(lock, Connection::PollInterval, [this] { return !_jobs.empty() || !_running; });
                // Stopping: what is still queued is closed by Stop, after the joins
                if (!_running)
                {
                    break;
                }
                if (_jobs.empty())
                {
                    continue;
                }
                job = std::move(_jobs.front());
                _jobs.pop_front();
            }
            try
            {
                ServePreAuth(job);
            }
            catch (...)
            {
                // e.g. bad_alloc; nothing may escape this thread (that would terminate the host)
                PostLog("Dropping an editor connection after an unexpected error before its Hello", true);
            }
            // The job goes out of scope here: its connection is closed (unless it was handed on), then its slot is freed
        }
    }

    void EditorServer::ServePreAuth(PreAuthJob &job)
    {
        Connection &connection = *job.connection;
        const std::string peerText = connection.peer.ToString();

        // With TLS the connection is secured first, inside its own handshake deadline (which counts from here: an
        // unoptimised build's handshake can take longer than the Hello budget). One that can't be is closed without
        // ever counting as a client or a session.
        const auto acceptedAt = ConnectionNow();
        connection.acceptedAt = acceptedAt;
        bool secured = false;
        try
        {
            secured = BeginTls(connection, acceptedAt + job.handshakeBudget, job.handshakeBudget);
        }
        catch (...)
        {
            PostLog("Dropping an editor connection after an unexpected error in its TLS handshake", true);
        }
        if (!secured)
        {
            // A handshake that failed or stalled is a connection that never got to Hello: a failure for its address
            // (a stopping server's own abort is not the peer's doing). Counted before the socket is closed.
            if (_running)
            {
                CountUnfinishedHello(connection.peer);
            }
            return;
        }
        // The Hello budget (and, without a token, the session) starts once the connection is ready for it: at accept
        // without TLS, at the end of the handshake with it
        connection.connectedAt = connection.tls ? ConnectionNow() : acceptedAt;
        connection.helloBudget = job.helloBudget;

        std::optional<std::vector<uint8_t>> hello;
        // Without a token there is no Hello: the client is an admin with no name (what its session's identity will be)
        SessionIdentity candidate{std::string{}, TokenRole::Admin};
        bool errorCodes = false;
        if (RequiresAccessToken())
        {
            VerifiedHello verified;
            if (!ReadAndVerifyHello(connection, peerText, verified))
            {
                return;
            }
            candidate = verified.identity;
            errorCodes = verified.errorCodes;
            hello = std::move(verified.payload);
        }
        (void)OfferToSession(job, std::move(hello), candidate, errorCodes);
    }

    bool EditorServer::ReadAndVerifyHello(Connection &connection, const std::string_view peerText,
                                          VerifiedHello &verified)
    {
        // The pre-Hello part of the request loop (HandleClient), for the one frame a connection may send before it has a
        // session: the same budget, payload cap, refusals, failure accounting and log lines. Everything that fails is
        // counted for the peer's address (a connection that ends without a good Hello held a worker for its budget) before
        // the socket is closed, which the caller does by dropping the job.
        const auto deadline = connection.connectedAt + connection.helloBudget;
        const std::string peerSuffix = " peer=" + std::string(peerText);
        // Every line here is about a connection that never authenticated, so each goes through the coalescer: the first
        // few of a kind in a window are written as before, the rest only counted (a loop of connect + garbage must not
        // write a line per connection into the main thread's queue, which has no bound)
        const auto closeUnauthorized = [&](const std::string &reason)
        {
            PostLog("Closing an editor connection that hasn't sent a successful Hello: " + reason + peerSuffix, true);
        };
        const auto logIfDeadlinePassed = [&]
        {
            if (_running && ConnectionNow() >= deadline && AdmitPreAuthLine(PreAuthHelloTimedOut))
            {
                closeUnauthorized(std::format("no Hello within {} ms", connection.helloBudget.count()));
            }
        };
        const auto countUnfinished = [&]
        {
            if (_running)
            {
                CountUnfinishedHello(connection.peer);
            }
        };

        uint8_t cmdType;
        uint32_t payloadLength;
        if (!connection.Receive(&cmdType, 1, deadline) || !connection.Receive(&payloadLength, sizeof(payloadLength), deadline))
        {
            logIfDeadlinePassed();
            countUnfinished();
            return false;
        }
        // The length is client-supplied, so check it before allocating. The oversized payload is still in the stream, so
        // the connection can't be resynchronized and is closed.
        if (payloadLength > MaxPayloadBytesBeforeHello)
        {
            const std::string message = std::format("Payload of {} bytes exceeds the {} byte limit before Hello",
                                                    payloadLength, MaxPayloadBytesBeforeHello);
            BufferWriter response;
            WriteError(response, message);
            connection.Send(response.Data().data(), response.Size());
            if (AdmitPreAuthLine(PreAuthOversized))
            {
                PostLog(message, true);
            }
            countUnfinished();
            return false;
        }
        std::vector<uint8_t> payload(payloadLength);
        if (payloadLength > 0 && !connection.Receive(payload.data(), payloadLength, deadline))
        {
            logIfDeadlinePassed();
            countUnfinished();
            return false;
        }
        // Nothing but Hello (Shutdown included) is answered before a successful Hello
        if (!IsAllowedBeforeHello(cmdType))
        {
            BufferWriter response;
            WriteError(response, HelloRequiredError);
            connection.Send(response.Data().data(), response.Size());
            if (AdmitPreAuthLine(PreAuthNotHello))
            {
                closeUnauthorized(std::format("it sent command 0x{:X}", cmdType));
            }
            countUnfinished();
            return false;
        }

        // The user the Hello names is read here, and the token is checked BEFORE the user's backoff applies: a correct
        // token always gets in (so an attacker who guesses a user's name cannot lock that user out), while a wrong one is
        // still refused, counted and backs off further.
        const bool rateLimited = _rateLimiter.has_value();
        std::optional<std::string> helloUser;
        if (rateLimited && HasTokensFile())
        {
            helloUser = UserNamedByHello(payload);
            if (helloUser.has_value() && _rateLimiter->IsUserBackedOff(*helloUser) && !HelloTokenIsValid(payload))
            {
                LogRateLimitOutcome(_rateLimiter->RecordFailure(connection.peer, std::string_view(*helloUser)), *helloUser,
                                    connection.peer);
                BufferWriter response;
                WriteError(response, RateLimitedError);
                connection.Send(response.Data().data(), response.Size());
                return false;
            }
        }

        // The token and the protocol's major version, on this thread: HandleHello checks the same payload again on the
        // main thread when the session replays it
        std::optional<HelloCmd> cmd;
        std::string failure;
        try
        {
            BufferReader reader(payload);
            cmd.emplace(HelloCmd::Deserialize(reader));
        }
        catch (const std::exception &e)
        {
            failure = e.what();
        }
        catch (...)
        {
            failure = "unknown exception";
        }
        if (!cmd.has_value())
        {
            // A Hello that wouldn't even parse: it held a worker and proved nothing, so it counts like an unfinished one,
            // before its answer is sent (the answer is the one a failing command gets). Its line is written (and waited
            // for) only when the coalescer lets it through; a flood of them neither writes nor waits.
            const bool logged = AdmitPreAuthLine(PreAuthUnparsable);
            if (logged)
            {
                PostLogAndWait(std::format("Command 0x{:X} failed: {}", cmdType, failure), true);
            }
            countUnfinished();
            // The parser's text is in the log line above; the peer has not proved who it is
            BufferWriter response;
            WriteError(response, "Command failed: the Hello could not be read");
            connection.Send(response.Data().data(), response.Size());
            if (logged)
            {
                closeUnauthorized("its Hello was refused");
            }
            return false;
        }

        HelloEvaluation evaluation = EvaluateHello(*cmd, peerSuffix);
        if (evaluation.result == HelloEvaluation::Result::Accepted)
        {
            verified.payload = std::move(payload);
            verified.identity = SessionIdentity{evaluation.identity.user, evaluation.identity.role, evaluation.identity.yield};
            verified.errorCodes = cmd->errorCodes;
            return true;
        }
        // The warning precedes the refusal (waited for, bounded) when the coalescer lets it through, as before; past the
        // kind's burst the refusal goes out at once and the line is only counted
        const bool logged = AdmitPreAuthLine(evaluation.result == HelloEvaluation::Result::TokenRefused
                                                 ? PreAuthTokenRefused
                                                 : PreAuthVersionRefused);
        if (logged)
        {
            PostLogAndWait(evaluation.warning, true);
        }
        // The outcome is counted before the answer is sent, so a client that sees the refusal and connects again meets
        // the backoff it earned. A good token and an old client (the version) is not a failure of the address.
        if (rateLimited && evaluation.result == HelloEvaluation::Result::TokenRefused)
        {
            const std::optional<std::string_view> named =
                helloUser.has_value() ? std::optional<std::string_view>(*helloUser) : std::nullopt;
            LogRateLimitOutcome(_rateLimiter->RecordFailure(connection.peer, named), helloUser.value_or(std::string{}),
                                connection.peer);
        }
        connection.Send(evaluation.refusal.data(), evaluation.refusal.size());
        if (logged)
        {
            closeUnauthorized("its Hello was refused");
        }
        return false;
    }

    std::string EditorServer::BusyMessage(const std::optional<TokenRole> holder)
    {
        if (!holder.has_value())
        {
            return BusyError;
        }
        return std::format("The host is serving another session (a {} session); try again later", TokenRoleName(*holder));
    }

    void EditorServer::EndActiveSessionLocked(ConnectionPtr &dropped)
    {
        if (_handoff.has_value())
        {
            // Handed over but not taken by the session thread yet: it never ran, so there is nothing to clean up. The
            // connection is closed by the caller, after it has let go of the lock.
            _arbiter->End(_handoff->sessionId);
            dropped = std::move(_handoff->connection);
            _handoff.reset();
        }
        else if (_sessionRunning)
        {
            // The session thread leaves at its next wait (at most one poll interval), or when the command it has in flight
            // on the main thread finishes, and then runs the cleanup that every end of a session runs. The request is set
            // under the lock that clears _sessionRunning, and the thread clears it when it takes the next hand-off, so it
            // can neither be lost nor end a later session.
            _sessionReplaced.store(true);
            _closeConnection.store(true);
        }
    }

    void EditorServer::NoteSessionIdentity(const Connection &connection)
    {
        if (connection.sessionId == 0 || !_arbiter.has_value())
        {
            return;
        }
        const ConnectionIdentity identity = CurrentIdentity();
        _arbiter->UpdateIdentity(connection.sessionId, SessionIdentity{identity.user, identity.role, identity.yield});
    }

    bool EditorServer::OfferToSession(PreAuthJob &job, std::optional<std::vector<uint8_t>> hello,
                                      const SessionIdentity &candidate, const bool errorCodes)
    {
        if (_preHandoffHook)
        {
            _preHandoffHook();
        }
        Connection &connection = *job.connection;
        const std::string peerText = connection.peer.ToString();
        const bool noTokenHost = _arbiter->NoTokenHost();
        const auto busyUntil = std::chrono::steady_clock::now() + _busyGrace;
        const auto userText = [](const SessionIdentity &who) { return who.user.empty() ? std::string("-") : who.user; };

        enum class Outcome : uint8_t
        {
            Stopping,
            HungUp,
            Busy,
            TimedOut,
            Superseded,
        };
        Outcome outcome = Outcome::Stopping;
        // Whom the Busy answer says holds the host
        std::optional<SessionIdentity> holder;
        // The claim this offer holds (0: none): it is the one candidate told to wait for the active session to end
        uint64_t myClaim = 0;
        std::chrono::steady_clock::time_point claimUntil{};
        // A connection taken out of the hand-off slot is closed here, after the lock is let go (declared before the lock)
        ConnectionPtr dropped;

        std::unique_lock lock(_sessionMutex);
        while (_running)
        {
            if (myClaim != 0 && _claimId != myClaim)
            {
                // A newer candidate that outranks this one (or is the same user) has claimed the host since
                outcome = Outcome::Superseded;
                break;
            }
            // Free means no session running and nobody's connection in the slot: the session thread takes the slot and
            // sets _sessionRunning under this same mutex, and ends a session and tells the arbiter under it too, so there
            // is no moment with neither
            const bool free = !_sessionRunning && !_handoff.has_value();
            const std::optional<SessionIdentity> active = _arbiter->Active();
            if (myClaim != 0 || (!active.has_value() && _claimId == 0))
            {
                if (free)
                {
                    const SessionArbiter::BeginResult begun = _arbiter->Begin(candidate);
                    if (begun.sessionId != 0)
                    {
                        _handoff.emplace(HandOff{std::move(job.connection), std::move(hello), begun.sessionId});
                        if (myClaim != 0)
                        {
                            _claimId = 0;
                        }
                        lock.unlock();
                        ++_sessionHandoffs;
                        // The connection is no longer pre-auth: its slot goes back (the job's connection is empty now)
                        job.slot.Release();
                        _sessionCv.notify_all();
                        return true;
                    }
                }
                else if (myClaim != 0 && std::chrono::steady_clock::now() >= claimUntil)
                {
                    // The old session did not end in time (a stuck write, a command that does not finish): it has been
                    // asked to end and still will, but this candidate does not wait for it any longer
                    outcome = Outcome::TimedOut;
                    holder = active;
                    break;
                }
            }
            else
            {
                // Somebody is active, or has claimed the host and not got it yet: the candidate is judged against whoever
                // would hold the host next
                const std::optional<SessionIdentity> effective =
                    _claimId != 0 ? std::optional<SessionIdentity>(_claim) : active;
                const ArbiterVerdict verdict = SessionArbiter::Decide(effective, candidate, noTokenHost);
                if ((verdict.decision == ArbiterDecision::Takeover || verdict.decision == ArbiterDecision::Preempt) &&
                    _takeoverWait > std::chrono::milliseconds::zero())
                {
                    if (connection.PeerHasHungUp())
                    {
                        // Gone already (a port probe): it must not end the active session
                        outcome = Outcome::HungUp;
                        break;
                    }
                    myClaim = ++_claimCounter;
                    if (_claimCounter == 0)
                    {
                        myClaim = ++_claimCounter;
                    }
                    _claimId = myClaim;
                    _claim = candidate;
                    claimUntil = std::chrono::steady_clock::now() + _takeoverWait;
                    if (verdict.decision == ArbiterDecision::Takeover)
                    {
                        ++_sessionTakeovers;
                        PostLog(noTokenHost
                                    ? std::format("Session takeover: the newest connection takes over (the host has no "
                                                  "access token) peer={}",
                                                  peerText)
                                    : std::format("Session takeover: the session of user={} role={} is closed for a newer "
                                                  "connection of the same user peer={}",
                                                  userText(*effective), TokenRoleName(effective->role), peerText));
                    }
                    else if (effective->yield)
                    {
                        ++_sessionPreemptions;
                        PostLog(std::format("Session preemption: the yielding session of user={} role={} is closed for a "
                                            "client that does not yield (user={} role={}) peer={}",
                                            userText(*effective), TokenRoleName(effective->role), userText(candidate),
                                            TokenRoleName(candidate.role), peerText));
                    }
                    else
                    {
                        ++_sessionPreemptions;
                        PostLog(std::format("Session preemption: the session of user={} role={} is closed for a client "
                                            "with a higher role (user={} role={}) peer={}",
                                            userText(*effective), TokenRoleName(effective->role), userText(candidate),
                                            TokenRoleName(candidate.role), peerText));
                    }
                    EndActiveSessionLocked(dropped);
                    continue; // look again at once: the session may already be gone
                }
                // Busy: it waits for the session to end by itself (a session whose client just went away is still ending
                // for a moment) and is turned away when the grace is over
                holder = effective;
                if (std::chrono::steady_clock::now() >= busyUntil)
                {
                    outcome = Outcome::Busy;
                    break;
                }
            }
            _sessionCv.wait_for(lock, Connection::PollInterval);
            if (connection.PeerHasHungUp())
            {
                outcome = Outcome::HungUp;
                break;
            }
        }
        if (myClaim != 0 && _claimId == myClaim)
        {
            _claimId = 0;
            // Nobody was handed the host: the session that was closed for this claim is not "replaced", so a host that
            // stops on disconnect still stops when it ends
            _sessionReplaced.store(false);
        }
        lock.unlock();

        if (outcome == Outcome::Stopping)
        {
            return false; // stopping: the job closes the connection
        }
        if (outcome == Outcome::HungUp)
        {
            // Nothing is left to serve: the slot goes back with the connection, instead of being held until the session
            // it was waiting for ends
            PostLog("A client waiting for the session hung up; its connection is closed peer=" + peerText);
            return false;
        }

        ++_busyRefusals;
        const std::string text =
            BusyMessage(holder.has_value() && outcome != Outcome::Superseded ? std::optional<TokenRole>(holder->role)
                                                                             : std::nullopt);
        BufferWriter response;
        if (errorCodes)
        {
            WriteErrorCoded(response, text, ErrorCodeBusy);
        }
        else
        {
            WriteError(response, text);
        }
        connection.Send(response.Data().data(), response.Size());
        const char *why = outcome == Outcome::Busy       ? "its role does not outrank the session's"
                          : outcome == Outcome::TimedOut ? "the session it was to take over did not end in time"
                                                         : "a newer client took the host first";
        PostLog(std::format("Turned away an authenticated client: the host is serving another session ({}) peer={}", why,
                            peerText));
        return false;
    }

    void EditorServer::SessionLoop()
    {
        while (_running)
        {
            std::optional<HandOff> work;
            {
                std::unique_lock lock(_sessionMutex);
                _sessionCv.wait_for(lock, Connection::PollInterval, [this] { return _handoff.has_value() || !_running; });
                // Stopping: a connection still in the slot is closed by Stop, after the joins
                if (!_running)
                {
                    break;
                }
                if (!_handoff.has_value())
                {
                    continue;
                }
                work.emplace(std::move(*_handoff));
                _handoff.reset();
                // A close request left over from the last session (made after it had stopped looking) must not end this
                // one; one made from now on (the lock is held until _sessionRunning is set) is meant for it
                _closeConnection.store(false);
                _sessionReplaced.store(false);
                _sessionRunning = true;
                work->connection->sessionId = work->sessionId;
            }
            try
            {
                RunSession(*work);
            }
            catch (...)
            {
                // e.g. bad_alloc; nothing may escape this thread (that would terminate the host)
                PostLog("Dropping the editor connection after an unexpected error", true);
            }
            const uint64_t endedSession = work->sessionId;
            work.reset(); // closes the connection if RunSession didn't
            {
                // The arbiter and the flag change together: an offer that sees the host free sees nobody active
                const std::lock_guard lock(_sessionMutex);
                _arbiter->End(endedSession);
                _sessionRunning = false;
            }
            _sessionCv.notify_all();
        }
    }

    void EditorServer::RunSession(HandOff &handOff)
    {
        Connection &connection = *handOff.connection;
        const std::string peerText = connection.peer.ToString();

        // From here the connection is the session's: a reload that takes its rights away closes it, and its writes have
        // the full budget
        connection.env = MakeConnectionEnv(EnvKind::Session, peerText);
        if (!RequiresAccessToken())
        {
            // Without a token the session (and its idle and age deadlines) starts when it gets the session thread; with
            // one, at its first good Hello
            connection.connectedAt = ConnectionNow();
        }

        // Half-open connections (a client whose machine lost power, a NAT that dropped the mapping) are noticed by the
        // kernel, whatever the idle timeout is; the idle timeout and a takeover are the other ways out
        if (!Connection::EnableKeepAlive(connection.socket, Connection::KeepAliveIdle, Connection::KeepAliveInterval,
                                         Connection::KeepAliveCount))
        {
            PostLog("Couldn't set TCP keepalive on the session's socket: a half-open connection is noticed only by the "
                    "idle timeout peer=" + peerText,
                    true);
        }
        if (_sessionStartHook)
        {
            _sessionStartHook(connection.socket);
        }

        // A new session has no identity (its Hello gives it one)
        BeginSessionState();
        SetPeerText(peerText);
        // Only a loopback peer can be local (IsLocalClient); one whose address is unknown is not loopback
        _sessionRemote.store(!connection.peer.IsLoopback());
        PostLog("Editor connected peer=" + peerText);
        _clientConnected = true;
        bool sessionOpened = false;
        _activeConnection.store(&connection);
        try
        {
            HandleClient(connection, sessionOpened, std::move(handOff.hello));
        }
        catch (...)
        {
            // e.g. bad_alloc; nothing may escape this thread (that would terminate the host)
            PostLog("Dropping the editor connection after an unexpected error", true);
        }
        _activeConnection.store(nullptr);
        if (_sessionEndHook)
        {
            _sessionEndHook();
        }

        handOff.connection.reset(); // its TLS session first, then the socket
        _clientConnected = false;
        EndSessionState();
        PostLog("Editor disconnected peer=" + peerText);
        SetPeerText({});
        _sessionRemote.store(false);
        // A group it left open becomes a step (queued: the history is main-thread state). Enqueued before the session is
        // marked ended, so the next session's Hello (replayed through the same queue) runs after it.
        (void)_commands.Enqueue([this]
        {
            // A prefab stage is the client's: it is closed without saving, and the parked scene comes back (so the
            // autosave below is the scene's)
            DiscardPrefabStage("the client disconnected");
            CloseEditGroups();
            // A play host's keys the client held go up with it (a key held when it crashed would stay down)
            _keys.ReleaseAll();
            // A client that went away may have crashed: the last edits are written, however recent the autosave
            FlushAutosave(true);
            return CommandQueue::Response{};
        });

        // A Shutdown (or Stop) has already cleared _running; this is the client going away on its own. A session that was
        // closed for a takeover or a preemption did not go away: its successor is waiting for the host.
        if (_stopOnDisconnect && sessionOpened && _running && !_sessionReplaced.load())
        {
            PostLog("Stopping the editor server: the client's session ended, and it stops on disconnect");
            _running = false;
        }
        else if (_running)
        {
            PostLog("Waiting for editor connection...");
        }
    }

    ConnectionEnv EditorServer::MakeConnectionEnv(const EnvKind kind, std::string peerText)
    {
        ConnectionEnv env;
        env.running = &_running;
        // Only the session is ever asked to close by a tokens reload; the listener's and the workers' flag stays clear
        env.closeRequested = kind == EnvKind::Session ? &_closeConnection : &_neverClose;
        if (kind == EnvKind::Listener)
        {
            // The real steady clock (the listener has no deadline of the connection clock's), and the tokens file is
            // serviced every slice: the only thread that does
            env.beforeWait = [this] { ServiceTokens(); };
        }
        else
        {
            env.now = [this] { return ConnectionNow(); };
        }
        // A worker only ever writes one small Error: a client that doesn't read it must not hold the worker for the
        // session's write budget
        env.writeTimeout = kind == EnvKind::PreAuth ? std::min(_writeTimeout, _helloTimeout) : _writeTimeout;
        env.writeStalled = [this, kind, timeout = env.writeTimeout, peerText = std::move(peerText)]
        {
            // A pre-auth connection's stalled write is a pre-auth failure like the others (coalesced); the session's is not
            if (kind == EnvKind::PreAuth && !AdmitPreAuthLine(PreAuthWriteStalled))
            {
                return;
            }
            PostLog(std::format("Closing an editor connection: no write progress for {} ms (the write timeout), the "
                                "client isn't reading{}",
                                timeout.count(), peerText.empty() ? std::string{} : " peer=" + peerText),
                    true);
        };
        return env;
    }

    bool EditorServer::BeginTls(Connection &connection, const std::chrono::steady_clock::time_point deadline,
                                const std::chrono::milliseconds budget)
    {
        if (!_tlsServer)
        {
            return true;
        }
        connection.tls = _tlsServer->NewSession(connection.socket);
        if (!connection.tls)
        {
            // Here and below: lines about a connection that never authenticated go through the coalescer
            if (AdmitPreAuthLine(PreAuthTlsStartFailed))
            {
                PostLog("Closing an editor connection: its TLS session couldn't be started peer=" +
                            connection.peer.ToString(),
                        true);
            }
            return false;
        }

        // Non-blocking steps, waiting on the socket between them (as every read and write here does), so a client that
        // stalls costs this thread no more than the deadline and Stop() is still noticed
        for (;;)
        {
            const TlsStep step = connection.tls->Handshake();
            if (step == TlsStep::Done)
            {
                return true;
            }
            if (step == TlsStep::Failed)
            {
                if (AdmitPreAuthLine(PreAuthTlsFailed))
                {
                    PostLog("Closing an editor connection: its TLS handshake failed: " + connection.tls->LastError() +
                                " peer=" + connection.peer.ToString(),
                            true);
                }
                return false;
            }
            if (!connection.WaitUntilReady(step == TlsStep::WantWrite, deadline))
            {
                if (_running && AdmitPreAuthLine(PreAuthTlsTimedOut))
                {
                    PostLog(std::format("Closing an editor connection: its TLS handshake didn't finish within {} ms peer={}",
                                        budget.count(), connection.peer.ToString()),
                            true);
                }
                return false;
            }
        }
    }

    void EditorServer::HandleClient(Connection &connection, bool &sessionOpened,
                                    std::optional<std::vector<uint8_t>> helloReplay)
    {
        const auto connectedAt = connection.connectedAt;
        const auto helloBudget = connection.helloBudget;
        // This connection's session: whether its last Hello succeeded. A new connection starts without one, so a
        // client that reconnects must send Hello again.
        bool helloAccepted = false;
        // A new connection hasn't asked for ErrorCoded: its Hello does (HandleHello)
        _clientErrorCodes = false;
        // With an access token, a connection that hasn't succeeded a Hello must not hold the session thread:
        // it has until this deadline to do so, and is closed after a refused command or a failed Hello
        const bool gated = RequiresAccessToken();
        // Without a token every connection is a session (for SetStopOnDisconnect); with one, from its first good Hello
        sessionOpened = !gated;
        const auto helloDeadline = connectedAt + helloBudget;
        // After that the session has the idle and maximum-age deadlines (0 is off for both). The age counts from the
        // session's start: accept without a token, the first good Hello with one (a later Hello doesn't restart it).
        // A connection is idle from when it starts waiting for its next request, so the time a command takes to run
        // and its response to send isn't the client's.
        auto sessionStart = connectedAt;
        auto idleSince = connectedAt;
        // Whether a Hello was run on this connection: a wrong token was counted when it was refused, and a refusal for
        // anything else (the protocol version, a user in backoff) is not a failure of the peer's address
        bool helloRun = false;

        enum class Limit : uint8_t
        {
            Hello,
            Idle,
            Session,
        };
        struct WaitLimit
        {
            std::chrono::steady_clock::time_point at;
            Limit which;
        };
        const auto currentLimit = [&]() -> std::optional<WaitLimit>
        {
            if (gated && !helloAccepted)
                return WaitLimit{helloDeadline, Limit::Hello};
            std::optional<WaitLimit> found;
            if (_idleTimeout > std::chrono::milliseconds::zero())
                found = WaitLimit{idleSince + _idleTimeout, Limit::Idle};
            if (_maxSessionAge > std::chrono::milliseconds::zero())
            {
                const auto end = sessionStart + _maxSessionAge;
                if (!found.has_value() || end < found->at)
                    found = WaitLimit{end, Limit::Session};
            }
            return found;
        };
        const auto closeUnauthorized = [this](const std::string &reason)
        {
            PostLog("Closing an editor connection that hasn't sent a successful Hello: " + reason + PeerSuffix(), true);
        };
        // A read that failed at a deadline says which one (once: the connection closes right after); a peer that closed
        // or an error isn't a deadline, whatever the clock says a moment later
        const auto logIfLimitPassed = [&](const std::optional<WaitLimit> &waitedOn)
        {
            if (!waitedOn.has_value() || !_running || ConnectionNow() < waitedOn->at)
                return;
            switch (waitedOn->which)
            {
            case Limit::Hello:
                closeUnauthorized(std::format("no Hello within {} ms", helloBudget.count()));
                break;
            case Limit::Idle:
                PostLog(std::format("Closing an editor connection: no request for {} ms (the idle timeout){}",
                                    _idleTimeout.count(), PeerSuffix()),
                        true);
                break;
            case Limit::Session:
                PostLog(std::format("Closing an editor connection: its session reached the maximum age of {} ms{}",
                                    _maxSessionAge.count(), PeerSuffix()),
                        true);
                break;
            }
        };

        // However this connection ends, one that never got a Hello through (and wasn't counted for a wrong token) is a
        // failed Hello for its address: it held the server for its budget, closed early, sent another command or an
        // oversized frame. Runs on every way out of this function, an exception included.
        class CountAtExit
        {
        public:
            explicit CountAtExit(std::function<void()> action) : _action(std::move(action)) {}
            ~CountAtExit() { _action(); }
            CountAtExit(const CountAtExit &) = delete;
            CountAtExit &operator=(const CountAtExit &) = delete;

        private:
            std::function<void()> _action;
        };
        const CountAtExit countUnfinishedHello(
            [&]
            {
                if (gated && !helloAccepted && !helloRun && _running)
                    CountUnfinishedHello(connection.peer);
            });

        while (_running)
        {
            // A reload of the tokens file took this connection's rights away (CheckIdentityAgainstTokens): it ends here,
            // and in any wait below (Connection::WaitUntilReady)
            if (_closeConnection.load())
                break;

            idleSince = ConnectionNow();
            const std::optional<WaitLimit> waitedOn = currentLimit();
            const std::optional<std::chrono::steady_clock::time_point> deadline =
                waitedOn.has_value() ? std::optional<std::chrono::steady_clock::time_point>(waitedOn->at) : std::nullopt;
            const bool beforeHello = gated && !helloAccepted;

            // The request: the Hello a pre-auth worker already read and verified (once, as the connection's first), else
            // read from the connection
            uint8_t cmdType = 0;
            std::vector<uint8_t> payload;
            if (helloReplay.has_value())
            {
                cmdType = static_cast<uint8_t>(CommandType::Hello);
                payload = std::move(*helloReplay);
                helloReplay.reset();
            }
            else
            {
                // Read command header: [type: 1 byte][length: 4 bytes]
                uint32_t payloadLength;
                if (!connection.Receive(&cmdType, 1, deadline) ||
                    !connection.Receive(&payloadLength, sizeof(payloadLength), deadline))
                {
                    logIfLimitPassed(waitedOn);
                    break;
                }

                // The length is client-supplied, so check it before allocating. The oversized payload is
                // still in the stream, so the connection can't be resynchronized and is closed. Before a Hello on a
                // gated connection, a payload bigger than any Hello needs is refused the same way.
                const uint32_t limit = beforeHello ? MaxPayloadBytesBeforeHello : MaxPayloadBytes;
                if (payloadLength > limit)
                {
                    const std::string message = std::format("Payload of {} bytes exceeds the {} byte limit{}",
                                                            payloadLength, limit, beforeHello ? " before Hello" : "");
                    BufferWriter response;
                    WriteError(response, message);
                    connection.Send(response.Data().data(), response.Size());
                    PostLog(message, true);
                    break;
                }

                // Read payload
                payload.assign(payloadLength, 0);
                if (payloadLength > 0 && !connection.Receive(payload.data(), payloadLength, deadline))
                {
                    logIfLimitPassed(waitedOn);
                    break;
                }
            }

            // With an access token, nothing but Hello runs (or is even queued) until a Hello has succeeded, and
            // anything else ends the connection once its Error is sent
            if (gated && !helloAccepted && !IsAllowedBeforeHello(cmdType))
            {
                BufferWriter response;
                WriteError(response, HelloRequiredError);
                connection.Send(response.Data().data(), response.Size());
                closeUnauthorized(std::format("it sent command 0x{:X}", cmdType));
                break;
            }

            if (static_cast<CommandType>(cmdType) == CommandType::Shutdown)
            {
                // The one command answered here, so ProcessCommand's gates never see it: a read-only host, and a role that
                // may not Shutdown, refuse it the same way and keep serving this connection
                if (_readOnly)
                {
                    const std::vector<uint8_t> denial =
                        BuildDenial(Protocol::ErrorCodeReadOnly, ReadOnlyMessage(cmdType));
                    if (!connection.Send(denial.data(), denial.size()))
                        break;
                    continue;
                }
                if (gated)
                {
                    const ConnectionIdentity identity = CurrentIdentity();
                    if (!RoleAllows(identity.role, cmdType))
                    {
                        PostLog(std::format("audit: denied user={} role={} command={}{}", identity.user,
                                            TokenRoleName(identity.role), CommandName(cmdType), PeerSuffix()),
                                true);
                        const std::vector<uint8_t> denial =
                            BuildDenial(Protocol::ErrorCodeForbidden, RoleDeniedMessage(identity.role, cmdType));
                        if (!connection.Send(denial.data(), denial.size()))
                            break;
                        continue;
                    }
                    PostLog(std::format("audit: user={} role={} command={}{}", identity.user, TokenRoleName(identity.role),
                                        CommandName(cmdType), PeerSuffix()));
                }
                BufferWriter response;
                WriteOk(response);
                connection.Send(response.Data().data(), response.Size());
                // Stop serving, so the host's main loop sees !IsRunning() and exits cleanly
                PostLog("Shutdown requested by editor");
                // The client chose to shut the host down: what it didn't save is what it chose to drop
                (void)_commands.Enqueue([this]
                {
                    PrepareForShutdown();
                    return CommandQueue::Response{};
                });
                _running = false;
                break;
            }

            // A Hello on a host that counts failed ones: who it names is read here, on the network thread. The token is
            // checked BEFORE a user's backoff applies: a correct token always gets in (so an attacker who guesses a
            // user's name cannot lock that user out), while a wrong one is still refused, counted and backs off further.
            const bool isHello = static_cast<CommandType>(cmdType) == CommandType::Hello;
            const bool rateLimited = gated && isHello && _rateLimiter.has_value();
            std::optional<std::string> helloUser;
            if (rateLimited && HasTokensFile())
            {
                helloUser = UserNamedByHello(payload);
                if (helloUser.has_value() && _rateLimiter->IsUserBackedOff(*helloUser) && !HelloTokenIsValid(payload))
                {
                    // Counted like any wrong-token Hello (the user's backoff grows, the address is counted), before
                    // the answer is sent; the answer is the backoff's, as before
                    helloRun = true;
                    LogRateLimitOutcome(_rateLimiter->RecordFailure(connection.peer, std::string_view(*helloUser)),
                                        *helloUser, connection.peer);
                    BufferWriter response;
                    WriteError(response, RateLimitedError);
                    connection.Send(response.Data().data(), response.Size());
                    break;
                }
            }

            if (isHello)
            {
                connection.helloTokenRefused = false;
                connection.helloVersionRefused = false;
            }

            // Everything else touches engine state, so it runs on the main thread (see ProcessCommands)
            std::future<CommandQueue::Response> pending = _commands.Enqueue(
                [this, cmdType, payload = std::move(payload)] { return ExecuteCommand(cmdType, payload); });

            CommandQueue::Response response;
            try
            {
                response = pending.get();
            }
            catch (const std::future_error &)
            {
                break; // the queue was closed: the server is stopping
            }

            // The session follows the connection's last Hello: a refused one (wrong token or version) ends it
            if (isHello)
            {
                helloAccepted = !response.empty() && response[0] == static_cast<uint8_t>(ResponseType::ServerInfo);
                if (helloAccepted && !sessionOpened)
                {
                    sessionStart = ConnectionNow();
                }
                sessionOpened = sessionOpened || helloAccepted;
                // A tokens reload may have slipped in between the Hello's check and the identity it bound: the reload's own
                // check saw no identity yet, so look again now
                if (helloAccepted)
                {
                    CheckIdentityAgainstTokens();
                    // A later Hello can give the connection another user or role: the arbiter judges a candidate against
                    // what the session is now
                    NoteSessionIdentity(connection);
                }
            }
            // The outcome is counted before the answer is sent, so a client that sees the refusal and connects again
            // meets the backoff it earned
            if (rateLimited)
            {
                if (helloAccepted)
                {
                    const ConnectionIdentity identity = CurrentIdentity();
                    _rateLimiter->RecordSuccess(connection.peer, HasTokensFile() && !identity.user.empty()
                                                           ? std::optional<std::string_view>(identity.user)
                                                           : std::nullopt);
                }
                else if (connection.helloTokenRefused)
                {
                    helloRun = true;
                    const std::optional<std::string_view> named =
                        helloUser.has_value() ? std::optional<std::string_view>(*helloUser) : std::nullopt;
                    LogRateLimitOutcome(_rateLimiter->RecordFailure(connection.peer, named), helloUser.value_or(std::string{}),
                                        connection.peer);
                }
                else if (connection.helloVersionRefused)
                {
                    helloRun = true; // a good token, an old client: not a failure of the address
                }
                else
                {
                    // Refused for anything else (a Hello that wouldn't even parse): it held the thread and proved
                    // nothing, so it counts like an unfinished one, before its answer is sent
                    helloRun = true;
                    CountUnfinishedHello(connection.peer);
                }
            }

            if (!connection.Send(response.data(), response.size()))
                break;

            // With an access token, a refused Hello also ends the connection, once its Error is sent
            if (gated && isHello && !helloAccepted)
            {
                closeUnauthorized("its Hello was refused");
                break;
            }
        }
    }

    std::vector<uint8_t> EditorServer::ExecuteCommand(uint8_t commandType, const std::vector<uint8_t> &payload)
    {
        _response.clear();
        // Who this command answers to: a remote client is told generic messages and res://-relative paths (ClientText)
        const bool localClient = IsLocalClient();
        const ClientText::Scope clientScope(localClient, localClient ? std::vector<ClientText::HostRoot>{} : HostRoots());
        // Every script declaration this command reads (a scene of many scripts, say) shares one wall-clock allowance,
        // so the command answers within it however many scripts are slow (ScriptDeclarationCache::CommandBudget)
        const Scripting::ScriptDeclarationCache::CommandBudget evaluationBudget;

        // A play host's frame record (EN5): the time this command takes goes to the game frame it follows
        // (FrameStats::AddToNewestFrame, open until the next frame or a pause), unless it ran frames itself (Step)
        struct CommandTimer
        {
            Diagnostics::FrameStats *stats = nullptr;
            std::optional<uint32_t> frameBefore;
            Diagnostics::FrameStats::Clock::time_point start{};

            ~CommandTimer()
            {
                if (stats != nullptr && stats->NewestFrame() == frameBefore)
                {
                    stats->AddToNewestFrame(
                        Diagnostics::FrameSection::Commands,
                        std::chrono::duration<double, std::milli>(Diagnostics::FrameStats::Clock::now() - start).count());
                }
            }
        } commandTimer;
        if (Diagnostics::FrameStats &frameStats = Application::GetInstance().GetFrameStats(); _playMode && frameStats.IsEnabled())
        {
            commandTimer.stats = &frameStats;
            commandTimer.frameBefore = frameStats.NewestFrame();
            commandTimer.start = Diagnostics::FrameStats::Clock::now();
        }

        bool failed = false;
        std::string failure;
        try
        {
            // No socket: handlers only build the response, which SendResponse records in _response
            ProcessCommand(-1, commandType, payload);
        }
        catch (const std::exception &e)
        {
            failed = true;
            failure = e.what();
        }
        catch (...)
        {
            failed = true;
            failure = "unknown exception";
        }

        // The autosave an edit left due, written once the command is done, so it sees the scene as the command left it
        // (destroyed objects purged) even when the command then threw
        try
        {
            FlushAutosave();
            // A prefab stage that became dirty or clean (an edit, an undo back to what was saved) says so once
            if (_stage != nullptr && (_sceneRevision != _savedRevision) != _stage->reportedDirty)
            {
                PushPrefabStageChanged();
            }
        }
        catch (...)
        {
            // An autosave is never worth failing a command for
        }

        if (failed || _response.empty())
        {
            _response.clear();
            if (!failed)
            {
                failure = "the command produced no response";
            }
            ServerLog::Error(std::format("Command 0x{:X} failed: {}", commandType, failure));

            // What an exception said is the host's (a std::filesystem_error names its paths): a remote client is told
            // that the command failed, and the line above has the rest
            BufferWriter response;
            WriteError(response, "Command failed: " + (failed && !ClientText::IsLocal()
                                                           ? std::string("the host couldn't complete it (see the host's log)")
                                                           : failure));
            return RedactErrorFrame({response.Data().begin(), response.Data().end()});
        }

        return RedactErrorFrame(std::exchange(_response, {}));
    }

    bool EditorServer::IsViewportSizeValid(int32_t width, int32_t height)
    {
        return width > 0 && height > 0 && width <= MaxViewportDimension && height <= MaxViewportDimension;
    }

    std::string EditorServer::RenderTargetError(const int width, const int height)
    {
        return std::format("Couldn't create a {}x{} render target", width, height);
    }

    void EditorServer::ReadFrame(const Renderer::Common::IRenderer &renderer, const int width, const int height,
                                 std::vector<uint8_t> &pixels)
    {
        const size_t rowBytes = width > 0 ? static_cast<size_t>(width) * 4 : 0;
        const size_t rows = height > 0 ? static_cast<size_t>(height) : 0;
        // resize, not assign: every live backend writes the whole frame, so zeroing ~3.7 MB per 1280x720 frame
        // would be wasted. New bytes are zero, so a backend that writes nothing gives black (Vulkan renders and reads
        // back its offscreen target, but until stages A-E of #43 it draws nothing: its frames are the clear colour).
        pixels.resize(rowBytes * rows);
        if (pixels.empty())
        {
            return;
        }

        // Every backend reads back RGBA, bottom row first (IRenderer::ReadFramebuffer); FrameData is top row first
        renderer.ReadFramebuffer(pixels.data(), width, height);
        Renderer::Common::FlipRows(pixels.data(), rowBytes, rows);

        // The viewport is opaque: alpha is whatever blending left in the target, which a client drawing the
        // pixels as an image would show as see-through
        for (size_t i = 3; i < pixels.size(); i += 4)
        {
            pixels[i] = 0xFF;
        }
    }

    std::optional<std::filesystem::path> EditorServer::ResolveSceneFile(const std::filesystem::path &scenesDirectory,
                                                                        const std::string &sceneName)
    {
        if (scenesDirectory.empty() || sceneName.empty() || sceneName.find('\0') != std::string::npos)
            return std::nullopt;

        std::filesystem::path relative(sceneName);
        // Rejects "C:\x", "/x", "\x" and "C:x" outright (only a relative path inside the directory is valid)
        if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
            return std::nullopt;
        // "dir/", "." and ".." name a directory, not a scene file
        const std::filesystem::path originalFileName = relative.filename();
        if (originalFileName.empty() || originalFileName == "." || originalFileName == "..")
            return std::nullopt;

        // Append the extension unless the name already ends with it (in any case), so "Level.1" works
        const std::string_view extension = SceneFileExtension;
        const bool hasExtension =
            sceneName.size() > extension.size() &&
            std::equal(extension.begin(), extension.end(), sceneName.end() - static_cast<std::ptrdiff_t>(extension.size()),
                       [](char a, char b)
                       {
                           return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
                       });
        if (!hasExtension)
            relative += SceneFileExtension;

        // The parent is canonicalized (symlinks and ".." resolved) and must be the directory or inside it.
        // The file name itself is not resolved, so a symlinked scene file is deleted as a link, never its target.
        std::error_code error;
        const std::filesystem::path root = std::filesystem::weakly_canonical(scenesDirectory, error);
        if (error)
            return std::nullopt;
        const std::filesystem::path parent = std::filesystem::weakly_canonical((root / relative).parent_path(), error);
        if (error)
            return std::nullopt;

        const std::filesystem::path fromRoot = parent.lexically_relative(root);
        if (fromRoot.empty() || *fromRoot.begin() == "..")
            return std::nullopt;

        return parent / relative.filename();
    }

    namespace
    {
        struct CommandInfo
        {
            CommandType type;
            std::string_view name;
            EditorServer::CommandClass commandClass;
        };

        // Every command of protocol.json, classified explicitly (an allow list: see EditorServer::IsReadCommand).
        // ProtocolSpecTests fails for a command of the spec that is missing here, and for one that is classified
        // differently from the test's own copy of this table.
        constexpr CommandInfo CommandTable[] = {
        // Read: answers from what the host holds and changes nothing a client could save, run or lose (a view
        // setting, the viewport size and the editor camera, belongs to the viewer, not to the project)
        {CommandType::RenderFrame, "RenderFrame", EditorServer::CommandClass::Read},
        {CommandType::SetViewportSize, "SetViewportSize", EditorServer::CommandClass::Read},
        {CommandType::GetAudio, "GetAudio", EditorServer::CommandClass::Read},
        {CommandType::Hello, "Hello", EditorServer::CommandClass::Read},
        {CommandType::PollEvents, "PollEvents", EditorServer::CommandClass::Read},
        {CommandType::RenderFrameIfChanged, "RenderFrameIfChanged", EditorServer::CommandClass::Read},
        {CommandType::GetCameraPosition, "GetCameraPosition", EditorServer::CommandClass::Read},
        {CommandType::SetEditorCamera, "SetEditorCamera", EditorServer::CommandClass::Read},
        {CommandType::GetEditorCamera, "GetEditorCamera", EditorServer::CommandClass::Read},
        {CommandType::SetEditorViewOptions, "SetEditorViewOptions", EditorServer::CommandClass::Read},
        {CommandType::CheckLuaSyntax, "CheckLuaSyntax", EditorServer::CommandClass::Read},
        {CommandType::GetAssetPreview, "GetAssetPreview", EditorServer::CommandClass::Read},
        {CommandType::PickEntity, "PickEntity", EditorServer::CommandClass::Read},
        {CommandType::PickEntities, "PickEntities", EditorServer::CommandClass::Read},
        {CommandType::GetEntityBounds, "GetEntityBounds", EditorServer::CommandClass::Read},
        {CommandType::GetCurrentScene, "GetCurrentScene", EditorServer::CommandClass::Read},
        {CommandType::GetHierarchy, "GetHierarchy", EditorServer::CommandClass::Read},
        {CommandType::GetOpenScene, "GetOpenScene", EditorServer::CommandClass::Read},
        {CommandType::GetEntityTransform, "GetEntityTransform", EditorServer::CommandClass::Read},
        {CommandType::GetAllEntities, "GetAllEntities", EditorServer::CommandClass::Read},
        {CommandType::GetEntity, "GetEntity", EditorServer::CommandClass::Read},
        {CommandType::SerializeEntities, "SerializeEntities", EditorServer::CommandClass::Read},
        {CommandType::ListAssets, "ListAssets", EditorServer::CommandClass::Read},
        {CommandType::GetAssetInfo, "GetAssetInfo", EditorServer::CommandClass::Read},
        {CommandType::ReadTextAsset, "ReadTextAsset", EditorServer::CommandClass::Read},
        {CommandType::GetEngineHealth, "GetEngineHealth", EditorServer::CommandClass::Read},
        {CommandType::GetComponentTypes, "GetComponentTypes", EditorServer::CommandClass::Read},
        {CommandType::GetComponent, "GetComponent", EditorServer::CommandClass::Read},
        {CommandType::GetLuaFields, "GetLuaFields", EditorServer::CommandClass::Read},
        {CommandType::GetEntityComponentTypes, "GetEntityComponentTypes", EditorServer::CommandClass::Read},
        {CommandType::ListStoreEntities, "ListStoreEntities", EditorServer::CommandClass::Read},
        {CommandType::GetStoreEntities, "GetStoreEntities", EditorServer::CommandClass::Read},
        {CommandType::GetNavMesh, "GetNavMesh", EditorServer::CommandClass::Read},
        {CommandType::GetDecisions, "GetDecisions", EditorServer::CommandClass::Read},
        {CommandType::GetAnimations, "GetAnimations", EditorServer::CommandClass::Read},
        {CommandType::PreviewAnimation, "PreviewAnimation", EditorServer::CommandClass::Read},
        {CommandType::GetProjectInfo, "GetProjectInfo", EditorServer::CommandClass::Read},
        {CommandType::GetHistory, "GetHistory", EditorServer::CommandClass::Read},
        {CommandType::GetPhysicsBackends, "GetPhysicsBackends", EditorServer::CommandClass::Read},
        {CommandType::GetNetworkSettings, "GetNetworkSettings", EditorServer::CommandClass::Read},
        {CommandType::GetNetworkValidation, "GetNetworkValidation", EditorServer::CommandClass::Read},
        {CommandType::GetPrefabStage, "GetPrefabStage", EditorServer::CommandClass::Read},
        // Prefab links (1.33.0): the overrides are read from the scene (a diff with the prefab files), nothing written
        {CommandType::GetPrefabOverrides, "GetPrefabOverrides", EditorServer::CommandClass::Read},
        // Host stats (1.28.0): counts and timings, no file or object named
        {CommandType::GetEngineStats, "GetEngineStats", EditorServer::CommandClass::Read},
        {CommandType::GetShaderInfo, "GetShaderInfo", EditorServer::CommandClass::Read},
        // Native plugins (1.37.0): what the host decided when it started. No command loads one or changes the decision.
        {CommandType::GetPlugins, "GetPlugins", EditorServer::CommandClass::Read},
        // Building on the host's machine (1.38.0): compiles and runs the project's build scripts there, so it is the host
        // operator's to allow (--allow-builds) and an admin's to use. Admin, also for the reads: a build's output names
        // folders of the host's machine.
        {CommandType::BuildList, "BuildList", EditorServer::CommandClass::Admin},
        {CommandType::BuildDoctor, "BuildDoctor", EditorServer::CommandClass::Admin},
        {CommandType::BuildStart, "BuildStart", EditorServer::CommandClass::Admin},
        {CommandType::BuildCancel, "BuildCancel", EditorServer::CommandClass::Admin},
        {CommandType::GetBuildState, "GetBuildState", EditorServer::CommandClass::Admin},
        // 1.40.0: the last build's archive in chunks; Admin like the rest (a build's output is the host machine's)
        {CommandType::BuildArtifact, "BuildArtifact", EditorServer::CommandClass::Admin},
        // 1.41.0: what the builds left on the host and deleting it; Admin like the rest (the owner's alone with --build-owner)
        {CommandType::BuildFiles, "BuildFiles", EditorServer::CommandClass::Admin},
        {CommandType::BuildDelete, "BuildDelete", EditorServer::CommandClass::Admin},
        // 1.53.0: the project's native plugins, added and removed on the host; Admin (the owner's alone with --build-owner)
        {CommandType::PluginStoreStart, "PluginStoreStart", EditorServer::CommandClass::Admin},
        {CommandType::GetPluginStore, "GetPluginStore", EditorServer::CommandClass::Admin},
        // 1.43.0: streams to the game a served build listens to; Admin like the builds (the owner's alone with --build-owner)
        {CommandType::PortOpen, "PortOpen", EditorServer::CommandClass::Admin},
        {CommandType::PortData, "PortData", EditorServer::CommandClass::Admin},
        {CommandType::PortClose, "PortClose", EditorServer::CommandClass::Admin},
        {CommandType::RemotePlayStart, "RemotePlayStart", EditorServer::CommandClass::Admin},
        {CommandType::RemotePlayStop, "RemotePlayStop", EditorServer::CommandClass::Admin},
        {CommandType::GetRemotePlay, "GetRemotePlay", EditorServer::CommandClass::Admin},
        // The extension lists answer from what was captured at load: they run no Lua. InvokeMenuItem (0x82) and
        // InvokeInspectorAction (0x83) run extension code, so they are Writes below.
        {CommandType::ListEditorExtensions, "ListEditorExtensions", EditorServer::CommandClass::Read},
        {CommandType::GetEditorUi, "GetEditorUi", EditorServer::CommandClass::Read},
        {CommandType::GetAutosave, "GetAutosave", EditorServer::CommandClass::Read},
        {CommandType::GetPlayState, "GetPlayState", EditorServer::CommandClass::Read},
        // Write: changes the project, a scene, the game or an asset, or runs project code (SendInput, SetPaused,
        // Step and WritePlaySnapshot drive a play host's scripts)
        {CommandType::SetCameraPosition, "SetCameraPosition", EditorServer::CommandClass::Write},
        {CommandType::CreateScene, "CreateScene", EditorServer::CommandClass::Write},
        {CommandType::LoadScene, "LoadScene", EditorServer::CommandClass::Write},
        {CommandType::SaveScene, "SaveScene", EditorServer::CommandClass::Write},
        {CommandType::DeleteScene, "DeleteScene", EditorServer::CommandClass::Write},
        {CommandType::OpenScene, "OpenScene", EditorServer::CommandClass::Write},
        {CommandType::SaveSceneToFile, "SaveSceneToFile", EditorServer::CommandClass::Write},
        {CommandType::NewScene, "NewScene", EditorServer::CommandClass::Write},
        {CommandType::CreateEntity, "CreateEntity", EditorServer::CommandClass::Write},
        {CommandType::DestroyEntity, "DestroyEntity", EditorServer::CommandClass::Write},
        {CommandType::SetEntityTransform, "SetEntityTransform", EditorServer::CommandClass::Write},
        {CommandType::CreateEntityEx, "CreateEntityEx", EditorServer::CommandClass::Write},
        {CommandType::SetEntityParent, "SetEntityParent", EditorServer::CommandClass::Write},
        {CommandType::SetEntityProperties, "SetEntityProperties", EditorServer::CommandClass::Write},
        {CommandType::DuplicateEntity, "DuplicateEntity", EditorServer::CommandClass::Write},
        {CommandType::InstantiateEntities, "InstantiateEntities", EditorServer::CommandClass::Write},
        {CommandType::CreatePrefab, "CreatePrefab", EditorServer::CommandClass::Write},
        {CommandType::InstantiatePrefab, "InstantiatePrefab", EditorServer::CommandClass::Write},
        {CommandType::ApplyPrefab, "ApplyPrefab", EditorServer::CommandClass::Write},
        {CommandType::UnpackPrefab, "UnpackPrefab", EditorServer::CommandClass::Write},
        {CommandType::RevertPrefabOverrides, "RevertPrefabOverrides", EditorServer::CommandClass::Write},
        {CommandType::ApplyPrefabOverrides, "ApplyPrefabOverrides", EditorServer::CommandClass::Write},
        {CommandType::SetPhysicsBackend, "SetPhysicsBackend", EditorServer::CommandClass::Write},
        {CommandType::SetNetworkSettings, "SetNetworkSettings", EditorServer::CommandClass::Write},
        {CommandType::SetLocalTransform, "SetLocalTransform", EditorServer::CommandClass::Write},
        {CommandType::CreateScript, "CreateScript", EditorServer::CommandClass::Write},
        {CommandType::RescanAssets, "RescanAssets", EditorServer::CommandClass::Write},
        {CommandType::SetImportSettings, "SetImportSettings", EditorServer::CommandClass::Write},
        {CommandType::WriteTextAsset, "WriteTextAsset", EditorServer::CommandClass::Write},
        {CommandType::CreateScriptAsset, "CreateScriptAsset", EditorServer::CommandClass::Write},
        {CommandType::CreateFolder, "CreateFolder", EditorServer::CommandClass::Write},
        {CommandType::MoveAsset, "MoveAsset", EditorServer::CommandClass::Write},
        // The prefab stage (1.26.0): they swap the loaded scene, change the stage or write the .prefab file
        {CommandType::OpenPrefabStage, "OpenPrefabStage", EditorServer::CommandClass::Write},
        {CommandType::SetPrefabStageMode, "SetPrefabStageMode", EditorServer::CommandClass::Write},
        {CommandType::SavePrefabStage, "SavePrefabStage", EditorServer::CommandClass::Write},
        {CommandType::ClosePrefabStage, "ClosePrefabStage", EditorServer::CommandClass::Write},
        {CommandType::AddComponent, "AddComponent", EditorServer::CommandClass::Write},
        {CommandType::RemoveComponent, "RemoveComponent", EditorServer::CommandClass::Write},
        {CommandType::SetComponentFields, "SetComponentFields", EditorServer::CommandClass::Write},
        {CommandType::SetStoreEntityComponent, "SetStoreEntityComponent", EditorServer::CommandClass::Write},
        {CommandType::BakeNavMesh, "BakeNavMesh", EditorServer::CommandClass::Write},
        {CommandType::SetProjectSettings, "SetProjectSettings", EditorServer::CommandClass::Write},
        {CommandType::SetStartupScene, "SetStartupScene", EditorServer::CommandClass::Write},
        {CommandType::SetBuildTargets, "SetBuildTargets", EditorServer::CommandClass::Write},
        {CommandType::SetBuildSettings, "SetBuildSettings", EditorServer::CommandClass::Write},
        {CommandType::Undo, "Undo", EditorServer::CommandClass::Write},
        {CommandType::Redo, "Redo", EditorServer::CommandClass::Write},
        {CommandType::BeginEditGroup, "BeginEditGroup", EditorServer::CommandClass::Write},
        {CommandType::EndEditGroup, "EndEditGroup", EditorServer::CommandClass::Write},
        {CommandType::RestoreAutosave, "RestoreAutosave", EditorServer::CommandClass::Write},
        {CommandType::DiscardAutosave, "DiscardAutosave", EditorServer::CommandClass::Write},
        {CommandType::FlushAutosave, "FlushAutosave", EditorServer::CommandClass::Write},
        {CommandType::WritePlaySnapshot, "WritePlaySnapshot", EditorServer::CommandClass::Write},
        {CommandType::SetPaused, "SetPaused", EditorServer::CommandClass::Write},
        {CommandType::Step, "Step", EditorServer::CommandClass::Write},
        {CommandType::SendInput, "SendInput", EditorServer::CommandClass::Write},
        // Write: runs the code of an editor extension, which changes the scene as the invoking user (one edit group)
        {CommandType::InvokeMenuItem, "InvokeMenuItem", EditorServer::CommandClass::Write},
        // Write: the same for a button of an inspector section, on the component the client's inspector shows
        {CommandType::InvokeInspectorAction, "InvokeInspectorAction", EditorServer::CommandClass::Write},
        // Admin: controls the host itself
        {CommandType::Shutdown, "Shutdown", EditorServer::CommandClass::Admin},
        // Admin: reloading runs every extension file again, as the host's operator would by restarting it
        {CommandType::ReloadEditorExtensions, "ReloadEditorExtensions", EditorServer::CommandClass::Admin},
        };

        const CommandInfo *FindCommand(const uint8_t commandType)
        {
            for (const CommandInfo &info : CommandTable)
            {
                if (static_cast<uint8_t>(info.type) == commandType)
                    return &info;
            }
            return nullptr;
        }
    }

    std::optional<EditorServer::CommandClass> EditorServer::ClassifyCommand(const uint8_t commandType)
    {
        const CommandInfo *info = FindCommand(commandType);
        if (info == nullptr)
            return std::nullopt;
        return info->commandClass;
    }

    bool EditorServer::IsReadCommand(const uint8_t commandType)
    {
        // Default deny: only a command classified as a read passes
        const std::optional<CommandClass> commandClass = ClassifyCommand(commandType);
        return commandClass.has_value() && *commandClass == CommandClass::Read;
    }

    std::string EditorServer::CommandName(const uint8_t commandType)
    {
        const CommandInfo *info = FindCommand(commandType);
        return info != nullptr ? std::string{info->name} : std::format("command 0x{:X}", commandType);
    }

    std::string EditorServer::ReadOnlyMessage(const uint8_t commandType)
    {
        return std::format("read-only host: {} is not allowed", CommandName(commandType));
    }

    std::vector<uint8_t> EditorServer::BuildDenial(const std::string_view code, const std::string &message) const
    {
        BufferWriter response;
        if (_clientErrorCodes)
            WriteErrorCoded(response, message, code);
        else
            WriteError(response, message);
        return response.Release();
    }

    bool EditorServer::SetReadOnly(const bool readOnly)
    {
        if (_running)
        {
            ServerLog::Warn("The editor server's read-only mode can't change while it is running");
            return false;
        }
        _readOnly = readOnly;
        return true;
    }

    bool EditorServer::IsPolledCommand(uint8_t commandType)
    {
        switch (static_cast<CommandType>(commandType))
        {
        case CommandType::RenderFrame:        // every animation frame
        case CommandType::RenderFrameIfChanged: // every animation frame (mostly answered "not modified")
        case CommandType::SetEditorCamera:    // every animation frame of a camera drag
        case CommandType::SetEditorViewOptions:
        case CommandType::CheckLuaSyntax:
        case CommandType::GetAssetPreview:
        case CommandType::GetEditorCamera:    // the scene view, with each frame, for its gizmos
        case CommandType::PickEntity:         // a click, or the mouse moving over the scene view
        case CommandType::PickEntities:       // a click in the scene view
        case CommandType::GetEntityBounds:    // the selection box, whenever the selection or the scene changes
        case CommandType::GetPlayState:       // the play toolbar
        case CommandType::SendInput:          // the play viewport: every key and pointer event
        case CommandType::ListAssets:         // the asset panel, whenever assetsChanged arrives
        case CommandType::GetAssetInfo:       // the asset panel's details, for the selected asset
        case CommandType::GetShaderInfo:      // the shader's inspector, whenever assetsChanged lists its file
        case CommandType::ReadTextAsset:      // the script editor, whenever assetsChanged lists its file
        case CommandType::GetAudio:           // every ~25 ms while audio plays
        case CommandType::PollEvents:         // every ~100 ms; a line logged per poll would be an event every poll
        case CommandType::GetAllEntities:     // the hierarchy panel
        case CommandType::GetEntityTransform: // the inspector
        case CommandType::GetCameraPosition:  // the scene view
        case CommandType::GetEngineHealth:    // the status panel
        case CommandType::GetEngineStats:     // the Profiler panel, every ~250 ms while it is open
        case CommandType::GetBuildState:      // the Build Settings panel, every ~500 ms while a build runs
        case CommandType::BuildArtifact:      // a download, one request for each 4 MiB
        case CommandType::BuildFiles:         // the Build Settings panel's list of the host's build files
        case CommandType::PortOpen:           // a browser's connection to the served game, each
        case CommandType::PortData:           // every few ms while the served game is reached through the editor
        case CommandType::PortClose:
        case CommandType::GetPluginStore:     // the plugins panel, every ~500 ms while the host fetches one
        case CommandType::GetRemotePlay:      // the remote play pane, while a play starts or runs
        case CommandType::GetHierarchy:       // the hierarchy panel, whenever the scene revision moves
        case CommandType::GetEntity:          // the inspector, whenever the selected object changes
        case CommandType::GetComponent:       // the inspector, for the components it shows
        case CommandType::GetComponentTypes:  // the inspector, once per session (and after Hello)
        case CommandType::GetLuaFields:       // the inspector, for a script component it shows
        case CommandType::GetEntityComponentTypes: // the inspector, for an EntityObject it shows
        case CommandType::ListStoreEntities:  // the Entities panel, every ~500 ms while a game plays
        case CommandType::GetStoreEntities:   // the same, for the entity it shows
        case CommandType::GetDecisions:       // the inspector, for a script it shows while a game plays
        case CommandType::PreviewAnimation:   // every frame while a clip is shown
        case CommandType::GetHistory:         // the Edit menu, whenever historyChanged arrives
        case CommandType::GetAutosave:        // after opening a scene
            return true;
        default:
            return false;
        }
    }

    void EditorServer::ProcessCommand(int clientSocket, uint8_t commandType, const std::vector<uint8_t> &payload)
    {
        // No generic "command issued" line: every log line is an event for the editor (PollEvents), and handlers log
        // what matters themselves. A polled command's handler never logs per call (see IsPolledCommand); failures are
        // logged by ExecuteCommand.
        auto cmd = static_cast<CommandType>(commandType);

        // A host with authentication knows who is asking from the connection's Hello, and the role bound there limits
        // what runs
        const bool hasRoles = RequiresAccessToken();
        ConnectionIdentity identity;
        if (hasRoles)
        {
            // A hook's commands run as a viewer, whoever is connected: the role table is what keeps a hook read-only
            identity = _invocation != nullptr && _invocation->hook ? HookIdentity() : CurrentIdentity();
            if (!identity.authenticated && cmd != CommandType::Hello)
            {
                // The network thread never lets this through; it is for a caller that reaches the command another way
                BufferWriter response;
                WriteError(response, HelloRequiredError);
                SendResponse(clientSocket, response.Release());
                return;
            }
        }

        // A read-only host runs reads only. Default deny: IsReadCommand is an allow list, so a command nobody has
        // classified (or an id that is no command) is refused here, before any handler reads its payload.
        if (_readOnly && !IsReadCommand(commandType))
        {
            SendResponse(clientSocket, BuildDenial(Protocol::ErrorCodeReadOnly, ReadOnlyMessage(commandType)));
            return;
        }

        // A role may run only what its class of commands allows (default deny, as the read-only gate above)
        if (hasRoles && !RoleAllows(identity.role, commandType))
        {
            ServerLog::Warn(std::format("audit: denied user={} role={} command={}{}{}", identity.user,
                                     TokenRoleName(identity.role), CommandName(commandType), PeerSuffix(),
                                     _invocation != nullptr ? " via=" + _invocation->via : std::string{}));
            SendResponse(clientSocket,
                         BuildDenial(Protocol::ErrorCodeForbidden, RoleDeniedMessage(identity.role, commandType)));
            return;
        }

        // 1.39.0: on a host started with --build-owner only that user builds. The role says an admin may; the owner is
        // narrower, and the host cannot ask the owner (it serves one session at a time), so it was decided at start.
        if (hasRoles && IsBuildCommand(commandType) && !BuildOwnerAllows(_buildOwner, identity.user))
        {
            ServerLog::Warn(std::format("audit: denied user={} role={} command={} (not the build owner){}", identity.user,
                                     TokenRoleName(identity.role), CommandName(commandType), PeerSuffix()));
            SendResponse(clientSocket,
                         BuildDenial(Protocol::ErrorCodeForbidden,
                                     std::format("forbidden: builds on this host are the owner's only ({} is not the owner)",
                                                 identity.user)));
            return;
        }

        // A play host plays a snapshot: it never opens another scene or writes the project's files
        if (_playMode && IsEditOnlyCommand(commandType))
        {
            SendError(clientSocket, "Not available in a play host: it plays a snapshot and never changes the project's files");
            return;
        }

        // A prefab stage is the loaded scene while it is open: what would save, open, swap or play the scene waits for it to
        // be closed, and an editor extension changes nothing (its writes would edit the prefab behind the user's back)
        if (_stage != nullptr)
        {
            if (IsRefusedWhilePrefabStageOpen(commandType))
            {
                SendResponse(clientSocket,
                             BuildDenial(ErrorCodeStageOpen,
                                         std::format("A prefab stage is open ({}): close it (ClosePrefabStage) before {}",
                                                     _stage->path, CommandName(commandType))));
                return;
            }
            if (_invocation != nullptr && !IsReadCommand(commandType))
            {
                SendResponse(clientSocket,
                             BuildDenial(ErrorCodeStageOpen,
                                         std::format("A prefab stage is open: an editor extension can't run {} on it",
                                                     CommandName(commandType))));
                return;
            }
        }

        // Who changed what: one line per command that writes, naming the user. A polled command stays silent (its handler
        // never logs per call, see IsPolledCommand), and a read is nothing to account for.
        if (hasRoles && !IsPolledCommand(commandType))
        {
            const std::optional<CommandClass> commandClass = ClassifyCommand(commandType);
            if (commandClass.has_value() && *commandClass != CommandClass::Read)
            {
                // A command an editor extension's script sent says which one (via=), so the line names both who and what
                ServerLog::Info(std::format("audit: user={} role={} command={}{}{}", identity.user, TokenRoleName(identity.role),
                                         CommandName(commandType), PeerSuffix(),
                                         _invocation != nullptr ? " via=" + _invocation->via : std::string{}));
            }
        }

        switch (cmd)
        {
        case CommandType::Hello:
            HandleHello(clientSocket, payload);
            break;
        case CommandType::RenderFrame:
            HandleRenderFrame(clientSocket);
            break;
        case CommandType::SetViewportSize:
            HandleSetViewportSize(clientSocket, payload);
            break;
        case CommandType::RenderFrameIfChanged:
            HandleRenderFrameIfChanged(clientSocket, payload);
            break;
        case CommandType::SetEditorCamera:
            HandleSetEditorCamera(clientSocket, payload);
            break;
        case CommandType::SetEditorViewOptions:
            HandleSetEditorViewOptions(clientSocket,payload);
            break;
        case CommandType::CheckLuaSyntax:
            HandleCheckLuaSyntax(clientSocket,payload);
            break;
        case CommandType::GetAssetPreview:
            HandleGetAssetPreview(clientSocket,payload);
            break;
        case CommandType::GetEditorCamera:
            HandleGetEditorCamera(clientSocket);
            break;
        case CommandType::PickEntity:
            HandlePickEntity(clientSocket, payload);
            break;
        case CommandType::PickEntities:
            HandlePickEntities(clientSocket, payload);
            break;
        case CommandType::GetEntityBounds:
            HandleGetEntityBounds(clientSocket, payload);
            break;
        case CommandType::WritePlaySnapshot:
            HandleWritePlaySnapshot(clientSocket, payload);
            break;
        case CommandType::SetPaused:
            HandleSetPaused(clientSocket, payload);
            break;
        case CommandType::Step:
            HandleStep(clientSocket, payload);
            break;
        case CommandType::GetPlayState:
            HandleGetPlayState(clientSocket);
            break;
        case CommandType::SendInput:
            HandleSendInput(clientSocket, payload);
            break;
        case CommandType::GetAudio:
            HandleGetAudio(clientSocket);
            break;
        case CommandType::PollEvents:
            HandlePollEvents(clientSocket, payload);
            break;
        case CommandType::SetCameraPosition:
            HandleSetCameraPosition(clientSocket, payload);
            break;
        case CommandType::GetCameraPosition:
            HandleGetCameraPosition(clientSocket);
            break;
        case CommandType::CreateScene:
            HandleCreateScene(clientSocket, payload);
            break;
        case CommandType::LoadScene:
            HandleLoadScene(clientSocket, payload);
            break;
        case CommandType::SaveScene:
            HandleSaveScene(clientSocket);
            break;
        case CommandType::DeleteScene:
            HandleDeleteScene(clientSocket, payload);
            break;
        case CommandType::GetCurrentScene:
            HandleGetCurrentScene(clientSocket);
            break;
        case CommandType::OpenScene:
            HandleOpenScene(clientSocket, payload);
            break;
        case CommandType::SaveSceneToFile:
            HandleSaveSceneToFile(clientSocket, payload);
            break;
        case CommandType::NewScene:
            HandleNewScene(clientSocket, payload);
            break;
        case CommandType::GetHierarchy:
            HandleGetHierarchy(clientSocket);
            break;
        case CommandType::GetOpenScene:
            HandleGetOpenScene(clientSocket);
            break;
        case CommandType::GetProjectInfo:
            HandleGetProjectInfo(clientSocket);
            break;
        case CommandType::SetProjectSettings:
            HandleSetProjectSettings(clientSocket, payload);
            break;
        case CommandType::SetStartupScene:
            HandleSetStartupScene(clientSocket, payload);
            break;
        case CommandType::SetBuildTargets:
            HandleSetBuildTargets(clientSocket, payload);
            break;
        case CommandType::SetBuildSettings:
            HandleSetBuildSettings(clientSocket, payload);
            break;
        case CommandType::CreateEntity:
            HandleCreateEntity(clientSocket, payload);
            break;
        case CommandType::DestroyEntity:
            HandleDestroyEntity(clientSocket, payload);
            break;
        case CommandType::SetEntityTransform:
            HandleSetEntityTransform(clientSocket, payload);
            break;
        case CommandType::GetEntityTransform:
            HandleGetEntityTransform(clientSocket, payload);
            break;
        case CommandType::GetAllEntities:
            HandleGetAllEntities(clientSocket);
            break;
        case CommandType::CreateEntityEx:
            HandleCreateEntityEx(clientSocket, payload);
            break;
        case CommandType::SetEntityParent:
            HandleSetEntityParent(clientSocket, payload);
            break;
        case CommandType::SetEntityProperties:
            HandleSetEntityProperties(clientSocket, payload);
            break;
        case CommandType::DuplicateEntity:
            HandleDuplicateEntity(clientSocket, payload);
            break;
        case CommandType::SerializeEntities:
            HandleSerializeEntities(clientSocket, payload);
            break;
        case CommandType::InstantiateEntities:
            HandleInstantiateEntities(clientSocket, payload);
            break;
        case CommandType::CreatePrefab:
            HandleCreatePrefab(clientSocket, payload);
            break;
        case CommandType::InstantiatePrefab:
            HandleInstantiatePrefab(clientSocket, payload);
            break;
        case CommandType::ApplyPrefab:
            HandleApplyPrefab(clientSocket, payload);
            break;
        case CommandType::UnpackPrefab:
            HandleUnpackPrefab(clientSocket, payload);
            break;
        case CommandType::OpenPrefabStage:
            HandleOpenPrefabStage(clientSocket, payload);
            break;
        case CommandType::SetPrefabStageMode:
            HandleSetPrefabStageMode(clientSocket, payload);
            break;
        case CommandType::SavePrefabStage:
            HandleSavePrefabStage(clientSocket, payload);
            break;
        case CommandType::ClosePrefabStage:
            HandleClosePrefabStage(clientSocket, payload);
            break;
        case CommandType::GetPrefabStage:
            HandleGetPrefabStage(clientSocket, payload);
            break;
        case CommandType::GetPrefabOverrides:
            HandleGetPrefabOverrides(clientSocket, payload);
            break;
        case CommandType::RevertPrefabOverrides:
            HandleRevertPrefabOverrides(clientSocket, payload);
            break;
        case CommandType::ApplyPrefabOverrides:
            HandleApplyPrefabOverrides(clientSocket, payload);
            break;
        case CommandType::GetPhysicsBackends:
            HandleGetPhysicsBackends(clientSocket);
            break;
        case CommandType::SetPhysicsBackend:
            HandleSetPhysicsBackend(clientSocket, payload);
            break;
        case CommandType::GetNetworkSettings:
            HandleGetNetworkSettings(clientSocket);
            break;
        case CommandType::SetNetworkSettings:
            HandleSetNetworkSettings(clientSocket, payload);
            break;
        case CommandType::GetNetworkValidation:
            HandleGetNetworkValidation(clientSocket, payload);
            break;
        case CommandType::GetEntity:
            HandleGetEntity(clientSocket, payload);
            break;
        case CommandType::SetLocalTransform:
            HandleSetLocalTransform(clientSocket, payload);
            break;
        case CommandType::GetComponentTypes:
            HandleGetComponentTypes(clientSocket);
            break;
        case CommandType::AddComponent:
            HandleAddComponent(clientSocket, payload);
            break;
        case CommandType::RemoveComponent:
            HandleRemoveComponent(clientSocket, payload);
            break;
        case CommandType::SetComponentFields:
            HandleSetComponentFields(clientSocket, payload);
            break;
        case CommandType::GetComponent:
            HandleGetComponent(clientSocket, payload);
            break;
        case CommandType::GetEntityComponentTypes:
            HandleGetEntityComponentTypes(clientSocket);
            break;
        case CommandType::ListStoreEntities:
            HandleListStoreEntities(clientSocket, payload);
            break;
        case CommandType::GetStoreEntities:
            HandleGetStoreEntities(clientSocket, payload);
            break;
        case CommandType::SetStoreEntityComponent:
            HandleSetStoreEntityComponent(clientSocket, payload);
            break;
        case CommandType::BakeNavMesh:
            HandleBakeNavMesh(clientSocket, payload);
            break;
        case CommandType::GetNavMesh:
            HandleGetNavMesh(clientSocket, payload);
            break;
        case CommandType::GetDecisions:
            HandleGetDecisions(clientSocket, payload);
            break;
        case CommandType::GetAnimations:
            HandleGetAnimations(clientSocket, payload);
            break;
        case CommandType::PreviewAnimation:
            HandlePreviewAnimation(clientSocket, payload);
            break;
        case CommandType::GetLuaFields:
            HandleGetLuaFields(clientSocket, payload);
            break;
        case CommandType::ListEditorExtensions:
            HandleListEditorExtensions(clientSocket);
            break;
        case CommandType::GetEditorUi:
            HandleGetEditorUi(clientSocket);
            break;
        case CommandType::ReloadEditorExtensions:
            HandleReloadEditorExtensions(clientSocket);
            break;
        case CommandType::InvokeMenuItem:
            HandleInvokeMenuItem(clientSocket, payload);
            break;
        case CommandType::InvokeInspectorAction:
            HandleInvokeInspectorAction(clientSocket, payload);
            break;
        case CommandType::CreateScript:
            HandleCreateScript(clientSocket, payload);
            break;
        case CommandType::RescanAssets:
            HandleRescanAssets(clientSocket);
            break;
        case CommandType::ListAssets:
            HandleListAssets(clientSocket, payload);
            break;
        case CommandType::GetAssetInfo:
            HandleGetAssetInfo(clientSocket, payload);
            break;
        case CommandType::GetShaderInfo:
            HandleGetShaderInfo(clientSocket, payload);
            break;
        case CommandType::GetPlugins:
            HandleGetPlugins(clientSocket);
            break;
        case CommandType::BuildList:
        case CommandType::BuildDoctor:
        case CommandType::BuildStart:
        case CommandType::BuildCancel:
        case CommandType::GetBuildState:
        case CommandType::BuildFiles:
        case CommandType::BuildDelete:
            HandleBuild(clientSocket, commandType, payload);
            break;
        case CommandType::PluginStoreStart:
        case CommandType::GetPluginStore:
            HandlePluginStore(clientSocket, commandType, payload);
            break;
        case CommandType::BuildArtifact:
            HandleBuildArtifact(clientSocket, payload);
            break;
        case CommandType::PortOpen:
        case CommandType::PortData:
        case CommandType::PortClose:
            HandlePort(clientSocket, commandType, payload);
            break;
        case CommandType::RemotePlayStart:
        case CommandType::RemotePlayStop:
        case CommandType::GetRemotePlay:
            HandleRemotePlay(clientSocket, commandType, payload);
            break;
        case CommandType::SetImportSettings:
            HandleSetImportSettings(clientSocket, payload);
            break;
        case CommandType::ReadTextAsset:
            HandleReadTextAsset(clientSocket, payload);
            break;
        case CommandType::WriteTextAsset:
            HandleWriteTextAsset(clientSocket, payload);
            break;
        case CommandType::CreateScriptAsset:
            HandleCreateScriptAsset(clientSocket, payload);
            break;
        case CommandType::CreateFolder:
            HandleCreateFolder(clientSocket, payload);
            break;
        case CommandType::MoveAsset:
            HandleMoveAsset(clientSocket, payload);
            break;
        case CommandType::GetEngineHealth:
            HandleGetEngineHealth(clientSocket);
            break;
        case CommandType::GetEngineStats:
            HandleGetEngineStats(clientSocket, payload);
            break;
        case CommandType::Undo:
            HandleUndo(clientSocket);
            break;
        case CommandType::Redo:
            HandleRedo(clientSocket);
            break;
        case CommandType::BeginEditGroup:
            HandleBeginEditGroup(clientSocket, payload);
            break;
        case CommandType::EndEditGroup:
            HandleEndEditGroup(clientSocket);
            break;
        case CommandType::GetHistory:
            HandleGetHistory(clientSocket);
            break;
        case CommandType::GetAutosave:
            HandleGetAutosave(clientSocket);
            break;
        case CommandType::RestoreAutosave:
            HandleRestoreAutosave(clientSocket);
            break;
        case CommandType::DiscardAutosave:
            HandleDiscardAutosave(clientSocket);
            break;
        case CommandType::FlushAutosave:
            HandleFlushAutosave(clientSocket);
            break;
        default:
            ServerLog::Warn("Unknown command: " + std::to_string(commandType));
            BufferWriter response;
            WriteError(response, "Unknown command");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            break;
        }
    }

    EditorServer::HelloEvaluation EditorServer::EvaluateHello(const HelloCmd &cmd, const std::string &peerSuffix) const
    {
        HelloEvaluation evaluation;
        // Client-supplied text only reaches the log, or the Error, sanitised and shortened; the token never does
        const std::string clientName = SanitizeForLog(cmd.clientName);
        const std::string clientVersionText = SanitizeForLog(cmd.protocolVersion, 40);
        // The claimed user is client text, and a client that put its token (a generated one is a well formed user name
        // too) or anything else there must not see it in a durable log: it is logged only when it is a user of the
        // current tokens table, else as user=? (user=- without named users)
        const std::string claimedUser = LoggableClaimedUser(cmd.user);

        // The token first, so a client without it learns nothing else. A wrong user and a wrong token are the same
        // answer, and the log holds the user the client claimed, never the token or its hash.
        if (RequiresAccessToken())
        {
            std::optional<ConnectionIdentity> matched = Authenticate(cmd.token, cmd.user);
            if (!matched)
            {
                evaluation.result = HelloEvaluation::Result::TokenRefused;
                evaluation.warning = std::format(
                    "Refused Hello from editor client '{}' (user={} role=none): wrong access token{}", clientName,
                    claimedUser, peerSuffix);
                BufferWriter response;
                WriteError(response, "Invalid access token");
                evaluation.refusal = response.Release();
                return evaluation;
            }
            evaluation.identity = std::move(*matched);
        }
        evaluation.identity.yield = cmd.yield;
        const ConnectionIdentity &identity = evaluation.identity;
        const std::string whoInParentheses =
            identity.authenticated
                ? std::format(" (user={} role={})", identity.user, TokenRoleName(identity.role))
                : std::string{};

        const auto clientVersion = ParseProtocolVersion(cmd.protocolVersion);
        const auto serverVersion = ParseProtocolVersion(ProtocolVersion);
        if (!clientVersion.has_value() || !serverVersion.has_value() ||
            clientVersion->majorVersion != serverVersion->majorVersion)
        {
            const std::string message =
                clientVersion.has_value()
                    ? std::format("Protocol version mismatch: this server speaks {}, the client {} (the major versions "
                                  "must match)", ProtocolVersion, clientVersionText)
                    : std::format("Invalid protocol version '{}' (expected major.minor.patch; this server speaks {})",
                                  clientVersionText, ProtocolVersion);
            evaluation.result = HelloEvaluation::Result::VersionRefused;
            evaluation.warning =
                "Refused Hello from editor client '" + clientName + "'" + whoInParentheses + ": " + message + peerSuffix;
            BufferWriter response;
            WriteError(response, message);
            evaluation.refusal = response.Release();
        }
        return evaluation;
    }

    void EditorServer::HandleHello(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const HelloCmd cmd = HelloCmd::Deserialize(reader);

        // Client-supplied text only reaches the log, or the Error, sanitised and shortened; the token never does
        const std::string clientName = SanitizeForLog(cmd.clientName);
        const std::string clientVersionText = SanitizeForLog(cmd.protocolVersion, 40);
        const std::string peerSuffix = PeerSuffix();
        // This Hello's outcome goes to the connection being served (none for a command run without a socket)
        Connection *const served = _activeConnection.load();
        if (served != nullptr)
        {
            served->helloTokenRefused = false;
            served->helloVersionRefused = false;
        }
        BufferWriter response;

        // The token and the protocol's major version: the check a pre-auth worker has already made on this same payload
        // (EvaluateHello). A refusal is the same Error and the same log line wherever it is made.
        HelloEvaluation evaluation = EvaluateHello(cmd, peerSuffix);
        if (evaluation.result != HelloEvaluation::Result::Accepted)
        {
            if (served != nullptr)
            {
                if (evaluation.result == HelloEvaluation::Result::TokenRefused)
                    served->helloTokenRefused = true;
                else
                    served->helloVersionRefused = true;
            }
            ServerLog::Warn(evaluation.warning);
            SendResponse(clientSocket, std::move(evaluation.refusal));
            return;
        }
        const ConnectionIdentity identity = std::move(evaluation.identity);
        // user=<u> role=<r> on every line about this Hello, once the token says who it is (a host without
        // authentication has nobody to name)
        const std::string who =
            identity.authenticated ? std::format("user={} role={}", identity.user, TokenRoleName(identity.role)) : std::string{};
        std::string whoAtEnd = who.empty() ? std::string{} : " " + who;
        if (cmd.yield)
        {
            whoAtEnd += " yield=1";
        }

        const auto clientVersion = ParseProtocolVersion(cmd.protocolVersion);
        const auto serverVersion = ParseProtocolVersion(ProtocolVersion);
        if (clientVersion->minorVersion != serverVersion->minorVersion)
        {
            // Compatible, but one side has commands the other doesn't: those fail with "Unknown command"
            ServerLog::Warn(std::format("Editor client '{}' said Hello with protocol {}, this server speaks {}: commands "
                                     "only one of them knows will fail{}{}", clientName, clientVersionText, ProtocolVersion,
                                     whoAtEnd, peerSuffix));
        }
        else
        {
            ServerLog::Info(std::format("Editor client '{}' said Hello (protocol {}){}{}", clientName, clientVersionText,
                                     whoAtEnd, peerSuffix));
        }
        // A new session: a group the last one left open is ended, and the keys it held (a play host's) go up
        CloseEditGroups();
        _keys.ReleaseAll();
        // Whether this connection gets ErrorCoded for a refused command (a later Hello on it replaces the value)
        _clientErrorCodes = cmd.errorCodes;
        // The user and role bind to the connection here, for as long as it lasts (a later Hello on it replaces them)
        SetIdentity(identity);
        // A project is loaded when the host opened one (--project, SetProject)
        WriteServerInfo(response, ProtocolVersion, EngineVersion(), Capabilities(), HasProject(), _readOnly, identity.user,
                        TokenRoleName(identity.role));
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleRenderFrame(int clientSocket)
    {
        auto &app = Application::GetInstance();
        auto &window = app.GetWindow();

        auto *renderer = window.GetRenderer();
        if (!renderer)
        {
            BufferWriter response;
            WriteError(response, "No renderer available (see GetEngineHealth)");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        // Render at the viewport size (validated by SetViewportSize). SetViewportSize already applied it; this
        // covers the default size, before any SetViewportSize, does nothing when the size is unchanged, and
        // retries a size the renderer failed to make before. A frame of another size is never sent.
        if (!window.SetRenderSize(_viewportWidth, _viewportHeight))
        {
            BufferWriter response;
            WriteError(response, RenderTargetError(_viewportWidth, _viewportHeight));
            SendResponse(clientSocket, response.Release());
            return;
        }
        // This is the game camera's picture, in the buffer that holds the editor view's frame too: the editor view's
        // frame has to be rendered again to be sent (its revision is still current: nothing about the editor view
        // changed). Said first, so a render or read that throws can't leave a half-written buffer marked valid.
        _frames.InvalidateBuffer();
        // A play host's frame record (EN5): the drawing and the readback, split out of the command's time
        Diagnostics::FrameStats &frameStats = app.GetFrameStats();
        const bool timed = _playMode && frameStats.IsEnabled();
        const auto elapsedMs = [](const Diagnostics::FrameStats::Clock::time_point since)
        {
            return std::chrono::duration<double, std::milli>(Diagnostics::FrameStats::Clock::now() - since).count();
        };
        auto sectionStart = Diagnostics::FrameStats::Clock::now();
        if (_playMode)
        {
            // The running game from its main camera: no window events, no clock (the game's frames own both)
            app.RenderGameFrame();
            if (timed)
            {
                frameStats.AddToNewestFrame(Diagnostics::FrameSection::RenderRequest, elapsedMs(sectionStart));
            }
        }
        else
        {
            app.RenderEditorFrame();
        }

        // RGBA, top row first, whatever the backend
        sectionStart = Diagnostics::FrameStats::Clock::now();
        ReadFrame(*renderer, _viewportWidth, _viewportHeight, _frameBuffer);
        if (timed)
        {
            frameStats.AddToNewestFrame(Diagnostics::FrameSection::Readback, elapsedMs(sectionStart));
        }

        BufferWriter response;
        WriteFrameData(response,
                       static_cast<uint32_t>(_viewportWidth),
                       static_cast<uint32_t>(_viewportHeight),
                       _frameBuffer);

        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetAudio(int clientSocket)
    {
        auto &audio = Audio::AudioSystem::Instance();
        BufferWriter response;
        if (!audio.IsLoopback())
        {
            WriteError(response, "No audio stream: audio isn't running on a loopback device (see GetEngineHealth)");
            SendResponse(clientSocket, response.Release());
            return;
        }

        // Everything mixed since the previous GetAudio (at most AudioSystem::StreamBufferMilliseconds of it)
        const Audio::LoopbackFormat &format = audio.GetLoopbackFormat();
        const Audio::StreamedAudio streamed = audio.TakeStreamedAudio();
        WriteAudioSamples(response, format.sampleRate, format.channels, std::string{Audio::ToString(format.sampleFormat)},
                          streamed.frameCount, streamed.droppedFrames, streamed.samples);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandlePollEvents(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const PollEventsCmd cmd = PollEventsCmd::Deserialize(reader);

        // Nothing here may log: every logged line is an event, so a poll that logged would always find one more. (Only
        // a failure, such as a malformed payload, is logged, by ExecuteCommand, as for every polled command.)
        // An admin, and the one local user of a host with no authentication, read every event. Any other role reads the
        // Public view: its own numbering, no Admin line, host paths scrubbed (see EventRing).
        EventBatch batch = _events.Read(cmd.afterSeq, cmd.maxEvents, cmd.epoch,
                                        SeesEveryEvent() ? EventView::Full : EventView::PublicOnly);
        BufferWriter response;
        WriteEvents(response, batch.epoch, batch.nextSeq, batch.dropped, nlohmann::json(std::move(batch.events)));
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetViewportSize(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        auto cmd = SetViewportSizeCmd::Deserialize(reader);

        if (!IsViewportSizeValid(cmd.width, cmd.height))
        {
            BufferWriter response;
            WriteError(response, std::format("Invalid viewport size {}x{} (each must be 1 to {})",
                                             cmd.width, cmd.height, MaxViewportDimension));
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        // A new size is a new picture (a same-size request, which the client sends on every window resize event, isn't)
        const bool viewportChanged = cmd.width != _viewportWidth || cmd.height != _viewportHeight;
        _viewportWidth = cmd.width;
        _viewportHeight = cmd.height;
        if (viewportChanged)
        {
            NoteViewChanged();
        }

        // The renderer renders at this size from the next frame (an offscreen target on OpenGL, the CPU buffer's
        // size on the software renderer), so frames are neither cropped nor resampled; this also sets the camera's
        // aspect. Without a renderer only the aspect changes. The size is kept even when the renderer can't make
        // the target, so RenderFrame retries it (and answers Error until it works).
        auto &app = Application::GetInstance();
        auto &window = app.GetWindow();
        if (!window.GetRenderer())
        {
            app.OnWindowResize(_viewportWidth, _viewportHeight);
        }
        else if (!window.SetRenderSize(_viewportWidth, _viewportHeight))
        {
            BufferWriter response;
            WriteError(response, RenderTargetError(_viewportWidth, _viewportHeight));
            SendResponse(clientSocket, response.Release());
            return;
        }

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::NoteSceneChanged()
    {
        _overrideMarksValid = false; // the hierarchy's override marks are worked out again on the next read
        NoteViewChanged();
        // Reported: the lazy look at the scene (ObserveScene) mustn't count this change again, or the frame would be
        // two revisions on from the last, and frameChanged would announce a revision no frame has
        _frames.RecordScene(SceneManager::GetCurScene(), _sceneRevision);
    }

    void EditorServer::NoteViewChanged()
    {
        if (_frames.MarkChanged())
        {
            _events.Push("frameChanged", nlohmann::json{{"revision", _frames.Revision()}});
        }
    }

    void EditorServer::ObserveScene()
    {
        if (_frames.ObserveScene(SceneManager::GetCurScene(), _sceneRevision))
        {
            _events.Push("frameChanged", nlohmann::json{{"revision", _frames.Revision()}});
        }
    }

    std::expected<void, std::string> EditorServer::SetEditorCameraState(const EditorCameraState &camera)
    {
        EditorCameraCheck checked = CheckEditorCamera(camera);
        if (!checked.state)
        {
            return std::unexpected(std::move(checked.error));
        }
        // The camera it has already: no change, so no new frame
        if (*checked.state == _editorCamera)
        {
            return {};
        }
        _editorCamera = *checked.state;
        NoteViewChanged();
        return {};
    }

    namespace
    {
        std::expected<Animation::Animator *, std::string> FindAnimator(const std::string &entityId, const std::string &componentId)
        {
            const auto target = FindComponentTarget(entityId, componentId);
            if (!target)
            {
                return std::unexpected(target.error());
            }
            auto *const animator = dynamic_cast<Animation::Animator *>(target->component);
            if (animator == nullptr)
            {
                return std::unexpected(std::format("Component {} is a {}, not an Animator", EditorServer::SanitizeForLog(componentId),
                                                   EditorServer::SanitizeForLog(target->component->GetTypeName())));
            }
            return animator;
        }

        /// The Animator's clip of that name, as Animator::Play finds it; null when it has none
        const Animation::AnimationClip *FindClip(const Animation::Animator &animator, const std::string &name)
        {
            for (const std::shared_ptr<Animation::AnimationClip> &clip : animator.GetClips())
            {
                if (clip && clip->GetName() == name)
                {
                    return clip.get();
                }
            }
            return nullptr;
        }
    }

    bool EditorServer::RenderEditorView(std::string &error)
    {
        auto &app = Application::GetInstance();
        auto &window = app.GetWindow();

        auto *renderer = window.GetRenderer();
        if (!renderer)
        {
            error = "No renderer available (see GetEngineHealth)";
            return false;
        }
        // As RenderFrame: the viewport size, retried when the renderer failed to make it before
        if (!window.SetRenderSize(_viewportWidth, _viewportHeight))
        {
            error = RenderTargetError(_viewportWidth, _viewportHeight);
            return false;
        }

        // The open scene, drawn from the editor camera (not the scene's, nor the game's main camera), without simulating
        const Camera camera = _editorCamera.ToCamera(GetViewportAspect());
        struct RestoreWireframe
        {
            Renderer::Common::IRenderer *renderer;
            ~RestoreWireframe() { renderer->SetWireframe(false); }
        } restoreWireframe{renderer};
        renderer->SetWireframe(_editorWireframe);
        // The clip that is previewed, for this picture alone: the objects are back before anything else looks at them
        std::optional<Animation::PreviewPose> pose;
        const Scene *posed = nullptr;
        if (_animationPreview)
        {
            const auto target = FindComponentTarget(_animationPreview->entityId, _animationPreview->componentId);
            const auto *const animator = target ? dynamic_cast<const Animation::Animator *>(target->component) : nullptr;
            const Animation::AnimationClip *const clip = animator ? FindClip(*animator, _animationPreview->clip) : nullptr;
            if (clip != nullptr)
            {
                pose.emplace(*target->entity, *clip, _animationPreview->time);
                posed = target->entity->GetScene();
            }
        }
        // The screen-space canvases, in the world, laid out for the size the client named, else the viewport's
        const Vector2i overlayInWorld = EditorUISize();
        if (_stage != nullptr)
        {
            // The prefab stage: alone with a default light (Isolated), or in front of the parked scene, dimmed, with the
            // instance it stands for hidden (In Scene)
            EditorStageView view;
            if (_stage->mode == PrefabStageMode::Context)
            {
                view.backdrop = _stage->parkedScene.get();
                view.hiddenBackdropObject = StageAnchor();
            }
            else
            {
                view.defaultLight = true;
            }
            view.overlayInWorld = overlayInWorld;
            app.RenderEditorFrame(camera, view);
        }
        else
        {
            app.RenderEditorFrame(camera, overlayInWorld);
        }
        ReadFrame(*renderer, _viewportWidth, _viewportHeight, _frameBuffer);
        if (pose)
        {
            // The drawn skinned meshes go back as well: picking and the selection's bounds read them
            pose.reset();
            if (posed != nullptr)
            {
                posed->PoseSkinnedMeshes();
            }
        }

        _frames.MarkRendered();
        ++_editorFramesRendered;
        return true;
    }

    void EditorServer::HandleRenderFrameIfChanged(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const RenderFrameIfChangedCmd cmd = RenderFrameIfChangedCmd::Deserialize(reader);

        if (_playMode)
        {
            // The game changes every frame and its picture has no revision (and the editor view's render would move the
            // game's clock): a play viewport draws with RenderFrame
            SendError(clientSocket, "A play host draws the running game with RenderFrame, not the editor view");
            return;
        }

        // A scene change no handler reported still moves the revision on
        ObserveScene();

        BufferWriter response;
        const auto width = static_cast<uint32_t>(_viewportWidth);
        const auto height = static_cast<uint32_t>(_viewportHeight);
        if (_frames.IsCurrent(cmd.sinceRevision))
        {
            // The client holds the current picture: nothing is rendered, copied or logged
            WriteFrameUpdate(response, _frames.Revision(), false, width, height, {});
            SendResponse(clientSocket, response.Release());
            return;
        }

        // Another client may have asked for this picture already: it is still in the buffer unless RenderFrame (the game
        // camera's picture) has used the buffer since
        if (!_frames.HasCurrentFrame())
        {
            std::string error;
            if (!RenderEditorView(error))
            {
                // The client was told a frame was waiting and none came: the next change must tell it again
                _frames.RearmAnnouncement();
                SendError(clientSocket, error);
                return;
            }
        }
        WriteFrameUpdate(response, _frames.Revision(), true, width, height, _frameBuffer);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetEditorCamera(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetEditorCameraCmd cmd = SetEditorCameraCmd::Deserialize(reader);

        EditorCameraState camera;
        camera.position = cmd.position;
        camera.rotation = cmd.rotation;
        camera.fovY = cmd.fovY;
        camera.orthographic = cmd.orthographic;
        camera.orthoSize = cmd.orthoSize;
        camera.nearPlane = cmd.nearPlane;
        camera.farPlane = cmd.farPlane;

        // Never logs, not even a refusal's reason: the Error response carries it (a polled-rate command)
        if (const auto set = SetEditorCameraState(camera); !set)
        {
            SendError(clientSocket, set.error());
            return;
        }
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetEditorViewOptions(int clientSocket, const std::vector<uint8_t> &payload)
    {
        if (_playMode)
        {
            SendError(clientSocket, "Editor view options are unavailable in a play host");
            return;
        }
        BufferReader reader(payload);
        const auto cmd = SetEditorViewOptionsCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        if ((cmd.uiWidth == 0) != (cmd.uiHeight == 0))
        {
            SendError(clientSocket, "uiWidth and uiHeight must both be 0 or both be set");
            return;
        }
        if (cmd.uiWidth > SetEditorViewOptionsCmd::MaxUISize || cmd.uiHeight > SetEditorViewOptionsCmd::MaxUISize)
        {
            SendError(clientSocket, "uiWidth and uiHeight must be at most 16384");
            return;
        }
        if (cmd.wireframe != _editorWireframe || cmd.ui != _editorUI || cmd.uiWidth != _editorUIWidth ||
            cmd.uiHeight != _editorUIHeight)
        {
            _editorWireframe = cmd.wireframe;
            _editorUI = cmd.ui;
            _editorUIWidth = cmd.uiWidth;
            _editorUIHeight = cmd.uiHeight;
            NoteViewChanged();
        }
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleCheckLuaSyntax(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const auto cmd = CheckLuaSyntaxCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        const auto result = Tooling::CheckLuaSyntax(cmd.text, cmd.chunkName);
        if (!result)
        {
            SendError(clientSocket, result.error());
            return;
        }
        BufferWriter response;
        WriteLuaSyntax(response, *result);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetAssetPreview(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const auto cmd = GetAssetPreviewCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        auto &loader = IO::ResourceLoader::Instance();
        const IO::AssetMetadata *meta = nullptr;
        if (cmd.uuidOrPath.starts_with("res://"))
        {
            const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.uuidOrPath);
            if (!resolved)
            {
                SendError(clientSocket, resolved.error());
                return;
            }
            meta = loader.GetMetadata(resolved->resourcePath);
        }
        else if (const auto uuid = Math::UUID::FromString(cmd.uuidOrPath))
            meta = loader.GetMetadata(*uuid);
        if (!meta)
        {
            SendError(clientSocket, "Expected an indexed top-level asset UUID or res:// path");
            return;
        }
        // Resolve UUID lookups too: never trust an index entry to authorize a file outside assets.
        const auto resolved = ResolveAssetPath(_project->root / "assets", meta->resourcePath.ToString());
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        std::error_code fileError;
        const auto modified = std::filesystem::last_write_time(resolved->file, fileError);
        if (fileError)
        {
            SendError(clientSocket, "Could not read preview asset modification time");
            return;
        }
        auto preview = Tooling::BuildAssetPreview(resolved->file, meta->resourceType, cmd.maxSize);
        if (!preview)
        {
            SendError(clientSocket, preview.error());
            return;
        }
        const auto after = std::filesystem::last_write_time(resolved->file, fileError);
        if (fileError || after != modified)
        {
            SendError(clientSocket, "Asset changed while generating its preview; retry");
            return;
        }
        preview->info["uuid"] = meta->uuid.ToString();
        preview->info["path"] = meta->resourcePath.ToString();
        const auto milliseconds = std::chrono::floor<std::chrono::milliseconds>(
            std::chrono::clock_cast<std::chrono::system_clock>(modified)).time_since_epoch().count();
        preview->info["modified"] = milliseconds > 0 ? static_cast<std::uint64_t>(milliseconds) : 0u;
        BufferWriter response;
        WriteAssetPreview(response, preview->info, preview->pixels);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetEditorCamera(int clientSocket)
    {
        const Camera camera = _editorCamera.ToCamera(GetViewportAspect());
        BufferWriter response;
        WriteEditorCamera(response, _editorCamera.position, _editorCamera.rotation, _editorCamera.fovY,
                          _editorCamera.orthographic, _editorCamera.orthoSize, _editorCamera.nearPlane,
                          _editorCamera.farPlane, camera.GetViewMatrix(), camera.GetProjectionMatrix());
        SendResponse(clientSocket, response.Release());
    }

    Vector2i EditorServer::EditorUISize() const
    {
        if (!_editorUI)
        {
            return Vector2i{0, 0};
        }
        return _editorUIWidth > 0 ? Vector2i{static_cast<int>(_editorUIWidth), static_cast<int>(_editorUIHeight)}
                                  : Vector2i{static_cast<int>(_viewportWidth), static_cast<int>(_viewportHeight)};
    }

    std::optional<Math::Ray> EditorServer::EditorViewRay(const float x, const float y,
                                                         Picking::PickOptions &options) const
    {
        // A point outside the viewport is over nothing (the same rule as the UI's window hit test)
        if (!(x >= 0.0f && y >= 0.0f && x < static_cast<float>(_viewportWidth) &&
              y < static_cast<float>(_viewportHeight)))
        {
            return std::nullopt;
        }
        // The ray the editor view's frames are seen through: the same camera, at the viewport size
        const Camera camera = _editorCamera.ToCamera(GetViewportAspect());
        float nearToFar = 0.0f;
        const Math::Ray ray =
            camera.ScreenPointToRay(Math::Vector2{x, y}, Vector2i{_viewportWidth, _viewportHeight}, &nearToFar);
        if (std::isfinite(nearToFar) && nearToFar > 0.0f)
        {
            options.maxDistance = nearToFar; // nothing beyond the far plane is drawn
        }
        // The game's UI, where the editor view draws it (since 1.47.0)
        options.overlayInWorld = EditorUISize();
        return ray;
    }

    void EditorServer::HandlePickEntity(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const PickEntityCmd cmd = PickEntityCmd::Deserialize(reader);

        // Never logs (a polled-rate command): a refusal is the Error response
        if (!std::isfinite(cmd.x) || !std::isfinite(cmd.y))
        {
            SendError(clientSocket, "x and y must be finite numbers");
            return;
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }

        std::string entityId;
        Math::Vector3 point{0.0f, 0.0f, 0.0f};
        float distance = 0.0f;
        Math::Vector3 normal{0.0f, 0.0f, 0.0f}; // since 1.27.0: zero for a miss
        Picking::PickOptions options;
        options.includeInactive = cmd.includeInactive;
        if (const std::optional<Math::Ray> ray = EditorViewRay(cmd.x, cmd.y, options))
        {
            const Picking::PickHit hit = Picking::PickGameObject(*scene, *ray, options);
            if (hit.gameObject != nullptr)
            {
                entityId = hit.gameObject->GetUUID().ToString();
                point = hit.point;
                distance = hit.distance;
                normal = hit.normal;
            }
        }

        BufferWriter response;
        WritePickResult(response, entityId, point, distance, normal);
        SendResponse(clientSocket, response.Release());
    }

    static_assert(PickEntitiesCmd::MaxHits == Picking::MaxPickHits, "PickEntities answers what PickGameObjects finds");

    void EditorServer::HandlePickEntities(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const PickEntitiesCmd cmd = PickEntitiesCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }

        // Never logs (a polled-rate command): a refusal is the Error response
        if (!std::isfinite(cmd.x) || !std::isfinite(cmd.y))
        {
            SendError(clientSocket, "x and y must be finite numbers");
            return;
        }
        if (cmd.maxHits == 0)
        {
            SendError(clientSocket, "maxHits must be at least 1");
            return;
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }

        nlohmann::json hits = nlohmann::json::array();
        Picking::PickOptions options;
        options.includeInactive = cmd.includeInactive;
        if (const std::optional<Math::Ray> ray = EditorViewRay(cmd.x, cmd.y, options))
        {
            const std::size_t most = std::min<std::size_t>(cmd.maxHits, PickEntitiesCmd::MaxHits);
            for (const Picking::PickHit &hit : Picking::PickGameObjects(*scene, *ray, most, options))
            {
                hits.push_back(nlohmann::json{{"entityId", hit.gameObject->GetUUID().ToString()},
                                              {"point", Vec3Json(hit.point)},
                                              {"distance", hit.distance},
                                              {"normal", Vec3Json(hit.normal)}});
            }
        }

        BufferWriter response;
        WritePickResults(response, hits);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetEntityBounds(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetEntityBoundsCmd cmd = GetEntityBoundsCmd::Deserialize(reader);

        // Never logs (a polled-rate command): a refusal is the Error response
        if (!cmd.entityIds.is_array())
        {
            SendError(clientSocket, "entityIds must be a JSON array of UUID strings");
            return;
        }
        if (cmd.entityIds.size() > MaxBoundsEntityIds)
        {
            SendError(clientSocket, std::format("entityIds has {} ids; at most {} are answered at once",
                                                cmd.entityIds.size(), MaxBoundsEntityIds));
            return;
        }
        for (const nlohmann::json &id : cmd.entityIds)
        {
            if (!id.is_string())
            {
                SendError(clientSocket, "entityIds must be a JSON array of UUID strings");
                return;
            }
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }

        nlohmann::json bounds = nlohmann::json::array();
        std::unordered_set<std::string> answered;
        // One layout per canvas for the whole request, not one per id; the game's UI where the editor view draws it
        Picking::LayoutCache layouts(*scene, EditorUISize());
        for (const nlohmann::json &id : cmd.entityIds)
        {
            // An id that names no object (a stale one) is left out
            const std::shared_ptr<GameObject> entity = FindEntity(*scene, id.get<std::string>());
            if (entity == nullptr)
            {
                continue;
            }
            std::string canonical = entity->GetUUID().ToString();
            if (!answered.insert(canonical).second)
            {
                continue;
            }
            if (const std::optional<BoundingBox> box = Picking::GetGameObjectBounds(*entity, layouts))
            {
                bounds.push_back(nlohmann::json{{"id", std::move(canonical)}, {"min", Vec3Json(box->min)},
                                                {"max", Vec3Json(box->max)}});
            }
        }

        BufferWriter response;
        WriteBounds(response, bounds);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetCameraPosition(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        auto cmd = SetCameraPositionCmd::Deserialize(reader);

        auto *camera = Application::GetInstance().GetMainCamera();
        if (camera)
            camera->SetPosition({cmd.x, cmd.y, cmd.z});

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleGetCameraPosition(int clientSocket)
    {
        auto *camera = Application::GetInstance().GetMainCamera();

        BufferWriter response;
        if (camera)
        {
            auto pos = camera->GetPosition();
            WriteCameraPosition(response, pos[0], pos[1], pos[2]);
        }
        else
        {
            WriteError(response, "No camera");
        }

        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleCreateScene(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        auto cmd = CreateSceneCmd::Deserialize(reader);

        BufferWriter response;

        // AddScene replaces a stored scene with the same name, which would wipe that scene's data
        if (SceneManager::HasScene(cmd.name))
        {
            WriteError(response, "Scene already exists: " + cmd.name);
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        try
        {
            auto newScene = Scene::Create(cmd.name);

            // Serialize it before moving
            nlohmann::json sceneJson = newScene->Serialize();
            std::string sceneJsonString = sceneJson.dump();

            SceneManager::AddScene(std::move(newScene), false);

            WriteSceneData(response, sceneJsonString);
            ServerLog::PublicInfo("Created scene: " + SanitizeForLog(cmd.name));
        }
        catch (const std::exception &e)
        {
            // Failure logs the detail at Admin sensitivity (ServerLog::Warn) and tells a remote client the reason
            WriteError(response, ClientText::Failure("Failed to create scene", "the scene could not be created", e.what()));
        }

        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleLoadScene(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const std::string sceneJsonString = LoadSceneCmd::Deserialize(reader).sceneJson;

        ServerLog::Info("Loading scene from scene data: " + SanitizeForLog(sceneJsonString, 200));

        // Nesting is checked before the parse: a scene nested 100 000 deep would overflow the stack of the walks over
        // it. Nothing has changed yet, so the open scene stays as it was.
        if (JsonLimits::SceneJsonTooDeep(sceneJsonString))
        {
            BufferWriter response;
            WriteError(response, "The scene passed was refused: " + JsonLimits::SceneJsonTooDeepMessage());
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        // Non-throwing parse: the JSON comes from the client
        nlohmann::json sceneJson = nlohmann::json::parse(sceneJsonString, nullptr, false);
        if (sceneJson.is_discarded())
        {
            BufferWriter response;
            WriteError(response, "The scene passed is not valid JSON");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        auto scene = Scene::FromJSON(sceneJson, true);
        if (scene == nullptr)
        {
            BufferWriter response;
            WriteError(response, "The scene passed was invalid or corrupt");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        // The scene that was open is left: what it hadn't saved is dropped, and so is its autosave
        DiscardWrittenAutosave();

        // The scene is built once, above: that instance (validated by being built) is stored, replacing the stored scene of
        // its name if there is one, and loaded as it is. It used to be built again to store it, and again when it loaded
        // (a script's top-level code ran each time).
        SceneManager::AddScene(std::move(scene), true);
        SceneManager::ProcessAnyPendingSceneChange();

        // The scene came from the client, not a file: it has none (until SaveSceneToFile names one), and it is
        // unsaved
        _openScenePath.clear();
        _openScene = SceneManager::GetCurScene();
        if (SceneManager::GetCurScene() != nullptr)
        {
            // Opened for editing, like every scene this host loads
            SceneManager::GetCurScene()->SetEditMode(true);
        }
        MarkSceneChanged({}, true);
        // Another scene: nothing done to the last can be undone, and no state of this one is saved
        _history.Clear();
        _animationPreview.reset();
        ResetAutosaveState();
        PushHistoryChanged();

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleSaveScene(int clientSocket)
    {
        BufferWriter response;

        if (SceneManager::GetCurScene() == nullptr)
        {
            ServerLog::Warn("No scene loaded to save");
            WriteError(response, "No scene loaded");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});

            return;
        }
        nlohmann::json sceneJson = SceneManager::GetCurSceneRef().Serialize();
        SceneManager::UpdateScene(SceneManager::GetCurSceneIndex(), sceneJson);

        // dump(): passing the json itself converted it to a string, which throws for an object. Without recursion, as
        // the scene can nest as deep as its cap.
        WriteSceneData(response, JsonLimits::IterativeDump(sceneJson));
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleDeleteScene(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        auto cmd = DeleteSceneCmd::Deserialize(reader);

        BufferWriter response;

        try
        {
            // The name comes from the client: only ever delete a scene file inside the scenes directory.
            // Checking then removing is racy, but exploiting that needs local write access to scenes/,
            // which is accepted for a dev tool.
            const auto sceneFile = ResolveSceneFile(_scenesDirectory, cmd.sceneName);
            const Scene *loadedScene = SceneManager::GetCurScene();
            if (_scenesDirectory.empty())
            {
                WriteError(response, "No scenes directory configured (start the host with --project)");
            }
            else if (!sceneFile.has_value())
            {
                ServerLog::Warn("Rejected DeleteScene outside the scenes directory: " + SanitizeForLog(cmd.sceneName));
                WriteError(response, "Not a scene file in the project's scenes directory: " + cmd.sceneName);
            }
            else if (loadedScene != nullptr && sceneFile->stem() == std::filesystem::path(loadedScene->sceneName))
            {
                // As SceneManager::DeleteScene refuses to delete the loaded scene
                WriteError(response, "Can't delete the loaded scene's file: " + cmd.sceneName);
            }
            else if (std::filesystem::is_regular_file(*sceneFile))
            {
                // Logged with the client's (UTF-8) name, before removing: converting the path back to a
                // narrow string can throw for names the code page can't represent.
                // Only the file is removed. Scenes in SceneManager aren't tied to files (the editor loads
                // them by sending JSON), so a stored scene that happens to share the name is left alone.
                ServerLog::Info("Deleting scene file: " + SanitizeForLog(cmd.sceneName));
                std::filesystem::remove(*sceneFile);
                WriteOk(response);
            }
            else
            {
                WriteError(response, "Scene file not found: " + cmd.sceneName);
            }
        }
        catch (const std::exception &e)
        {
            WriteError(response, ClientText::Failure("Failed to delete scene", "the file could not be deleted", e.what()));
        }

        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleGetCurrentScene(int clientSocket)
    {
        BufferWriter response;

        if (SceneManager::GetCurScene() == nullptr)
        {
            WriteError(response, "No scene loaded");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        try
        {
            Scene &scene = SceneManager::GetCurSceneRef();
            nlohmann::json sceneJson = scene.Serialize();

            WriteSceneData(response, JsonLimits::IterativeDump(sceneJson)); // the scene can nest as deep as its cap
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
        }
        catch (const std::exception &e)
        {
            // Failure logs the detail at Admin sensitivity (ServerLog::Warn) and tells a remote client the reason
            WriteError(response, ClientText::Failure("Failed to get current scene", "the scene could not be read", e.what()));
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
        }
    }

    void EditorServer::HandleCreateEntity(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        auto cmd = CreateEntityCmd::Deserialize(reader);

        BufferWriter response;

        // Create entity in current scene
        if (SceneManager::GetCurScene() != nullptr)
        {
            auto gameObject = GameObject::Create(cmd.name);
            SceneManager::GetCurSceneRef().AddRootGameObject(gameObject);
            MarkSceneChanged({gameObject->GetUUID().ToString()});
            RecordEdit(Labelled("Create", gameObject->GetName()), CreatedOp(*gameObject));
            WriteEntityCreated(response, gameObject->GetUUID().ToString());
        }
        else
        {
            ServerLog::Warn("No scene present");
            WriteError(response, "No scene present");
        }

        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleDestroyEntity(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const std::string entityId = DestroyEntityCmd::Deserialize(reader).entityId;

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            BufferWriter response;
            WriteError(response, "No scene loaded");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        bool entityDestroyed = false;
        if (const auto uuid = Math::UUID::FromString(entityId); uuid.has_value())
        {
            if (const auto foundGameObject = scene->FindGameObjectByUUID(uuid.value()))
            {
                // A real destroy (OnDisable/OnDestroy, children, components), not just detaching the root.
                // The editor host never runs game frames, so the end-of-frame teardown is run here instead;
                // it flushes every queued destroy in the scene and runs component (incl. Lua) callbacks.
                // If a callback throws, ExecuteCommand reports it as an Error (some objects may then stay
                // marked but unpurged) and later commands keep working.
                // Its whole subtree goes with it: the ids a client drops
                std::vector<std::string> destroyedIds = SubtreeIds(*foundGameObject);
                // What undoing needs: the scene as it is, since destroying leaves references elsewhere dangling, and
                // putting the objects back alone wouldn't point them at their targets again (a load does, by UUID)
                std::shared_ptr<const std::string> snapshot;
                if (scene->IsEditMode())
                {
                    snapshot = std::make_shared<const std::string>(SnapshotScene(*scene));
                    if (_history.InGroup() && _history.GroupBytes() > 0 && _history.GroupBytes() + snapshot->size() > _history.GetMaxBytes())
                    {
                        SendError(clientSocket, "The open edit group already holds too much to undo: end it first");
                        return;
                    }
                }
                const std::string destroyedId = foundGameObject->GetUUID().ToString();
                const std::string label = Labelled("Delete", foundGameObject->GetName());
                if (scene->DestroyGameObject(foundGameObject))
                {
                    // Marked first: a callback that throws still leaves the scene changed
                    MarkSceneChanged(destroyedIds);
                    if (scene->IsEditMode())
                    {
                        // The objects are still there until they are purged: nothing may point at them afterwards.
                        // The holders of those references changed too: a second event lists them.
                        std::vector<std::string> holders = ForgetDestroyed(*scene, *foundGameObject);
                        const std::unordered_set<std::string> listed(destroyedIds.begin(), destroyedIds.end());
                        std::erase_if(holders, [&listed](const std::string &id) { return listed.contains(id); });
                        if (!holders.empty())
                        {
                            PushSceneChanged(std::move(holders));
                        }
                    }
                    entityDestroyed = true;

                    // Recorded before the purge, which can throw (a callback): the scene has changed either way. The
                    // autosave it makes due is written once the command is over (ExecuteCommand), objects purged.
                    if (snapshot != nullptr)
                    {
                        EditOp op;
                        op.undo = [this, snapshot]() -> EditOutcome { return RestoreSceneSnapshot(*snapshot); };
                        op.redo = [destroyedId]() -> EditOutcome { return DestroySubtree(destroyedId); };
                        op.undoBytes = snapshot->size();
                        RecordEdit(label, std::move(op));
                    }
                    scene->ProcessDestroyed();
                }
            }
        }

        BufferWriter response;
        if (entityDestroyed)
        {
            WriteOk(response);
        }
        else
        {
            WriteError(response, "No game object found with entity id " + entityId);
        }
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleSetEntityTransform(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        auto cmd = SetEntityTransformCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            BufferWriter response;
            WriteError(response, "No scene loaded");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        // Apply transform to entity
        bool applied = false;
        if (const std::shared_ptr<GameObject> target = FindEntity(*scene, cmd.entityId);
            target != nullptr && RefuseLockedStageRoot(clientSocket, *target))
        {
            return;
        }
        if (auto uuid = Math::UUID::FromString(cmd.entityId); uuid.has_value())
        {
            auto entity = scene->FindGameObjectByUUID(uuid.value());
            if (entity != nullptr && entity->HasPositionable())
            {
                const LocalTransformState before = LocalTransformOf(*entity);
                entity->GetPositionable()->SetPositionAndRotation(
                    cmd.position,
                    Math::Quaternion::FromEulerAngles(cmd.rotation)
                );
                entity->GetPositionable()->SetScale(cmd.scale);
                applied = true;
                // The same transform again changes nothing: no revision, no step (as SetLocalTransform)
                if (const LocalTransformState after = LocalTransformOf(*entity); !after.SameAs(before))
                {
                    // The children's world matrices moved with it
                    MarkSceneChanged(SubtreeIds(*entity));
                    RecordEdit(Labelled("Transform", entity->GetName()),
                               TransformOp(entity->GetUUID().ToString(), before, after));
                }
            }
        }

        BufferWriter response;
        if (applied)
            WriteOk(response);
        else
            WriteError(response, "Entity not found (or has no transform): " + cmd.entityId);
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleGetAllEntities(int clientSocket)
    {
        BufferWriter response;

        // No scene: an empty list
        std::vector<EntityInfo> entities;
        if (SceneManager::GetCurScene() != nullptr)
        {
            for (const auto &go : SceneManager::GetCurSceneRef().GetAllGameObjects())
            {
                entities.push_back({go->GetUUID().ToString(), go->GetName()});
            }
        }

        WriteEntityList(response, entities);
        SendResponse(clientSocket, response.Release());
    }

    // ==================== Play mode (#82, E9) ====================

    namespace
    {
        constexpr const char *NotAPlayHostError =
            "Not a play host: start the host with --play <snapshot file> (WritePlaySnapshot writes one)";

        /// One SendInput event, checked
        struct InputAction
        {
            enum class Kind
            {
                Key,
                MouseButton,
                Pointer,
                Scroll,
                ReleaseAll
            };
            Kind kind = Kind::ReleaseAll;
            Input::Key key = Input::Key::Unknown;
            Input::MouseButton button = Input::MouseButton::Left;
            bool down = false;
            float x = 0.0f;
            float y = 0.0f;
        };

        /// A number member of an event: present, a JSON number, and finite
        std::optional<float> FiniteNumber(const nlohmann::json &event, const char *member)
        {
            const auto found = event.find(member);
            if (found == event.end() || !found->is_number())
            {
                return std::nullopt;
            }
            const double value = found->get<double>();
            if (!std::isfinite(value) || std::abs(value) > 1.0e9)
            {
                return std::nullopt;
            }
            return static_cast<float>(value);
        }

        /// SendInput's whole batch, checked before anything is applied; an Error message names the event
        std::expected<std::vector<InputAction>, std::string> ParseInputEvents(const nlohmann::json &events)
        {
            if (!events.is_array())
            {
                return std::unexpected("events must be a JSON array of InputEvent objects");
            }
            if (events.size() > EditorServer::MaxInputEvents)
            {
                return std::unexpected(std::format("At most {} input events at once, not {}",
                                                   EditorServer::MaxInputEvents, events.size()));
            }

            std::vector<InputAction> actions;
            actions.reserve(events.size());
            for (std::size_t i = 0; i < events.size(); ++i)
            {
                const nlohmann::json &event = events[i];
                const auto bad = [i](const std::string &why)
                {
                    return std::unexpected(std::format("events[{}]: {}", i, why));
                };
                if (!event.is_object() || !event.contains("type") || !event.at("type").is_string())
                {
                    return bad("not an object with a string \"type\"");
                }
                const std::string type = event.at("type").get<std::string>();
                InputAction action;
                if (type == "key" || type == "mouseButton")
                {
                    const bool isKey = type == "key";
                    const char *nameMember = isKey ? "key" : "button";
                    if (!event.contains(nameMember) || !event.at(nameMember).is_string())
                    {
                        return bad(std::format("{} needs a string \"{}\"", type, nameMember));
                    }
                    if (!event.contains("down") || !event.at("down").is_boolean())
                    {
                        return bad(type + " needs a boolean \"down\"");
                    }
                    const std::string name = event.at(nameMember).get<std::string>();
                    action.down = event.at("down").get<bool>();
                    if (isKey)
                    {
                        action.kind = InputAction::Kind::Key;
                        action.key = event.at(nameMember).get<Input::Key>();
                        // An unknown name reads as the enum's first entry: only a name that comes back is a key
                        if (action.key == Input::Key::Unknown || nlohmann::json(action.key).get<std::string>() != name)
                        {
                            return bad("unknown key \"" + EditorServer::SanitizeForLog(name) + "\"");
                        }
                    }
                    else
                    {
                        action.kind = InputAction::Kind::MouseButton;
                        action.button = event.at(nameMember).get<Input::MouseButton>();
                        if (nlohmann::json(action.button).get<std::string>() != name)
                        {
                            return bad("unknown mouse button \"" + EditorServer::SanitizeForLog(name) + "\"");
                        }
                    }
                }
                else if (type == "pointer" || type == "scroll")
                {
                    const std::optional<float> x = FiniteNumber(event, "x");
                    const std::optional<float> y = FiniteNumber(event, "y");
                    if (!x || !y)
                    {
                        return bad(type + " needs finite numbers \"x\" and \"y\"");
                    }
                    action.kind = type == "pointer" ? InputAction::Kind::Pointer : InputAction::Kind::Scroll;
                    action.x = *x;
                    action.y = *y;
                }
                else if (type == "releaseAll")
                {
                    action.kind = InputAction::Kind::ReleaseAll;
                }
                else
                {
                    return bad("unknown type \"" + EditorServer::SanitizeForLog(type) + "\"");
                }
                actions.push_back(action);
            }
            return actions;
        }

        /// 32-bit FNV-1a of text, as 8 hex digits: the same on every platform, unlike std::hash
        std::string ShortHash(std::string_view text)
        {
            uint32_t hash = 2166136261u;
            for (const char c : text)
            {
                hash ^= static_cast<unsigned char>(c);
                hash *= 16777619u;
            }
            return std::format("{:08x}", hash);
        }

        /// A scene's name as a file name: letters, digits, dot, dash, underscore and space stay, the rest becomes '_'.
        /// A name Windows reserves for a device (CON, NUL, COM1...), with or without an extension, gets a '_' in front.
        std::string SafeSnapshotName(std::string_view name)
        {
            std::string safe;
            for (const char c : name)
            {
                const bool keep = std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '.' || c == '-' ||
                                  c == '_' || c == ' ';
                safe.push_back(keep ? c : '_');
                if (safe.size() >= 80)
                {
                    break;
                }
            }
            // No leading or trailing dots and spaces (Windows strips them), and not empty
            while (!safe.empty() && (safe.back() == '.' || safe.back() == ' '))
            {
                safe.pop_back();
            }
            while (!safe.empty() && (safe.front() == '.' || safe.front() == ' '))
            {
                safe.erase(safe.begin());
            }
            if (safe.empty())
            {
                return "scene";
            }
            std::string base = safe.substr(0, safe.find('.'));
            while (!base.empty() && base.back() == ' ')
            {
                base.pop_back();
            }
            for (char &c : base)
            {
                c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
            const bool numbered = base.size() == 4 && base[3] >= '1' && base[3] <= '9' &&
                                  (base.starts_with("COM") || base.starts_with("LPT"));
            if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" || numbered)
            {
                safe.insert(safe.begin(), '_');
            }
            return safe;
        }
    }

    bool EditorServer::IsEditOnlyCommand(const uint8_t commandType)
    {
        switch (static_cast<CommandType>(commandType))
        {
        case CommandType::OpenScene:
        case CommandType::NewScene:
        case CommandType::SaveSceneToFile:
        case CommandType::DeleteScene:
        case CommandType::SetProjectSettings:
        case CommandType::SetStartupScene:
        // 1.29.0's: it saves project.n2proj too
        case CommandType::SetBuildTargets:
        case CommandType::SetBuildSettings:
        case CommandType::RestoreAutosave:
        case CommandType::DiscardAutosave:
        case CommandType::FlushAutosave:
        case CommandType::LoadScene:
        // E8's: they write files under assets/ or .import/
        case CommandType::SetImportSettings:
        case CommandType::WriteTextAsset:
        case CommandType::CreateScriptAsset:
        case CommandType::CreateFolder:
        // 1.24.0's: it moves files under assets/ and their .meta files under .import/
        case CommandType::MoveAsset:
        // EN3's: they write a .prefab file (InstantiatePrefab only reads one, and UnpackPrefab touches the scene alone)
        case CommandType::CreatePrefab:
        case CommandType::ApplyPrefab:
        // 1.49.0's: it writes a .navmesh file (GetNavMesh only reads)
        case CommandType::BakeNavMesh:
        // 1.34.0's: it writes .prefab files, as ApplyPrefab
        case CommandType::ApplyPrefabOverrides:
        // J9's: it saves project.n2proj, as SetProjectSettings does (GetPhysicsBackends only reads)
        case CommandType::SetPhysicsBackend:
        // B11's: it saves project.n2proj too (GetNetworkSettings and GetNetworkValidation only read)
        case CommandType::SetNetworkSettings:
        // 1.26.0's: the prefab stage swaps the loaded scene and writes a .prefab file (a play host plays a snapshot; it
        // answers GetPrefabStage, a read, with {open: false})
        case CommandType::OpenPrefabStage:
        case CommandType::SetPrefabStageMode:
        case CommandType::SavePrefabStage:
        case CommandType::ClosePrefabStage:
        // Reloading runs the project's extension files again, and invoking runs one's code, which a play host (it plays a
        // snapshot, and runs no extension) never does
        case CommandType::ReloadEditorExtensions:
        case CommandType::InvokeMenuItem:
        case CommandType::InvokeInspectorAction:
        // 1.38.0's: a play host plays a snapshot of the project and never builds it
        case CommandType::BuildList:
        case CommandType::BuildDoctor:
        case CommandType::BuildStart:
        case CommandType::BuildCancel:
        case CommandType::GetBuildState:
        case CommandType::BuildArtifact:
        case CommandType::BuildFiles:
        case CommandType::BuildDelete:
        // 1.53.0's: a play host changes no project
        case CommandType::PluginStoreStart:
        case CommandType::GetPluginStore:
        // 1.43.0's: a play host serves no build, so there is no game to reach
        case CommandType::PortOpen:
        case CommandType::PortData:
        case CommandType::PortClose:
        // 1.44.0's: a play host starts no other play
        case CommandType::RemotePlayStart:
        case CommandType::RemotePlayStop:
        case CommandType::GetRemotePlay:
            return true;
        default:
            return false;
        }
    }

    std::expected<std::filesystem::path, std::string> EditorServer::WritePlaySnapshot(const std::string &scenePath)
    {
        if (_playMode)
        {
            return std::unexpected("A play host plays a snapshot; the host that edits writes them");
        }
        if (!_project)
        {
            return std::unexpected("No project: play snapshots go in the project's .n2 folder (start the host with --project)");
        }

        // The scene to play: the open one as it is in memory (no file read, so unsaved edits play), or another one's file
        bool useOpenScene = scenePath.empty();
        std::optional<ResolvedScenePath> resolved;
        if (!scenePath.empty())
        {
            auto checked = ResolveScenePath(_project->root / "assets", scenePath);
            if (!checked)
            {
                return std::unexpected(checked.error());
            }
            const std::string open = OpenScenePath();
            if (!open.empty() && checked->resourcePath.ToString() == open)
            {
                useOpenScene = true;
            }
            else
            {
                resolved = std::move(*checked);
            }
        }

        nlohmann::json sceneJson;
        std::string name;
        // What tells two scenes of one name apart: the scene's file (empty for one that has none)
        std::string sceneKey;
        if (useOpenScene)
        {
            const Scene *scene = SceneManager::GetCurScene();
            if (scene == nullptr)
            {
                return std::unexpected("No scene loaded");
            }
            sceneJson = scene->Serialize();
            // Links collapsed (prefab-nesting.md decision 5): the play host expands them as a player does
            CollapseForFile(sceneJson, "Play snapshot");
            name = scene->sceneName;
            sceneKey = OpenScenePath();
        }
        else
        {
            const std::string resourcePath = resolved->resourcePath.ToString();
            std::error_code error;
            if (!std::filesystem::is_regular_file(resolved->file, error))
            {
                return std::unexpected("Scene file not found: " + SanitizeForLog(resourcePath));
            }
            auto text = ReadTextFile(resolved->file);
            if (!text)
            {
                return std::unexpected("Couldn't read " + SanitizeForLog(resourcePath) + ": " + text.error());
            }
            if (JsonLimits::SceneJsonTooDeep(*text))
            {
                return std::unexpected(SanitizeForLog(resourcePath) + ": " + JsonLimits::SceneJsonTooDeepMessage());
            }
            sceneJson = nlohmann::json::parse(*text, nullptr, false);
            if (sceneJson.is_discarded())
            {
                return std::unexpected("Not valid JSON: " + SanitizeForLog(resourcePath));
            }
            // It must build as a scene (edit mode: built, never attached), or the play host would refuse it
            if (Scene::FromJSON(sceneJson, true) == nullptr)
            {
                return std::unexpected("Not a valid scene (see the log): " + SanitizeForLog(resourcePath));
            }
            name = resolved->resourcePath.GetStem();
            sceneKey = resolved->resourcePath.ToString();
        }

        const std::filesystem::path file = _project->root / ".n2" / "play" / (SafeSnapshotName(name) + "-" + ShortHash(sceneKey) + ".scene");
        std::error_code error;
        std::filesystem::create_directories(file.parent_path(), error);
        if (auto written = IO::WriteTextFileAtomically(file, SceneFileText(sceneJson)); !written)
        {
            return std::unexpected(
                ClientText::Failure("Couldn't write the play snapshot", "the file could not be written", written.error()));
        }
        return file;
    }

    void EditorServer::HandleWritePlaySnapshot(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const WritePlaySnapshotCmd cmd = WritePlaySnapshotCmd::Deserialize(reader);

        const auto written = WritePlaySnapshot(cmd.scenePath);
        if (!written)
        {
            // A request that does not validate (a path outside the project, no scene, a play host) runs no hook: the
            // unvalidated path of a client never reaches an extension or the warnings broadcast to the other clients
            SendError(clientSocket, written.error());
            return;
        }
        if (_extensions != nullptr)
        {
            // OnBeforePlay (E-X6): validation of a request that WritePlaySnapshot accepted, so the scene path is one it
            // resolved, run before the response (the launcher starts the play host only on it). Its warnings reach the
            // client as extensionOutput events; play is never blocked by it (decision D10), and a hook that fails changes
            // nothing here
            const std::string scene = cmd.scenePath.empty() ? OpenScenePath() : cmd.scenePath;
            (void)RunExtensionHook("OnBeforePlay", nlohmann::json{{"scene", SanitizeForLog(scene, 300)}});
        }
        ServerLog::Info("Wrote the play snapshot " + Utf8(*written));
        BufferWriter response;
        // The launcher that runs the play host is local and gets the path --play takes; a remote client gets it below the
        // project (.n2/play/<name>.scene)
        Protocol::WritePlaySnapshot(response, ClientPath(*written));
        SendResponse(clientSocket, response.Release());
    }

    std::expected<void, std::string> EditorServer::EnterPlayMode(const std::filesystem::path &snapshotFile)
    {
        if (_playMode)
        {
            return std::unexpected("This host is playing already");
        }
        auto text = ReadTextFile(snapshotFile);
        if (!text)
        {
            // The play host's own start-up (--play): the host's operator reads this, so it names the file
            return std::unexpected("can't read " + Utf8(snapshotFile) + ": " + text.error());
        }
        if (JsonLimits::SceneJsonTooDeep(*text))
        {
            return std::unexpected(Utf8(snapshotFile) + ": " + JsonLimits::SceneJsonTooDeepMessage());
        }
        const nlohmann::json sceneJson = nlohmann::json::parse(*text, nullptr, false);
        if (sceneJson.is_discarded())
        {
            return std::unexpected("Not valid JSON: " + Utf8(snapshotFile));
        }
        std::unique_ptr<Scene> scene = Scene::FromJSON(sceneJson, true);
        if (scene == nullptr)
        {
            return std::unexpected("Not a valid scene (see the log): " + Utf8(snapshotFile));
        }

        // Not edit mode: the components attach (OnAttach, Start) at the first game frame
        Scene *const playing = scene.get();
        SceneManager::AddScene(std::move(scene), true);
        SceneManager::ProcessAnyPendingSceneChange();
        if (SceneManager::GetCurScene() != playing)
        {
            return std::unexpected("The scene couldn't be loaded");
        }

        _playMode = true;
        _paused = false;
        _playFrame = 0;
        _openScene = playing;
        _openScenePath.clear();
        ++_sceneRevision;
        _savedRevision = _sceneRevision;
        NoteSceneChanged();
        PushSceneChanged({}, true);

        // The game's keys are what SendInput sets, never the window's; its clock starts now
        _keys.ReleaseAll();
        Input::KeySource::Set(&_keys);
        Application::GetInstance().ResetFrameClock();
        _watchAssets = false;

        ServerLog::Info(std::format("Playing scene '{}' from {}", playing->sceneName, Utf8(snapshotFile)));
        PushPlayState();
        return {};
    }

    void EditorServer::PushPlayState()
    {
        _events.Push("playState", nlohmann::json{{"state", _paused ? "Paused" : "Playing"}, {"frame", _playFrame}});
    }

    void EditorServer::SetPausedState(const bool paused)
    {
        if (paused == _paused)
        {
            return;
        }
        _paused = paused;
        if (!paused)
        {
            // The time spent paused isn't a frame
            Application::GetInstance().ResetFrameClock();
        }
        PushPlayState();
    }

    void EditorServer::RunGameFrame(const std::optional<double> deltaSeconds)
    {
        // The pointer and its buttons are what SendInput set: a window's own device is sampled over them otherwise
        if (Input::Mouse *mouse = Input::Mouse::Get())
        {
            uint32_t buttons = 0;
            for (int button = 0; button < Input::Mouse::ButtonCount; ++button)
            {
                if (_keys.IsMouseButtonDown(static_cast<Input::MouseButton>(button)))
                {
                    buttons |= Input::Mouse::ButtonBit(button);
                }
            }
            mouse->InjectPointer(_pointer ? *_pointer : mouse->GetPosition(), buttons);
        }

        TickOptions options;
        options.render = false; // frames are drawn when the client asks (RenderFrame)
        options.deltaSeconds = deltaSeconds;
        // The frame record is numbered as GetPlayState will count this frame
        Application::GetInstance().GetFrameStats().SetNextFrameNumber(_playFrame + 1);
        Application::GetInstance().Tick(options);
        ++_playFrame;
    }

    size_t EditorServer::RunPlayFrame(const std::chrono::milliseconds frameBudget)
    {
        ExpireEngineStats(std::chrono::steady_clock::now());
        if (!_playMode)
        {
            return ProcessCommands(frameBudget);
        }

        const auto start = std::chrono::steady_clock::now();
        if (_paused)
        {
            // No frame runs: the commands of a paused game are not piled on its last frame's record
            Application::GetInstance().GetFrameStats().CloseNewestFrame();
        }
        else
        {
            try
            {
                RunGameFrame(std::nullopt);
            }
            catch (const std::exception &e)
            {
                // Another frame would only throw the same way sixty times a second
                ServerLog::PublicError(std::string("A game frame failed, so the game is paused: ") + e.what());
                SetPausedState(true);
            }
        }

        if (_playFrameHook)
        {
            _playFrameHook();
        }

        const auto deadline = start + frameBudget;
        size_t processed = 0;
        do
        {
            const auto now = std::chrono::steady_clock::now();
            // Rounded up: a fraction of a millisecond left must wait, not spin
            const auto remaining = now < deadline ? std::chrono::ceil<std::chrono::milliseconds>(deadline - now)
                                                  : std::chrono::milliseconds::zero();
            processed += ProcessCommands(remaining);
        } while (std::chrono::steady_clock::now() < deadline);
        return processed;
    }

    void EditorServer::HandleSetPaused(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetPausedCmd cmd = SetPausedCmd::Deserialize(reader);
        if (!_playMode)
        {
            SendError(clientSocket, NotAPlayHostError);
            return;
        }
        SetPausedState(cmd.paused);
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleStep(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const StepCmd cmd = StepCmd::Deserialize(reader);
        if (!_playMode)
        {
            SendError(clientSocket, NotAPlayHostError);
            return;
        }
        if (!_paused)
        {
            SendError(clientSocket, "Step runs frames of a paused game: pause it first (SetPaused)");
            return;
        }
        if (cmd.frames < 1 || cmd.frames > MaxStepFrames)
        {
            SendError(clientSocket, std::format("frames must be 1 to {}, not {}", MaxStepFrames, cmd.frames));
            return;
        }

        // Each frame is one fixed timestep of time, so it runs exactly one fixed update
        const double step = Time::GetFixedTimestep();
        for (uint32_t i = 0; i < cmd.frames && !Application::GetInstance().IsQuitRequested(); ++i)
        {
            RunGameFrame(step);
        }
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetPlayState(const int clientSocket)
    {
        BufferWriter response;
        WritePlayState(response, _playMode ? (_paused ? "Paused" : "Playing") : "Edit", _playFrame,
                       _playMode ? Time::GetTime() : 0.0f);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSendInput(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SendInputCmd cmd = SendInputCmd::Deserialize(reader);
        if (!_playMode)
        {
            SendError(clientSocket, NotAPlayHostError);
            return;
        }
        if (const auto applied = ApplyInput(cmd.events); !applied)
        {
            SendError(clientSocket, applied.error());
            return;
        }
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    std::expected<void, std::string> EditorServer::ApplyInput(const nlohmann::json &events)
    {
        // All of it is checked first, so a bad event applies none of the batch
        const auto actions = ParseInputEvents(events);
        if (!actions)
        {
            return std::unexpected(actions.error());
        }
        for (const InputAction &action : *actions)
        {
            switch (action.kind)
            {
            case InputAction::Kind::Key:
                _keys.SetKey(action.key, action.down);
                break;
            case InputAction::Kind::MouseButton:
                _keys.SetMouseButton(action.button, action.down);
                break;
            case InputAction::Kind::Pointer:
                _pointer = Math::Vector2(action.x, action.y);
                break;
            case InputAction::Kind::Scroll:
                if (Input::Mouse *mouse = Input::Mouse::Get())
                {
                    mouse->AccumulateScroll(action.x, action.y);
                }
                break;
            case InputAction::Kind::ReleaseAll:
                _keys.ReleaseAll();
                break;
            }
        }
        return {};
    }

    bool EditorServer::CaptureGameFrame(const int width, const int height, std::vector<uint8_t> &pixels)
    {
        auto &app = Application::GetInstance();
        auto &window = app.GetWindow();
        auto *renderer = window.GetRenderer();
        if (!_playMode || !renderer || !IsViewportSizeValid(width, height) || !window.SetRenderSize(width, height))
        {
            return false;
        }
        _viewportWidth = width;
        _viewportHeight = height;
        _frames.InvalidateBuffer();
        app.RenderGameFrame();
        ReadFrame(*renderer, width, height, pixels);
        return true;
    }

    void EditorServer::HandleGetEngineHealth(int clientSocket)
    {
        BufferWriter response;
        EngineHealth health = Application::GetInstance().GetHealth();
        if (!SeesEveryEvent())
        {
            // A subsystem's detail can name a file of the host: the same scrubbing as the Public events
            for (SubsystemStatus &subsystem : health.subsystems)
            {
                subsystem.detail = _events.ScrubHostPaths(subsystem.detail);
            }
        }
        WriteEngineHealth(response, health);
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    namespace
    {
        /// A millisecond or byte figure as JSON: three decimals are plenty for a profiler, and a float's widening to double
        /// would otherwise print 16.700000762939453
        double Rounded(const double value)
        {
            return std::round(value * 1000.0) / 1000.0;
        }

        nlohmann::json FrameRecordJson(const Diagnostics::FrameRecord &record)
        {
            return nlohmann::json{
                {"frame", record.frame},
                {"intervalMs", Rounded(record.intervalMs)},
                {"tickMs", Rounded(record.tickMs)},
                {"fixedMs", Rounded(record.fixedMs)},
                {"fixedTicks", record.fixedTicks},
                {"physicsMs", Rounded(record.physicsMs)},
                {"updateMs", Rounded(record.updateMs)},
                {"audioMs", Rounded(record.audioMs)},
                {"renderMs", Rounded(record.renderMs)},
                {"commandsMs", Rounded(record.commandsMs)},
                {"renderRequestMs", Rounded(record.renderRequestMs)},
                {"readbackMs", Rounded(record.readbackMs)},
            };
        }
    }

    nlohmann::json EditorServer::GetEngineStats(const uint32_t sinceFrame)
    {
        Application &app = Application::GetInstance();
        Diagnostics::FrameStats &frameStats = app.GetFrameStats();
        // Asked: the timers run (from now: the first answer has no frames yet) until nobody has asked for a while
        _lastEngineStatsRequest = std::chrono::steady_clock::now();
        frameStats.SetEnabled(true);

        nlohmann::json stats;
        Renderer::Common::IRenderer *renderer = app.GetWindow().GetRenderer();

        nlohmann::json host{
            {"kind", _playMode ? "play" : "edit"},
            {"state", _playMode ? (_paused ? "Paused" : "Playing") : "Edit"},
            {"timersEnabled", frameStats.IsEnabled()},
            {"timeScale", Rounded(Time::GetTimeScale())},
        };
        if (renderer != nullptr)
        {
            host["renderer"] = renderer->GetRendererName();
        }
        stats["host"] = std::move(host);

        stats["frame"] = frameStats.NewestFrame().value_or(0u);
        nlohmann::json frames = nlohmann::json::array();
        for (const Diagnostics::FrameRecord &record : frameStats.FramesAfter(sinceFrame))
        {
            frames.push_back(FrameRecordJson(record));
        }
        stats["frames"] = std::move(frames);

        const Diagnostics::FrameSummary summary = frameStats.Summarize();
        stats["summary"] = nlohmann::json{
            {"windowFrames", summary.windowFrames},
            {"fps", Rounded(summary.fps)},
            {"tickMs", {{"avg", Rounded(summary.tickMs.avg)}, {"p95", Rounded(summary.tickMs.p95)}, {"max", Rounded(summary.tickMs.max)}}},
        };

        if (renderer != nullptr)
        {
            // The last frame the renderer finished: on a play host the game as drawn for the client's RenderFrame, on the
            // edit host the editor view
            const Renderer::Common::RenderCounters &counters = renderer->GetLastFrameCounters();
            stats["render"] = nlohmann::json{
                {"counters", renderer->SupportsRenderCounters()},
                {"drawCalls", counters.drawCalls},
                {"triangles", counters.triangles},
                {"vertices", counters.vertices},
                {"framesRendered", counters.frames},
                {"width", _viewportWidth},
                {"height", _viewportHeight},
            };
        }

        if (const Scene *scene = SceneManager::GetCurScene(); scene != nullptr)
        {
            std::uint64_t objects = 0;
            std::uint64_t activeObjects = 0;
            std::uint64_t components = 0;
            std::uint64_t luaComponents = 0;
            scene->TraverseAll([&](const std::shared_ptr<GameObject> &object)
            {
                ++objects;
                if (object->IsActiveInHierarchy())
                {
                    ++activeObjects;
                }
                for (const std::unique_ptr<Component> &component : object->GetAllComponents())
                {
                    ++components;
                    if (dynamic_cast<const Scripting::LuaComponent *>(component.get()) != nullptr)
                    {
                        ++luaComponents;
                    }
                }
            });
            stats["scene"] = nlohmann::json{
                {"objects", objects},
                {"activeObjects", activeObjects},
                {"components", components},
                {"luaComponents", luaComponents},
            };
        }

        // Only a runtime that exists: asking Instance() would make one (and seed it) on a host that never ran a script
        if (Scripting::LuaRuntime::HasInstance())
        {
            const Scripting::LuaRuntime &lua = Scripting::LuaRuntime::Instance();
            stats["lua"] = nlohmann::json{
                {"memoryBytes", lua.GetMemoryUsed()},
                {"memoryCapBytes", lua.GetLimits().maxBytes},
            };
        }

        if (const Physics::IPhysicsBackend *physics = app.Get3DPhysicsBackend(); physics != nullptr)
        {
            nlohmann::json block{{"backend", std::string(physics->BackendId())}};
            if (const std::optional<Physics::PhysicsStats> bodies = physics->GetStats())
            {
                block["bodies"] = bodies->bodies;
                block["staticBodies"] = bodies->staticBodies;
                block["activeBodies"] = bodies->activeBodies;
            }
            stats["physics"] = std::move(block);
        }

        if (const std::optional<Diagnostics::ProcessMemory> memory = Diagnostics::QueryProcessMemory())
        {
            nlohmann::json block{{"workingSetBytes", memory->workingSetBytes}};
            if (memory->peakWorkingSetBytes)
            {
                block["peakWorkingSetBytes"] = *memory->peakWorkingSetBytes;
            }
            stats["process"] = std::move(block);
        }
        return stats;
    }

    void EditorServer::ExpireEngineStats(const std::chrono::steady_clock::time_point now)
    {
        Diagnostics::FrameStats &frameStats = Application::GetInstance().GetFrameStats();
        if (frameStats.IsEnabled() && now - _lastEngineStatsRequest >= EngineStatsIdleTimeout)
        {
            frameStats.SetEnabled(false);
        }
    }

    namespace
    {
        /// The texts of a JSON array of them, or nullopt when it is anything else
        std::optional<std::vector<std::string>> TextsOf(const nlohmann::json &list)
        {
            if (!list.is_array() || !std::ranges::all_of(list, [](const nlohmann::json &one) { return one.is_string(); }))
            {
                return std::nullopt;
            }
            return list.get<std::vector<std::string>>();
        }

        ECS::Entities *CurrentStore()
        {
            const Scene *const scene = SceneManager::GetCurScene();
            return scene != nullptr ? scene->GetEntities() : nullptr;
        }
    }

    void EditorServer::HandleGetEntityComponentTypes(const int clientSocket)
    {
        BufferWriter response;
        WriteEntityComponentTypes(response, ECS::DescribeTypes());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleListStoreEntities(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const ListStoreEntitiesCmd cmd = ListStoreEntitiesCmd::Deserialize(reader);
        // Polled: nothing here logs (IsPolledCommand)
        const auto names = TextsOf(cmd.components);
        if (!names)
        {
            SendError(clientSocket, "components must be a JSON array of component names");
            return;
        }
        const auto list = ECS::ListEntities(CurrentStore(), *names,
                                            std::min(cmd.maxEntities, ListStoreEntitiesCmd::MaxEntities));
        if (!list)
        {
            SendError(clientSocket, list.error());
            return;
        }
        BufferWriter response;
        WriteStoreEntityList(response, *list);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetStoreEntities(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetStoreEntitiesCmd cmd = GetStoreEntitiesCmd::Deserialize(reader);
        const auto handles = TextsOf(cmd.entities);
        if (!handles || handles->size() > GetStoreEntitiesCmd::MaxEntities)
        {
            SendError(clientSocket, std::format("entities must be a JSON array of at most {} handles",
                                                GetStoreEntitiesCmd::MaxEntities));
            return;
        }
        const ECS::Entities *const store = CurrentStore();
        nlohmann::json entities = nlohmann::json::array();
        for (const std::string &handle : *handles)
        {
            const std::optional<ECS::Entity> entity = ECS::EntityFromText(handle);
            if (!entity)
            {
                SendError(clientSocket, std::format("'{}' is no entity handle (slot:generation)", SanitizeForLog(handle)));
                return;
            }
            if (store != nullptr && store->IsAlive(*entity))
            {
                entities.push_back(ECS::DescribeEntity(*store, *entity));
            }
        }
        BufferWriter response;
        WriteStoreEntities(response, entities);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetStoreEntityComponent(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetStoreEntityComponentCmd cmd = SetStoreEntityComponentCmd::Deserialize(reader);
        const std::optional<ECS::Entity> entity = ECS::EntityFromText(cmd.entity);
        ECS::Entities *const store = CurrentStore();
        if (!entity || store == nullptr)
        {
            SendError(clientSocket, std::format("There is no entity {}", SanitizeForLog(cmd.entity)));
            return;
        }
        if (const auto set = ECS::SetEntityValue(*store, *entity, cmd.component, cmd.value); !set)
        {
            SendError(clientSocket, SanitizeForLog(set.error()));
            return;
        }
        NoteViewChanged(); // a paused game shows it; it is no edit of the scene
        nlohmann::json entities = nlohmann::json::array();
        entities.push_back(ECS::DescribeEntity(*store, *entity));
        BufferWriter response;
        WriteStoreEntities(response, entities);
        SendResponse(clientSocket, response.Release());
    }

    namespace
    {
        /// Where a surface that has no file yet is baked to: named after the scene, and numbered when that is taken
        std::string NewNavMeshPath(const Scene &scene, const std::filesystem::path &assets)
        {
            std::string name;
            for (const char c : scene.sceneName)
            {
                const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
                name += plain ? c : '_';
            }
            name = name.empty() ? "Scene" : name.substr(0, 64);
            std::string path;
            std::error_code error;
            for (int number = 1;; ++number)
            {
                path = std::format("navigation/{}{}{}", name, number == 1 ? "" : std::format("_{}", number), AI::NavMesh::Extension);
                if (!std::filesystem::exists(assets / path, error))
                {
                    return "res://" + path;
                }
            }
        }
    }

    void EditorServer::HandleBakeNavMesh(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const BakeNavMeshCmd cmd = BakeNavMeshCmd::Deserialize(reader);
        const auto target = FindComponentTarget(cmd.entityId, cmd.componentId);
        if (!target)
        {
            SendError(clientSocket, target.error());
            return;
        }
        auto *const surface = dynamic_cast<AI::NavMeshSurface *>(target->component);
        if (surface == nullptr)
        {
            SendError(clientSocket, std::format("Component {} is a {}, not a NavMeshSurface", SanitizeForLog(cmd.componentId),
                                                SanitizeForLog(target->component->GetTypeName())));
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        auto &loader = IO::ResourceLoader::Instance();
        std::string own;
        if (surface->GetNavMesh() != nullptr)
        {
            const IO::AssetMetadata *const meta = loader.GetMetadata(surface->GetNavMesh()->GetUUID());
            own = meta != nullptr ? meta->resourcePath.ToString() : "";
        }
        const std::string wanted = !cmd.path.empty() ? cmd.path
                                   : !own.empty()    ? own
                                                     : NewNavMeshPath(*SceneManager::GetCurScene(), _project->root / "assets");
        const auto resolved = ResolveAssetPath(_project->root / "assets", wanted);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        std::string extension = resolved->resourcePath.GetExtension();
        std::ranges::transform(extension, extension.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension != AI::NavMesh::Extension)
        {
            SendError(clientSocket, "A navigation mesh's path must end in .navmesh: " + shown);
            return;
        }
        std::error_code error;
        if (std::filesystem::exists(resolved->file, error))
        {
            if (!std::filesystem::is_regular_file(resolved->file, error))
            {
                SendError(clientSocket, shown + " isn't a file");
                return;
            }
            if (!cmd.overwrite && resolved->resourcePath.ToString() != own)
            {
                SendError(clientSocket, shown + " already exists");
                return;
            }
        }

        const auto baked = surface->BakeMesh();
        if (!baked)
        {
            SendError(clientSocket, SanitizeForLog(baked.error(), 500));
            return;
        }
        const std::vector<std::byte> bytes = (*baked)->ToBytes();
        std::filesystem::create_directories(resolved->file.parent_path(), error);
        if (error)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't create the folder of " + shown, ClientText::Reason(error), error.message()));
            return;
        }
        // Written as it is: the name is about its first use
        if (auto written = IO::WriteTextFileAtomically(
                resolved->file, std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()));
            !written)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't write " + shown, "the file could not be written", written.error()));
            return;
        }
        NoteAssetWritten(resolved->resourcePath, true);
        ServerLog::Info(std::format("Baked {}: {} polygons, {} bytes", shown, (*baked)->GetPolygonCount(), bytes.size()));

        // The field is the scene edit, one undo step. Undoing it leaves the file, as undoing CreatePrefab does.
        const Math::UUID uuid = loader.GetOrMintUUID(resolved->resourcePath);
        const nlohmann::json before = target->component->Serialize();
        std::vector<std::string> changed;
        const auto stored = SetComponentValues(*SceneManager::GetCurScene(), *target->component,
                                               nlohmann::json{{"navMesh", uuid.ToString()}}, changed);
        if (!stored)
        {
            SendError(clientSocket, stored.error());
            return;
        }
        if (!changed.empty())
        {
            target->component->OnEditorFieldsChanged(changed);
            MarkSceneChanged({target->entity->GetUUID().ToString()});
            RecordEdit("Bake Navigation", ComponentFieldsOp(target->entity->GetUUID().ToString(), target->component->GetUUID().ToString(),
                                                            before, stored.value(), {"navMesh"}, "navMesh,"));
        }
        BufferWriter response;
        WriteAssetCreated(response, resolved->resourcePath.ToString(), uuid.ToString());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetNavMesh(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetNavMeshCmd cmd = GetNavMeshCmd::Deserialize(reader);
        const auto target = FindComponentTarget(cmd.entityId, cmd.componentId);
        if (!target)
        {
            SendError(clientSocket, target.error());
            return;
        }
        auto *const surface = dynamic_cast<AI::NavMeshSurface *>(target->component);
        if (surface == nullptr)
        {
            SendError(clientSocket, std::format("Component {} is a {}, not a NavMeshSurface", SanitizeForLog(cmd.componentId),
                                                SanitizeForLog(target->component->GetTypeName())));
            return;
        }
        // A game's surface may have baked its own. In a scene that is edited it has a file or nothing, and the file may have
        // been baked again since the surface took it.
        std::shared_ptr<const AI::NavMesh> mesh;
        nlohmann::json info{{"path", ""}, {"tiles", 0}, {"polygons", 0}, {"triangles", 0}};
        auto &loader = IO::ResourceLoader::Instance();
        if (!SceneManager::GetCurScene()->IsEditMode())
        {
            mesh = surface->GetMesh();
        }
        else if (surface->GetNavMesh() != nullptr)
        {
            mesh = loader.LoadByUUID<AI::NavMesh>(surface->GetNavMesh()->GetUUID());
        }
        std::vector<std::uint8_t> bytes;
        if (mesh != nullptr)
        {
            if (const IO::AssetMetadata *const meta = loader.GetMetadata(mesh->GetUUID()))
            {
                info["path"] = meta->resourcePath.ToString();
            }
            const std::vector<Math::Vector3> points = mesh->GetTriangles();
            info["tiles"] = mesh->GetTileCount();
            info["polygons"] = mesh->GetPolygonCount();
            info["triangles"] = points.size() / 3;
            const std::size_t count = std::min<std::size_t>(points.size() / 3, std::min(cmd.maxTriangles, GetNavMeshCmd::MaxTriangles));
            BufferWriter triangles;
            for (std::size_t i = 0; i < count * 3; ++i)
            {
                triangles.WriteF32(points[i].x);
                triangles.WriteF32(points[i].y);
                triangles.WriteF32(points[i].z);
            }
            bytes = triangles.Release();
        }
        BufferWriter response;
        WriteNavMesh(response, info, bytes);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetEngineStats(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetEngineStatsCmd cmd = GetEngineStatsCmd::Deserialize(reader);
        // Polled: nothing here logs (IsPolledCommand)
        BufferWriter response;
        WriteEngineStats(response, GetEngineStats(cmd.sinceFrame));
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetEntityTransform(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const std::string entityId = GetEntityTransformCmd::Deserialize(reader).entityId;

        BufferWriter response;

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            WriteError(response, "No scene loaded");
            SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
            return;
        }

        if (auto uuid = Math::UUID::FromString(entityId); uuid.has_value())
        {
            auto entity = scene->FindGameObjectByUUID(uuid.value());
            if (entity && entity->HasPositionable())
            {
                auto &transform = entity->GetPositionable()->GetGlobalTransform();
                WriteEntityTransform(response, transform.GetPosition(), transform.GetRotation().ToEulerAngles(),
                                     transform.GetScale());
                SendResponse(clientSocket, response.Release());
                return;
            }
        }

        // An unknown entity used to get an identity transform, indistinguishable from a real one
        WriteError(response, "Entity not found (or has no transform): " + entityId);
        SendResponse(clientSocket, response.Release());
    }

    // ==================== Hierarchy and entities (#6, E4) ====================

    void EditorServer::HandleGetHierarchy(int clientSocket)
    {
        const Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }

        // Depth first, parents before children, siblings in order: the order the tree shows
        const PrefabOverrideMarks &marks = CurrentOverrideMarks();
        nlohmann::json nodes = nlohmann::json::array();
        size_t rootIndex = 0;
        for (const auto &root : scene->GetRootGameObjects())
        {
            if (root && !root->IsDestroyed())
            {
                AppendHierarchy(*root, std::string{}, rootIndex, nodes, &marks);
            }
            ++rootIndex;
        }

        BufferWriter response;
        WriteHierarchy(response, _sceneRevision, nodes);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleCreateEntityEx(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const CreateEntityExCmd cmd = CreateEntityExCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }

        // Everything is checked before anything is made, so a refused request changes nothing
        std::shared_ptr<GameObject> parent;
        if (!cmd.parentId.empty())
        {
            parent = FindEntity(*scene, cmd.parentId);
            if (parent == nullptr)
            {
                SendError(clientSocket, NotFoundMessage("Parent", cmd.parentId));
                return;
            }
        }
        const auto &presets = EntityPresets();
        const auto preset = std::ranges::find_if(presets, [&cmd](const EntityPreset &candidate)
        {
            return candidate.name == cmd.preset;
        });
        if (preset == presets.end())
        {
            std::string known;
            for (const EntityPreset &candidate : presets)
            {
                if (!candidate.name.empty())
                {
                    known += (known.empty() ? "" : ", ") + std::string(candidate.name);
                }
            }
            SendError(clientSocket, std::format("Unknown preset '{}' (the presets are {}, or empty for an empty object)",
                                                SanitizeForLog(cmd.preset), known));
            return;
        }

        const std::string name = cmd.name.empty() ? std::string(preset->objectName) : cmd.name;
        // A tree is only so deep: the new object would be one level below its parent (the root being level 1)
        if (parent != nullptr && parent->GetHierarchyDepth() + 2 > JsonLimits::MaxHierarchyDepth)
        {
            SendError(clientSocket, TooDeepMessage(name, parent->GetName()));
            return;
        }

        // An editor object always has a transform (CreateEntity's has none until something gives it one)
        auto gameObject = GameObject::Create(name);
        gameObject->CreatePositionable();
        preset->addComponents(*gameObject);

        if (parent != nullptr)
        {
            parent->AddChild(gameObject, false);
            if (gameObject->GetParent() != parent)
            {
                SendError(clientSocket, TooDeepMessage(name, parent->GetName())); // nothing recorded; it is dropped
                return;
            }
        }
        else
        {
            scene->AddRootGameObject(gameObject);
        }
        if (cmd.siblingIndex >= 0)
        {
            gameObject->SetSiblingIndex(static_cast<size_t>(cmd.siblingIndex));
        }

        const std::string id = gameObject->GetUUID().ToString();
        MarkSceneChanged({id});
        RecordEdit(Labelled("Create", gameObject->GetName()), CreatedOp(*gameObject));
        BufferWriter response;
        WriteEntityCreated(response, id);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetEntityParent(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetEntityParentCmd cmd = SetEntityParentCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        if (RefuseLockedStageRoot(clientSocket, *entity))
        {
            return;
        }
        std::shared_ptr<GameObject> newParent;
        if (!cmd.parentId.empty())
        {
            newParent = FindEntity(*scene, cmd.parentId);
            if (newParent == nullptr)
            {
                SendError(clientSocket, NotFoundMessage("Parent", cmd.parentId));
                return;
            }
            if (newParent == entity || newParent->IsChildOf(entity))
            {
                SendError(clientSocket, std::format("Can't make '{}' a child of itself or of its own descendant '{}'",
                                                    SanitizeForLog(entity->GetName()), SanitizeForLog(newParent->GetName())));
                return;
            }
            // A tree is only so deep (the same cap a load enforces), or one command at a time would build one a
            // load refuses, and the walks over it could overflow the stack
            if (!newParent->CanAddChild(entity))
            {
                SendError(clientSocket, TooDeepMessage(entity->GetName(), newParent->GetName()));
                return;
            }
        }

        // The place it takes: the last of its new siblings unless the request says otherwise (and a place past the
        // last is the last). Moving it within its own parent leaves one fewer sibling to count.
        const std::shared_ptr<GameObject> oldParent = entity->GetParent();
        const bool sameParent = oldParent == newParent;
        const size_t siblingCount =
            (newParent != nullptr ? newParent->GetChildCount() : scene->GetRootGameObjectCount()) + (sameParent ? 0 : 1);
        const size_t target = cmd.siblingIndex < 0 ? siblingCount - 1
                                                   : std::min(static_cast<size_t>(cmd.siblingIndex), siblingCount - 1);
        if (sameParent && target == entity->GetSiblingIndex())
        {
            // Already there: nothing changes, so the revision doesn't move (the scene isn't made unsaved)
            BufferWriter response;
            WriteOk(response);
            SendResponse(clientSocket, response.Release());
            return;
        }

        const PlacementState placedBefore = PlacementOf(*entity);
        entity->SetParent(newParent, cmd.keepWorldTransform);
        if (entity->GetParent() != newParent)
        {
            SendError(clientSocket, "The entity couldn't be moved there");
            return;
        }
        entity->SetSiblingIndex(target);

        // The subtree: its world transforms and activeInHierarchy changed with the parent
        MarkSceneChanged(SubtreeIds(*entity));
        RecordEdit(Labelled("Reparent", entity->GetName()),
                   PlacementOp(entity->GetUUID().ToString(), placedBefore, PlacementOf(*entity)));
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetEntityProperties(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetEntityPropertiesCmd cmd = SetEntityPropertiesCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        // All of it is checked before any of it is applied
        const std::expected<EntityProperties, std::string> parsed = ParseEntityProperties(cmd.properties);
        if (!parsed)
        {
            SendError(clientSocket, parsed.error());
            return;
        }

        bool changed = false;
        bool activeChanged = false;
        // Which properties changed, for coalescing (typing a name is one step) and for the step's label
        std::string changedNames;
        const PropertiesState propertiesBefore = PropertiesOf(*entity);
        if (parsed->name && *parsed->name != entity->GetName())
        {
            entity->SetName(*parsed->name);
            changed = true;
            changedNames += "name,";
        }
        if (parsed->tag && *parsed->tag != entity->GetTag())
        {
            entity->SetTag(*parsed->tag);
            changed = true;
            changedNames += "tag,";
        }
        if (parsed->layer && *parsed->layer != entity->GetLayer())
        {
            entity->SetLayer(*parsed->layer);
            changed = true;
            changedNames += "layer,";
        }
        if (parsed->active && *parsed->active != entity->IsActive())
        {
            entity->SetActive(*parsed->active);
            changed = true;
            activeChanged = true;
            changedNames += "active,";
        }
        if (changed)
        {
            // The active state reaches the whole subtree (activeInHierarchy), so a client refetches it all
            MarkSceneChanged(activeChanged ? SubtreeIds(*entity) : std::vector<std::string>{entity->GetUUID().ToString()});
            RecordEdit(changedNames == "name," ? Labelled("Rename", propertiesBefore.name) : Labelled("Edit", entity->GetName()),
                       PropertiesOp(entity->GetUUID().ToString(), propertiesBefore, PropertiesOf(*entity), changedNames));
        }

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleDuplicateEntity(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const DuplicateEntityCmd cmd = DuplicateEntityCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> source = FindEntity(*scene, cmd.entityId);
        if (source == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }

        // The subtree as it is saved, built again with fresh UUIDs for every object and component. References
        // between its own objects point at the copies; references to anything else in the scene are kept (the
        // scene's own references are the fallback), so a copied script still points at the same target.
        const ReferenceResolver sceneReferences = SceneReferences(*scene);
        const std::shared_ptr<GameObject> copy = PrefabManager::InstantiatePrefab(source->Serialize(), sceneReferences);
        if (copy == nullptr)
        {
            SendError(clientSocket, "The entity couldn't be duplicated (see the log)");
            return;
        }

        // Next to the original, under its parent
        const std::shared_ptr<GameObject> parent = source->GetParent();
        copy->SetName(DuplicateName(*source, parent != nullptr ? parent->GetChildren() : scene->GetRootGameObjects()));
        if (parent != nullptr)
        {
            // The copy is as tall as its source, which the parent holds already, so this holds; checked all the same,
            // as nothing may be recorded for an object that isn't in the scene
            if (!parent->CanAddChild(copy))
            {
                SendError(clientSocket, TooDeepMessage(copy->GetName(), parent->GetName()));
                return;
            }
            parent->AddChild(copy, false);
        }
        else
        {
            scene->AddRootGameObject(copy);
        }
        copy->SetSiblingIndex(source->GetSiblingIndex() + 1);

        MarkSceneChanged(SubtreeIds(*copy));
        RecordEdit(Labelled("Duplicate", source->GetName()), CreatedOp(*copy));
        BufferWriter response;
        WriteEntityCreated(response, copy->GetUUID().ToString());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSerializeEntities(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SerializeEntitiesCmd cmd = SerializeEntitiesCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        if (!cmd.ids.is_array() || cmd.ids.empty())
        {
            SendError(clientSocket, "ids must be a non-empty JSON array of entity ids");
            return;
        }
        if (cmd.ids.size() > MaxSerializeIds)
        {
            SendError(clientSocket, std::format("ids has more than {} entries", MaxSerializeIds));
            return;
        }

        std::unordered_set<const GameObject *> selected;
        for (const nlohmann::json &id : cmd.ids)
        {
            if (!id.is_string())
            {
                SendError(clientSocket, "ids must hold entity ids (UUID strings)");
                return;
            }
            const std::shared_ptr<GameObject> entity = FindEntity(*scene, id.get<std::string>());
            if (entity == nullptr)
            {
                SendError(clientSocket, NotFoundMessage("Entity", id.get<std::string>()));
                return;
            }
            selected.insert(entity.get());
        }

        // The topmost of them, in the order the scene saves them (TraverseAll visits an object before its children)
        std::vector<std::shared_ptr<GameObject>> topmost;
        scene->TraverseAll([&selected, &topmost](const std::shared_ptr<GameObject> &gameObject)
        {
            if (!selected.contains(gameObject.get()))
            {
                return;
            }
            for (std::shared_ptr<GameObject> ancestor = gameObject->GetParent(); ancestor != nullptr;
                 ancestor = ancestor->GetParent())
            {
                if (selected.contains(ancestor.get()))
                {
                    return;
                }
            }
            topmost.push_back(gameObject);
        });

        std::size_t objectCount = 0;
        for (const auto &root : topmost)
        {
            objectCount += SubtreeIds(*root).size();
        }
        if (objectCount > MaxClipboardObjects)
        {
            SendError(clientSocket, std::format("The selection has {} objects; at most {} can be copied", objectCount,
                                                MaxClipboardObjects));
            return;
        }

        nlohmann::json entities = nlohmann::json::array();
        for (const auto &root : topmost)
        {
            entities.push_back(root->Serialize());
        }
        nlohmann::json clipboard = {{"format", std::string(ClipboardFormat)},
                                    {"version", 1},
                                    {"objectCount", objectCount},
                                    {"entities", std::move(entities)}};
        if (JsonLimits::IterativeDump(clipboard, -1, ' ', false, nlohmann::json::error_handler_t::replace).size() >
            MaxClipboardBytes)
        {
            SendError(clientSocket, std::format("The selection is larger than {} MiB as text and can't be copied",
                                                MaxClipboardBytes / (1024 * 1024)));
            return;
        }

        BufferWriter response;
        WriteSerializedEntities(response, clipboard);
        SendResponse(clientSocket, response.Release());
    }

    namespace
    {
        /// Puts the objects InstantiatePrefabs built in the scene: under `parent` (null: at the scene's root), the first
        /// at `siblingIndex` among the siblings (negative, or past the last: after the last) and the rest after it, each
        /// named uniquely among the siblings it lands next to. The caller checked the depth, which this checks again
        /// (nothing may be recorded for an object that isn't in the scene); then the objects are dropped, none left
        /// half added, and the text that says why is returned.
        std::optional<std::string> AttachRoots(Scene &scene, const std::shared_ptr<GameObject> &parent,
                                               const std::vector<std::shared_ptr<GameObject>> &roots,
                                               const int32_t siblingIndex)
        {
            const auto siblingsOf = [&]() -> const std::vector<std::shared_ptr<GameObject>> &
            {
                return parent != nullptr ? parent->GetChildren() : scene.GetRootGameObjects();
            };
            const std::size_t siblingCount = siblingsOf().size();
            const std::size_t first =
                siblingIndex < 0 ? siblingCount : std::min(static_cast<std::size_t>(siblingIndex), siblingCount);
            for (std::size_t i = 0; i < roots.size(); ++i)
            {
                const std::shared_ptr<GameObject> &root = roots[i];
                root->SetName(PasteName(root->GetName(), siblingsOf()));
                if (parent != nullptr)
                {
                    if (!parent->CanAddChild(root))
                    {
                        for (std::size_t added = 0; added < i; ++added)
                        {
                            scene.DestroyGameObject(roots[added]);
                        }
                        scene.ProcessDestroyed();
                        return TooDeepMessage(root->GetName(), parent->GetName());
                    }
                    parent->AddChild(root, false);
                }
                else
                {
                    scene.AddRootGameObject(root);
                }
                root->SetSiblingIndex(first + i);
            }
            return std::nullopt;
        }
    }

    void EditorServer::HandleInstantiateEntities(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const InstantiateEntitiesCmd cmd = InstantiateEntitiesCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }

        // Everything about the payload is checked before anything is built, so a refused one changes nothing. The
        // messages say what is wrong with the payload's shape, never what the payload says.
        if (cmd.clipboard.size() > MaxClipboardBytes)
        {
            SendError(clientSocket, std::format("The clipboard payload is larger than {} MiB",
                                                MaxClipboardBytes / (1024 * 1024)));
            return;
        }
        if (JsonLimits::SceneJsonTooDeep(cmd.clipboard))
        {
            SendError(clientSocket, "The clipboard payload was refused: " + JsonLimits::SceneJsonTooDeepMessage());
            return;
        }
        nlohmann::json clipboard;
        try
        {
            clipboard = nlohmann::json::parse(cmd.clipboard);
        }
        catch (const nlohmann::json::exception &)
        {
            SendError(clientSocket, "The clipboard payload is not valid JSON");
            return;
        }
        if (!clipboard.is_object() || !clipboard.contains("format") || !clipboard["format"].is_string() ||
            clipboard["format"].get<std::string>() != ClipboardFormat)
        {
            SendError(clientSocket, "The clipboard payload is not an n2engine.entities payload");
            return;
        }
        if (!clipboard.contains("version") || !clipboard["version"].is_number_integer() ||
            clipboard["version"].get<int64_t>() != 1)
        {
            SendError(clientSocket, "The clipboard payload has an unsupported version");
            return;
        }
        if (!clipboard.contains("entities") || !clipboard["entities"].is_array() || clipboard["entities"].empty())
        {
            SendError(clientSocket, "The clipboard payload has no entities");
            return;
        }
        const nlohmann::json &entities = clipboard["entities"];
        if (entities.size() > MaxClipboardRoots)
        {
            SendError(clientSocket,
                      std::format("The clipboard payload has more than {} top-level objects", MaxClipboardRoots));
            return;
        }
        for (const nlohmann::json &entity : entities)
        {
            if (!entity.is_object())
            {
                SendError(clientSocket, "The clipboard payload's entities must be objects");
                return;
            }
        }
        const ClipboardScan scan = ScanClipboard(entities, [](std::string_view name) { return IsValidAssetName(name); });
        if (scan.values > MaxClipboardValues)
        {
            SendError(clientSocket, std::format("The clipboard payload has more than {} values", MaxClipboardValues));
            return;
        }
        if (scan.objects > MaxClipboardObjects)
        {
            SendError(clientSocket, std::format("The clipboard payload has more than {} objects", MaxClipboardObjects));
            return;
        }
        if (scan.badAssetPath)
        {
            SendError(clientSocket, "The clipboard payload names an asset path outside the project's assets folder");
            return;
        }

        std::shared_ptr<GameObject> parent;
        if (!cmd.parentId.empty())
        {
            parent = FindEntity(*scene, cmd.parentId);
            if (parent == nullptr)
            {
                SendError(clientSocket, NotFoundMessage("Parent", cmd.parentId));
                return;
            }
        }
        // The tallest pasted tree, the root being level 1, below the levels the parent and its ancestors take
        const std::size_t levelsAbove = parent != nullptr ? parent->GetHierarchyDepth() + 1 : 0;
        if (levelsAbove + scan.levels > JsonLimits::MaxHierarchyDepth)
        {
            SendError(clientSocket,
                      std::format("The pasted objects would nest deeper than the {} levels a scene may have",
                                  JsonLimits::MaxHierarchyDepth));
            return;
        }

        // Fresh UUIDs for every object and component; references between the pasted objects point at the copies. A
        // reference to anything else is kept only when asked, and only when the open scene has it.
        const ReferenceResolver sceneReferences = SceneReferences(*scene);
        std::vector<const nlohmann::json *> rootJson;
        for (const nlohmann::json &entity : entities)
        {
            rootJson.push_back(&entity);
        }
        std::vector<std::shared_ptr<GameObject>> roots =
            PrefabManager::InstantiatePrefabs(rootJson, cmd.keepExternalRefs ? &sceneReferences : nullptr);
        if (roots.empty())
        {
            SendError(clientSocket, "The clipboard payload couldn't be pasted (see the log)");
            return;
        }

        if (const std::optional<std::string> refused = AttachRoots(*scene, parent, roots, cmd.siblingIndex))
        {
            SendError(clientSocket, *refused);
            return;
        }

        std::vector<EditOp> ops;
        std::vector<std::string> allIds;
        nlohmann::json newIds = nlohmann::json::array();
        for (const auto &root : roots)
        {
            ops.push_back(CreatedOp(*root));
            for (std::string &id : SubtreeIds(*root))
            {
                allIds.push_back(std::move(id));
            }
            newIds.push_back(root->GetUUID().ToString());
        }
        MarkSceneChanged(allIds);
        const std::string label = roots.size() == 1 ? Labelled("Paste", roots.front()->GetName())
                                                    : std::format("Paste {} objects", roots.size());
        RecordEdit(label, CombineOps(std::move(ops)));

        BufferWriter response;
        WriteEntitiesCreated(response, newIds);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetEntity(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetEntityCmd cmd = GetEntityCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }

        // An object without a transform is at the origin of the world
        const Positionable *positionable = entity->GetPositionable();
        const Math::Matrix<float, 4, 4> worldMatrix =
            positionable != nullptr ? positionable->GetLocalToWorldMatrix() : Math::Matrix<float, 4, 4>::identity();

        BufferWriter response;
        WriteEntityData(response, EntityDetailsJson(*entity, &CurrentOverrideMarks()), worldMatrix);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetLocalTransform(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetLocalTransformCmd cmd = SetLocalTransformCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        if (RefuseLockedStageRoot(clientSocket, *entity))
        {
            return;
        }

        const auto finite = [](const Math::Vector3 &v)
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        const Math::Quaternion &rotation = cmd.rotation;
        const bool rotationFinite = std::isfinite(rotation.GetX()) && std::isfinite(rotation.GetY()) &&
                                    std::isfinite(rotation.GetZ()) && std::isfinite(rotation.GetW());
        if (!finite(cmd.position) || !finite(cmd.scale) || !rotationFinite)
        {
            SendError(clientSocket, "The transform has a value that isn't a finite number");
            return;
        }
        // A client sends a rotation it may have accumulated rounding in: it is normalised, and only a quaternion
        // with no direction at all (all zeros) is refused
        const float rotationLength = rotation.Length();
        if (!std::isfinite(rotationLength) || !(rotationLength > 1e-6f))
        {
            SendError(clientSocket, "The rotation is a zero quaternion, or too large to normalise");
            return;
        }

        // The transform as it will be stored: already that, and nothing changes (the revision doesn't move)
        const Math::Quaternion normalised = rotation.Normalized();
        const Positionable *existing = entity->GetPositionable();
        if (existing != nullptr && existing->GetLocalPosition() == cmd.position &&
            existing->GetLocalRotation() == normalised && existing->GetLocalScale() == cmd.scale)
        {
            BufferWriter unchanged;
            WriteOk(unchanged);
            SendResponse(clientSocket, unchanged.Release());
            return;
        }

        // An object CreateEntity made has no transform: setting one gives it one
        const LocalTransformState transformBefore = LocalTransformOf(*entity);
        entity->CreatePositionable();
        Positionable *positionable = entity->GetPositionable();
        positionable->SetLocalPositionAndRotation(cmd.position, normalised);
        positionable->SetLocalScale(cmd.scale);

        // The subtree's world matrices moved with it
        MarkSceneChanged(SubtreeIds(*entity));
        RecordEdit(Labelled("Transform", entity->GetName()),
                   TransformOp(entity->GetUUID().ToString(), transformBefore, LocalTransformOf(*entity)));
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    // ==================== Components (#6, E5) ====================

    void EditorServer::HandleGetComponentTypes(int clientSocket)
    {
        ComponentRegistry &registry = ComponentRegistry::Instance();
        std::vector<std::string> names = registry.GetRegisteredTypes();
        std::ranges::sort(names);

        nlohmann::json types = nlohmann::json::array();
        for (const std::string &name : names)
        {
            if (const std::optional<ComponentSchema> schema = registry.Describe(name))
            {
                types.push_back(schema->ToJson());
            }
        }

        BufferWriter response;
        WriteComponentTypes(response, types);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleAddComponent(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const AddComponentCmd cmd = AddComponentCmd::Deserialize(reader);

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }

        ComponentRegistry &registry = ComponentRegistry::Instance();
        if (!registry.IsRegistered(cmd.typeName))
        {
            SendError(clientSocket, std::format("Unknown component type '{}'", SanitizeForLog(cmd.typeName)));
            return;
        }
        if (registry.IsSingleton(cmd.typeName))
        {
            for (const auto &existing : entity->GetAllComponents())
            {
                if (existing->GetTypeName() == cmd.typeName)
                {
                    SendError(clientSocket, std::format("'{}' can only be added once to an object", SanitizeForLog(cmd.typeName)));
                    return;
                }
            }
        }

        Component *added = entity->AddComponent(registry.Create(cmd.typeName, *entity));
        if (added == nullptr)
        {
            SendError(clientSocket, std::format("A '{}' couldn't be made", SanitizeForLog(cmd.typeName)));
            return;
        }

        MarkSceneChanged({entity->GetUUID().ToString()});
        RecordEdit(Labelled("Add", cmd.typeName),
                   AddedComponentOp(entity->GetUUID().ToString(), added->GetUUID().ToString(), cmd.typeName,
                                    added->Serialize()));
        BufferWriter response;
        WriteComponentAdded(response, added->GetUUID().ToString(), added->Serialize());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleRemoveComponent(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const RemoveComponentCmd cmd = RemoveComponentCmd::Deserialize(reader);

        const auto target = FindComponentTarget(cmd.entityId, cmd.componentId);
        if (!target)
        {
            SendError(clientSocket, target.error());
            return;
        }
        // What undoing needs: the scene as it is, since removing clears every reference to the component elsewhere,
        // which putting the component back alone wouldn't restore (a load resolves them again, by UUID)
        std::shared_ptr<const std::string> snapshot;
        if (SceneManager::GetCurScene()->IsEditMode())
        {
            snapshot = std::make_shared<const std::string>(SnapshotScene(*SceneManager::GetCurScene()));
            if (_history.InGroup() && _history.GroupBytes() > 0 && _history.GroupBytes() + snapshot->size() > _history.GetMaxBytes())
            {
                SendError(clientSocket, "The open edit group already holds too much to undo: end it first");
                return;
            }
        }
        const std::string entityId = target->entity->GetUUID().ToString();
        const std::string componentId = target->component->GetUUID().ToString();
        const std::string label = Labelled("Remove", target->component->GetTypeName());
        // The objects whose references to the component the removal clears are changed too: found before it does
        std::vector<std::string> changedIds{entityId};
        AppendNewIds(changedIds, HoldersOfComponent(*SceneManager::GetCurScene(), *target->component));
        if (!target->entity->RemoveComponent(target->component))
        {
            SendError(clientSocket, "The component couldn't be removed");
            return;
        }

        MarkSceneChanged(std::move(changedIds));
        if (snapshot != nullptr)
        {
            EditOp op;
            op.undo = [this, snapshot]() -> EditOutcome { return RestoreSceneSnapshot(*snapshot); };
            op.redo = [entityId, componentId]() -> EditOutcome { return RemoveComponentById(entityId, componentId); };
            op.undoBytes = snapshot->size();
            RecordEdit(label, std::move(op));
        }
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetComponentFields(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetComponentFieldsCmd cmd = SetComponentFieldsCmd::Deserialize(reader);

        const auto target = FindComponentTarget(cmd.entityId, cmd.componentId);
        if (!target)
        {
            SendError(clientSocket, target.error());
            return;
        }

        std::vector<std::string> changed;
        const nlohmann::json before = target->component->Serialize();
        const std::expected<nlohmann::json, std::string> stored =
            SetComponentValues(*SceneManager::GetCurScene(), *target->component, cmd.values, changed);
        if (!stored)
        {
            SendError(clientSocket, stored.error());
            return;
        }

        if (!changed.empty())
        {
            target->component->OnEditorFieldsChanged(changed);
            MarkSceneChanged({target->entity->GetUUID().ToString()});

            // The fields the request named, so typing in one field coalesces and a paste of several is its own step. A
            // script's fields are inside the container (scriptData): they are named one by one, "scriptData.speed", so
            // two fields of one script aren't merged into each other, and the label says which.
            const std::vector<FieldInfo> fields = target->component->DescribeFields();
            std::vector<std::string> requested;
            std::vector<std::string> leaves;
            if (cmd.values.is_object())
            {
                for (const auto &[key, value] : cmd.values.items())
                {
                    const std::string topKey = key;
                    requested.push_back(topKey);
                    const bool isContainer = value.is_object() && std::ranges::any_of(fields, [&topKey](const FieldInfo &field)
                    {
                        return field.container == topKey;
                    });
                    if (isContainer)
                    {
                        for (const auto &[inner, innerValue] : value.items())
                        {
                            leaves.push_back(topKey + "." + inner);
                        }
                    }
                    else
                    {
                        leaves.push_back(topKey);
                    }
                }
            }
            std::ranges::sort(requested);
            std::ranges::sort(leaves);
            std::string requestedKeys;
            for (const std::string &leaf : leaves)
            {
                requestedKeys += leaf + ",";
            }
            std::string label = Labelled("Edit", target->component->GetTypeName());
            if (leaves.size() == 1)
            {
                label = Labelled("Set", std::string_view(leaves.front()).substr(leaves.front().rfind('.') + 1));
            }
            RecordEdit(std::move(label),
                       ComponentFieldsOp(target->entity->GetUUID().ToString(), target->component->GetUUID().ToString(),
                                         before, stored.value(), requested, requestedKeys));
        }
        BufferWriter response;
        WriteComponentData(response, stored.value());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetComponent(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetComponentCmd cmd = GetComponentCmd::Deserialize(reader);

        const auto target = FindComponentTarget(cmd.entityId, cmd.componentId);
        if (!target)
        {
            SendError(clientSocket, target.error());
            return;
        }

        BufferWriter response;
        WriteComponentData(response, target->component->Serialize());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetLuaFields(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetLuaFieldsCmd cmd = GetLuaFieldsCmd::Deserialize(reader);

        const auto target = FindComponentTarget(cmd.entityId, cmd.componentId);
        if (!target)
        {
            SendError(clientSocket, target.error());
            return;
        }
        if (target->component->GetTypeName() != "LuaComponent")
        {
            SendError(clientSocket, std::format("Component {} is a {}, not a LuaComponent",
                                                SanitizeForLog(cmd.componentId), SanitizeForLog(target->component->GetTypeName())));
            return;
        }

        ComponentSchema schema;
        schema.typeName = target->component->GetTypeName();
        schema.fields = target->component->DescribeFields();
        schema.singleton = ComponentRegistry::Instance().IsSingleton(schema.typeName);
        // Since 1.25.0: a Prefab field also says which prefab its value names now, by path, for display
        const nlohmann::json saved = target->component->Serialize();
        const nlohmann::json *scriptData =
            saved.contains("scriptData") && saved.at("scriptData").is_object() ? &saved.at("scriptData") : nullptr;
        for (FieldInfo &field : schema.fields)
        {
            if (field.kind != FieldKind::PrefabRef || scriptData == nullptr || !scriptData->contains(field.name))
            {
                continue;
            }
            const nlohmann::json &value = scriptData->at(field.name);
            const auto uuid = value.is_string() ? Math::UUID::FromString(value.get<std::string>()) : std::nullopt;
            if (const IO::AssetMetadata *meta = uuid ? IO::ResourceLoader::Instance().GetMetadata(*uuid) : nullptr)
            {
                field.assetPath = meta->resourcePath.ToString();
            }
        }

        BufferWriter response;
        WriteLuaFields(response, schema.ToJson());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetAnimations(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetAnimationsCmd cmd = GetAnimationsCmd::Deserialize(reader);
        const auto animator = FindAnimator(cmd.entityId, cmd.componentId);
        if (!animator)
        {
            SendError(clientSocket, animator.error());
            return;
        }
        nlohmann::json info{{"clips", nlohmann::json::array()}, {"clip", ""}, {"time", 0.0f}};
        for (const std::shared_ptr<Animation::AnimationClip> &clip : (*animator)->GetClips())
        {
            if (clip)
            {
                info["clips"].push_back({{"name", clip->GetName()}, {"duration", clip->GetDuration()}});
            }
        }
        if (_animationPreview && _animationPreview->componentId == (*animator)->GetUUID().ToString())
        {
            info["clip"] = _animationPreview->clip;
            info["time"] = _animationPreview->time;
        }
        BufferWriter response;
        WriteAnimations(response, info);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandlePreviewAnimation(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        if (_playMode)
        {
            SendError(clientSocket, "Animations are not previewed in a play host");
            return;
        }
        BufferReader reader(payload);
        const PreviewAnimationCmd cmd = PreviewAnimationCmd::Deserialize(reader);
        std::optional<AnimationPreview> preview;
        if (!cmd.clip.empty())
        {
            if (!Animation::Animator::IsInBuild())
            {
                SendError(clientSocket, "This build has no animation module");
                return;
            }
            const auto animator = FindAnimator(cmd.entityId, cmd.componentId);
            if (!animator)
            {
                SendError(clientSocket, animator.error());
                return;
            }
            const Animation::AnimationClip *const clip = FindClip(**animator, cmd.clip);
            if (clip == nullptr)
            {
                SendError(clientSocket, "The Animator has no clip named '" + SanitizeForLog(cmd.clip) + "'");
                return;
            }
            if (!std::isfinite(cmd.time))
            {
                SendError(clientSocket, "time must be a finite number of seconds");
                return;
            }
            // The ids spelled the one way, for GetAnimations
            preview = AnimationPreview{(*animator)->GetGameObject().GetUUID().ToString(), (*animator)->GetUUID().ToString(), cmd.clip,
                                       std::clamp(cmd.time, 0.0f, clip->GetDuration())};
        }
        if (preview != _animationPreview)
        {
            _animationPreview = std::move(preview);
            NoteViewChanged();
        }
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetDecisions(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetDecisionsCmd cmd = GetDecisionsCmd::Deserialize(reader);
        const auto target = FindComponentTarget(cmd.entityId, cmd.componentId);
        if (!target)
        {
            SendError(clientSocket, target.error());
            return;
        }
        auto *const script = dynamic_cast<Scripting::LuaComponent *>(target->component);
        if (script == nullptr)
        {
            SendError(clientSocket, std::format("Component {} is a {}, not a LuaComponent", SanitizeForLog(cmd.componentId),
                                                SanitizeForLog(target->component->GetTypeName())));
            return;
        }
        // Polled: nothing here logs (IsPolledCommand)
        BufferWriter response;
        WriteDecisions(response, script->DescribeDecisions());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleListEditorExtensions(int clientSocket)
    {
        // What was captured at load: no Lua runs. Without --editor-extensions the answer says so (not an error), so a
        // client can ask any host and show or hide its Tools menu.
        BufferWriter response;
        WriteEditorExtensions(response, _extensions ? _extensions->DescribeJson() : ExtensionHost::DisabledDescribeJson());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetEditorUi(int clientSocket)
    {
        BufferWriter response;
        WriteEditorUi(response, _extensions ? _extensions->UiJson() : ExtensionHost::DisabledUiJson());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleReloadEditorExtensions(int clientSocket)
    {
        if (!_extensions)
        {
            SendResponse(clientSocket,
                         BuildDenial(Protocol::ErrorCodeExtensionsDisabled,
                                     "Editor extensions are not enabled on this host (it was not started with "
                                     "--editor-extensions)"));
            return;
        }
        // Every file is evaluated again, each off this thread under its own deadline; the new registry replaces the old
        // one, uiRevision moves on and extensionsChanged follows (the extension host's changed callback)
        _extensions->Reload();
        BufferWriter response;
        WriteEditorExtensions(response, _extensions->DescribeJson());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleCreateScript(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        auto cmd = CreateScriptCmd::Deserialize(reader);

        BufferWriter response;

        try
        {
            std::string scriptTemplate = Scripting::MakeLuaScriptTemplate(cmd.name);
            WriteScriptData(response, scriptTemplate);
            ServerLog::Info("Generated script template for: " + SanitizeForLog(cmd.name));
        }
        catch (const std::exception &e)
        {
            WriteError(response, ClientText::Failure("Failed to create script", "the script could not be made", e.what()));
        }

        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    void EditorServer::HandleRescanAssets(int clientSocket)
    {
        ApplyAssetChanges(IO::ResourceLoader::Instance().RescanAssets());

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, {response.Data().begin(), response.Data().end()});
    }

    // ==================== Assets and the file watcher (#81, E8) ====================

    bool EditorServer::IsValidAssetName(const std::string_view name)
    {
        if (name.empty() || name.size() > 255 || name == "." || name == "..")
        {
            return false;
        }
        for (const char c : name)
        {
            const auto byte = static_cast<unsigned char>(c);
            if (byte < 0x20 || byte == 0x7F || std::string_view("<>:\"|?*\\/").find(c) != std::string_view::npos)
            {
                return false;
            }
        }
        if (name.back() == '.' || name.back() == ' ')
        {
            return false;
        }
        // A Windows device name, whatever follows its dot ("nul.txt" is the device too)
        std::string stem = LowerAscii(name.substr(0, name.find('.')));
        while (!stem.empty() && stem.back() == ' ')
        {
            stem.pop_back();
        }
        if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
        {
            return false;
        }
        return !((stem.starts_with("com") || stem.starts_with("lpt")) && stem.size() == 4 && stem[3] >= '1' &&
                 stem[3] <= '9');
    }

    bool EditorServer::IsTextAssetPath(const std::string_view path)
    {
        const std::size_t dot = path.rfind('.');
        const std::size_t slash = path.find_last_of('/');
        if (dot == std::string_view::npos || (slash != std::string_view::npos && dot < slash))
        {
            return false;
        }
        const std::string extension = LowerAscii(path.substr(dot));
        return std::ranges::find(TextAssetExtensions, std::string_view(extension)) != TextAssetExtensions.end();
    }

    bool EditorServer::IsValidUtf8(const std::string_view text)
    {
        std::size_t i = 0;
        const std::size_t size = text.size();
        while (i < size)
        {
            const auto lead = static_cast<unsigned char>(text[i]);
            if (lead < 0x80)
            {
                ++i;
                continue;
            }
            std::size_t extra = 0;
            std::uint32_t codePoint = 0;
            std::uint32_t minimum = 0;
            if ((lead & 0xE0) == 0xC0)
            {
                extra = 1;
                codePoint = lead & 0x1Fu;
                minimum = 0x80;
            }
            else if ((lead & 0xF0) == 0xE0)
            {
                extra = 2;
                codePoint = lead & 0x0Fu;
                minimum = 0x800;
            }
            else if ((lead & 0xF8) == 0xF0)
            {
                extra = 3;
                codePoint = lead & 0x07u;
                minimum = 0x10000;
            }
            else
            {
                return false;
            }
            if (size - i <= extra)
            {
                return false;
            }
            for (std::size_t k = 1; k <= extra; ++k)
            {
                const auto next = static_cast<unsigned char>(text[i + k]);
                if ((next & 0xC0) != 0x80)
                {
                    return false;
                }
                codePoint = (codePoint << 6) | (next & 0x3Fu);
            }
            if (codePoint < minimum || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF))
            {
                return false;
            }
            i += extra + 1;
        }
        return true;
    }

    std::expected<ResolvedScenePath, std::string> EditorServer::ResolveAssetPath(
        const std::filesystem::path &assetsRoot, const std::string &path, const bool allowRoot)
    {
        const std::string shown = SanitizeForLog(path);
        if (!path.starts_with("res://") || path.find('\0') != std::string::npos)
        {
            return std::unexpected(std::format("Not an asset path: '{}' (expected res://<folder>/<name>)", shown));
        }
        const IO::ResourcePath resourcePath(path);
        const std::string &relativeText = resourcePath.GetPath();

        std::error_code error;
        const std::filesystem::path root = std::filesystem::weakly_canonical(assetsRoot, error);
        if (error)
        {
            return std::unexpected("The project's assets folder can't be resolved");
        }
        if (relativeText.empty())
        {
            if (!allowRoot)
            {
                return std::unexpected(std::format("Not a path inside the assets folder: '{}'", shown));
            }
            return ResolvedScenePath{IO::ResourcePath(IO::PathType::Resource, ""), root};
        }

        // Every part is a name a file can have: this rules out "..", a drive ("C:"), an NTFS stream ("name:stream")
        // and the characters and device names Windows refuses
        for (std::size_t start = 0; start <= relativeText.size();)
        {
            std::size_t end = relativeText.find('/', start);
            if (end == std::string::npos)
            {
                end = relativeText.size();
            }
            const std::string part = relativeText.substr(start, end - start);
            if (!IsValidAssetName(part))
            {
                return std::unexpected(std::format("Not a valid asset path: '{}' ('{}' isn't a name a file can have)",
                                                   shown, SanitizeForLog(part)));
            }
            start = end + 1;
        }

        // Lexically inside the assets folder, then also with symlinks resolved for the part that exists (as
        // ResolveScenePath does), so a link inside assets/ can't lead a read or write elsewhere
        const std::filesystem::path relative = FromUtf8(relativeText);
        const std::filesystem::path file = (root / relative).lexically_normal();
        const std::filesystem::path parent = std::filesystem::weakly_canonical(file.parent_path(), error);
        if (error)
        {
            return std::unexpected(std::format("Can't resolve the folder of '{}'", shown));
        }
        const auto outside = [](const std::filesystem::path &fromRoot)
        {
            return fromRoot.empty() || *fromRoot.begin() == "..";
        };
        const std::filesystem::path lexical = file.lexically_relative(root);
        const std::filesystem::path resolvedParent = parent.lexically_relative(root);
        if (outside(lexical) || (resolvedParent != "." && outside(resolvedParent)))
        {
            return std::unexpected(std::format("Not a path inside the project's assets folder: '{}'", shown));
        }

        // An existing file or folder is resolved itself too (a symlink in the way can't lead out of the folder), and
        // the path takes the spelling the file system has
        std::filesystem::path target = parent / file.filename();
        if (std::error_code existsError; std::filesystem::exists(target, existsError))
        {
            target = std::filesystem::weakly_canonical(target, error);
            if (error)
            {
                return std::unexpected(std::format("Can't resolve '{}'", shown));
            }
        }
        const std::filesystem::path fromRoot = target.lexically_relative(root);
        if (outside(fromRoot))
        {
            return std::unexpected(std::format("Not a path inside the project's assets folder: '{}'", shown));
        }
        return ResolvedScenePath{IO::ResourcePath(IO::PathType::Resource, IO::PathToUtf8(fromRoot)), std::move(target)};
    }

    void EditorServer::ReloadLoadedAsset(const IO::ResourcePath &path)
    {
        auto &loader = IO::ResourceLoader::Instance();
        try
        {
            const std::shared_ptr<Base::Asset> held = loader.GetCached<Base::Asset>(path);
            if (!held)
            {
                return; // nothing was made from the old file: the next load reads the new one
            }
            if (const auto script = std::dynamic_pointer_cast<LuaScript>(held))
            {
                // The same object stays in the cache: LuaComponents point at it, and ReloadModule makes them rebuild
                // their instances from its source. An error in the new source is logged by the runtime.
                auto text = ReadTextFile(loader.Resolve(path));
                if (!text)
                {
                    ServerLog::PublicWarn("Can't reload " + path.ToString() + ": " + text.error());
                    return;
                }
                script->SetSourceCode(*text);
                Scripting::LuaRuntime::Instance().ReloadModule(path, script.get());
                return;
            }
            if (const auto shader = std::dynamic_pointer_cast<Rendering::Shader>(held))
            {
                // In place, like a script: the Materials that use it hold this object, and a successful Load bumps its version,
                // which remakes their GPU materials on the next draw (the new cooked payload is read then)
                if (!shader->Load(loader.Resolve(path)))
                {
                    ServerLog::PublicWarn("Can't reload " + path.ToString() + ": its header is not valid");
                }
                return;
            }
            (void)loader.Reload(path);
        }
        catch (const std::exception &e)
        {
            ServerLog::PublicError(std::format("Can't reload {}: {}", path.ToString(), SanitizeForLog(e.what(), 300)));
        }
        catch (...)
        {
            ServerLog::PublicError("Can't reload " + path.ToString());
        }
    }

    void EditorServer::ApplyAssetChanges(const IO::ResourceLoader::RescanResult &changes, const nlohmann::json *moved)
    {
        if (changes.Empty())
        {
            return;
        }
        // Prefab links: the content each changed prefab had before the reload below, which is what the open scene's
        // instances of it were expanded from (PropagatePrefabChanges compares them with it)
        std::unordered_map<std::string, nlohmann::json> previousPrefabs;
        for (const IO::ResourcePath &path : changes.modified)
        {
            std::string extension = path.GetExtension();
            std::ranges::transform(extension, extension.begin(), [](const unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (extension != PrefabFile::Extension)
            {
                continue;
            }
            if (const auto held = IO::ResourceLoader::Instance().GetCached<PrefabFile>(path))
            {
                if (const auto root = held->GetData().find("rootObject"); root != held->GetData().end() && root->is_object())
                {
                    previousPrefabs.emplace(held->GetUUID().ToString(), JsonLimits::IterativeCopy(*root));
                }
            }
        }
        // A .n2shader is cooked before the assets are reloaded, so the reload reads its new payload
        CookChangedShaders(changes);
        for (const IO::ResourcePath &path : changes.modified)
        {
            ReloadLoadedAsset(path);
        }
        // An asset the scene draws (a texture, a mesh) may have changed
        NoteViewChanged();
        nlohmann::json event{{"added", PathStrings(changes.added)},
                             {"removed", PathStrings(changes.removed)},
                             {"modified", PathStrings(changes.modified)}};
        if (moved != nullptr)
        {
            // MoveAsset's: the pairs, beside the old paths in removed and the new ones in added (what a client that
            // doesn't know moved refreshes from)
            event["moved"] = *moved;
        }
        _events.Push("assetsChanged", std::move(event));
        // A prefab stage's file moved, changed or went away
        CheckPrefabStageFile();
        if (!previousPrefabs.empty())
        {
            PropagatePrefabChanges(std::move(previousPrefabs));
        }
        if (_extensions != nullptr)
        {
            // OnAssetsChanged (E-X6): after the reload and the event, as a call of its own; each list is cut to what a hook is
            // given. A hook cannot fail this: RunExtensionHook logs and counts, and returns.
            const auto capped = [](std::vector<std::string> paths)
            {
                if (paths.size() > ExtensionHost::MaxHookAssetPaths)
                {
                    paths.resize(ExtensionHost::MaxHookAssetPaths);
                }
                return paths;
            };
            nlohmann::json info{{"added", capped(PathStrings(changes.added))},
                                {"removed", capped(PathStrings(changes.removed))},
                                {"modified", capped(PathStrings(changes.modified))}};
            if (moved != nullptr)
            {
                nlohmann::json pairs = *moved;
                if (pairs.size() > ExtensionHost::MaxHookAssetPaths)
                {
                    pairs.erase(pairs.begin() + static_cast<std::ptrdiff_t>(ExtensionHost::MaxHookAssetPaths), pairs.end());
                }
                info["moved"] = std::move(pairs);
            }
            (void)RunExtensionHook("OnAssetsChanged", info);
        }
    }

    void EditorServer::NoteAssetWritten(const IO::ResourcePath &path, const bool force)
    {
        IO::ResourceLoader::RescanResult changes;
        switch (IO::ResourceLoader::Instance().RefreshAsset(path))
        {
        case IO::ResourceLoader::RefreshResult::Added:
            changes.added.push_back(path);
            break;
        case IO::ResourceLoader::RefreshResult::Modified:
            changes.modified.push_back(path);
            break;
        case IO::ResourceLoader::RefreshResult::Unchanged:
            if (force)
            {
                changes.modified.push_back(path);
            }
            break;
        case IO::ResourceLoader::RefreshResult::Missing:
            break; // no loader for its extension: not an asset
        }
        ApplyAssetChanges(changes);
    }

    bool EditorServer::PollAssets()
    {
        if (!_project)
        {
            return false;
        }
        auto &loader = IO::ResourceLoader::Instance();
        try
        {
            if (!loader.AssetsChangedOnDisk())
            {
                return false;
            }
            const IO::ResourceLoader::RescanResult changes = loader.RescanAssets();
            ApplyAssetChanges(changes);
            _assetPollFailureLogged = false;
            return !changes.Empty();
        }
        catch (const std::exception &e)
        {
            // The folder changed under the scan (a delete, a rename): the next check tries again. Said once, so a
            // folder that stays unreadable doesn't log every second.
            if (!_assetPollFailureLogged)
            {
                _assetPollFailureLogged = true;
                ServerLog::Warn(std::format("The asset watcher couldn't scan the assets folder: {}",
                                         SanitizeForLog(e.what(), 300)));
            }
            return false;
        }
    }

    bool EditorServer::PollAssetsIfDue()
    {
        // A play host doesn't watch: the host that edits owns the asset files and the state kept about them
        if (!_watchAssets || !_project || !_clientConnected || _playMode)
        {
            return false;
        }
        const auto now = _assetPollClock ? _assetPollClock() : std::chrono::steady_clock::now();
        if (_lastAssetPoll && now - *_lastAssetPoll < _assetPollInterval)
        {
            return false;
        }
        _lastAssetPoll = now;
        // A reload the poll triggers reads declarations on this thread too: one allowance for all of them
        const Scripting::ScriptDeclarationCache::CommandBudget evaluationBudget;
        return PollAssets();
    }

    void EditorServer::HandleListAssets(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const ListAssetsCmd cmd = ListAssetsCmd::Deserialize(reader);
        // Never logs (a polled-rate command): a refusal is the Error response
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const auto resolved =
            ResolveAssetPath(_project->root / "assets", cmd.folder.empty() ? std::string("res://") : cmd.folder, true);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        std::error_code error;
        if (!std::filesystem::is_directory(resolved->file, error))
        {
            SendError(clientSocket, "Not a folder: " + SanitizeForLog(cmd.folder));
            return;
        }
        // "" for the assets folder itself, else the folder's path under it, as the file system spells it
        const std::string prefix = resolved->resourcePath.GetPath();

        // Folders come from the file system (the metadata doesn't know empty ones); links are left out, so a link
        // can't lead the walk out of the project
        std::vector<std::string> folderPaths;
        std::filesystem::recursive_directory_iterator it(resolved->file,
                                                         std::filesystem::directory_options::skip_permission_denied, error);
        const std::filesystem::recursive_directory_iterator end;
        for (; !error && it != end; it.increment(error))
        {
            const std::filesystem::directory_entry &entry = *it;
            std::error_code entryError;
            if (entry.is_symlink(entryError))
            {
                it.disable_recursion_pending();
                continue;
            }
            if (!entry.is_directory(entryError))
            {
                continue;
            }
            if (!cmd.recursive)
            {
                it.disable_recursion_pending();
            }
            const std::string relative = IO::PathToUtf8(entry.path().lexically_relative(resolved->file));
            folderPaths.push_back("res://" + (prefix.empty() ? relative : prefix + "/" + relative));
        }
        std::sort(folderPaths.begin(), folderPaths.end());

        std::vector<IO::AssetMetadata> metas = IO::ResourceLoader::Instance().GetAllAssets();
        std::erase_if(metas, [&](const IO::AssetMetadata &meta)
        {
            if (meta.resourcePath.GetType() != IO::PathType::Resource)
            {
                return true;
            }
            const std::string &assetPath = meta.resourcePath.GetPath();
            std::size_t nameStart = 0;
            if (!prefix.empty())
            {
                if (assetPath.size() <= prefix.size() || !assetPath.starts_with(prefix) ||
                    assetPath[prefix.size()] != '/')
                {
                    return true;
                }
                nameStart = prefix.size() + 1;
            }
            // Its own file, or (recursive) anywhere below
            return !cmd.recursive && assetPath.find('/', nameStart) != std::string::npos;
        });
        std::sort(metas.begin(), metas.end(), [](const IO::AssetMetadata &a, const IO::AssetMetadata &b)
        {
            return a.resourcePath.GetPath() < b.resourcePath.GetPath();
        });

        nlohmann::json folders = nlohmann::json::array();
        for (std::string &folder : folderPaths)
        {
            folders.push_back(std::move(folder));
        }
        nlohmann::json assets = nlohmann::json::array();
        for (const IO::AssetMetadata &meta : metas)
        {
            assets.push_back(AssetInfoJson(meta));
        }

        BufferWriter response;
        WriteAssetList(response, folders, assets);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetAssetInfo(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetAssetInfoCmd cmd = GetAssetInfoCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        auto &loader = IO::ResourceLoader::Instance();

        const IO::AssetMetadata *meta = nullptr;
        if (cmd.uuidOrPath.starts_with("res://"))
        {
            const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.uuidOrPath);
            if (!resolved)
            {
                SendError(clientSocket, resolved.error());
                return;
            }
            meta = loader.GetMetadata(resolved->resourcePath);
            if (meta == nullptr)
            {
                SendError(clientSocket, "Not an asset: " + SanitizeForLog(resolved->resourcePath.ToString()));
                return;
            }
        }
        else if (const auto uuid = Math::UUID::FromString(cmd.uuidOrPath); uuid.has_value())
        {
            meta = loader.GetMetadata(uuid.value());
            if (meta == nullptr)
            {
                if (const auto *location = loader.FindSubAssetLocation(uuid.value()))
                {
                    SendError(clientSocket, std::format("{} is a part of {} ({}): ask for the file",
                                                        uuid.value().ToString(), location->parent.ToString(),
                                                        SanitizeForLog(location->key)));
                }
                else
                {
                    SendError(clientSocket, "No asset has the UUID " + uuid.value().ToString());
                }
                return;
            }
        }
        else
        {
            SendError(clientSocket, "Expected a res:// path or an asset UUID: " + SanitizeForLog(cmd.uuidOrPath));
            return;
        }

        nlohmann::json info = AssetInfoJson(*meta);
        // The import settings, without the sub-asset index (it is listed as subAssets)
        nlohmann::json customData = meta->customData.is_object() ? meta->customData : nlohmann::json::object();
        customData.erase("subAssets");
        customData.erase("subAssetsSource");
        info["customData"] = std::move(customData);
        info["loaded"] = loader.GetCached<Base::Asset>(meta->resourcePath) != nullptr;

        BufferWriter response;
        WriteAssetDetail(response, info);
        SendResponse(clientSocket, response.Release());
    }

    // ==================== User shaders (1.32.0) ====================

    void EditorServer::CookChangedShaders(const IO::ResourceLoader::RescanResult &changes)
    {
        for (const auto *list : {&changes.added, &changes.modified})
        {
            for (const IO::ResourcePath &path : *list)
            {
                if (LowerAscii(path.GetExtension()) == ".n2shader")
                {
                    CookShaderAsset(path);
                }
            }
        }
    }

    void EditorServer::CookShaderAsset(const IO::ResourcePath &path)
    {
        if (!_project)
        {
            return;
        }
        auto &loader = IO::ResourceLoader::Instance();
        const IO::AssetMetadata *meta = loader.GetMetadata(path);
        if (meta == nullptr || meta->resourceType != Rendering::Shader::ResourceTypeName)
        {
            return;
        }
        if (!_shaderTooling)
        {
            _shaderTooling = ShaderCook::FindTooling({_project->root, std::filesystem::current_path()});
        }
        // The payload of the renderer this host draws with; without one (a headless host, the software renderer) the file is only
        // checked, so its errors still show
        std::string targets = "vulkan";
        bool write = false;
        if (Renderer::Common::IRenderer *renderer = Application::GetInstance().GetWindow().GetRenderer(); renderer != nullptr)
        {
            if (const auto target = renderer->GetUserShaderTarget())
            {
                targets = *target == Renderer::Common::UserShaderTarget::Vulkan   ? "vulkan"
                          : *target == Renderer::Common::UserShaderTarget::WebGpu ? "webgpu"
                                                                                   : "gl";
                write = true;
            }
        }
        const std::string shown = SanitizeForLog(path.ToString());
        const std::string assetPath = "assets/" + path.GetPath();
        const std::filesystem::path outDir =
            write ? loader.GetMetadataRoot() / "shaders" / meta->uuid.ToString() : std::filesystem::path();
        ShaderCook::CookResult result = ShaderCook::Cook(*_shaderTooling, _project->root, assetPath, targets, outDir);
        if (result.ok)
        {
            ServerLog::Info((write ? "Cooked " : "Checked ") + shown + " for " + targets);
        }
        else
        {
            ServerLog::PublicWarn("The shader " + shown + " did not cook: " + SanitizeForLog(result.summary, 400));
        }
        ShaderCookState &state = _shaderCooks[meta->uuid.ToString()];
        state.ran = result.ran;
        state.ok = result.ok;
        state.lines = std::move(result.lines);
        state.summary = std::move(result.summary);
    }

    void EditorServer::HandleGetShaderInfo(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetShaderInfoCmd cmd = GetShaderInfoCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        auto &loader = IO::ResourceLoader::Instance();
        const IO::AssetMetadata *meta = nullptr;
        if (cmd.uuidOrPath.starts_with("res://"))
        {
            const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.uuidOrPath);
            if (!resolved)
            {
                SendError(clientSocket, resolved.error());
                return;
            }
            meta = loader.GetMetadata(resolved->resourcePath);
        }
        else if (const auto uuid = Math::UUID::FromString(cmd.uuidOrPath); uuid.has_value())
        {
            meta = loader.GetMetadata(uuid.value());
        }
        else
        {
            SendError(clientSocket, "Expected a res:// path or an asset UUID: " + SanitizeForLog(cmd.uuidOrPath));
            return;
        }
        if (meta == nullptr || meta->resourceType != Rendering::Shader::ResourceTypeName)
        {
            SendError(clientSocket, "Not a shader asset: " + SanitizeForLog(cmd.uuidOrPath));
            return;
        }

        nlohmann::json info{{"path", meta->resourcePath.ToString()}, {"uuid", meta->uuid.ToString()}};
        nlohmann::json cook{{"targets", nlohmann::json::array()}, {"diagnostics", nlohmann::json::array()}};
        std::string status = "not-cooked";
        std::string message;

        // The header: the asset as the engine holds it (loaded for this answer when nothing has used it yet)
        std::shared_ptr<Rendering::Shader> shader;
        try
        {
            shader = loader.Load<Rendering::Shader>(meta->resourcePath);
        }
        catch (const std::exception &e)
        {
            message = SanitizeForLog(e.what(), 400);
        }
        if (!shader)
        {
            info["name"] = meta->resourcePath.GetStem();
            info["usesLighting"] = false;
            info["state"] = nlohmann::json::object();
            info["params"] = nlohmann::json::array();
            status = "failed";
            if (message.empty())
            {
                message = "the shader's header could not be read (see the host log)";
            }
        }
        else
        {
            using Rendering::ShaderParamType;
            static constexpr std::array<std::string_view, 12> typeNames{"float", "int", "bool", "vec2", "vec3", "vec4", "color", "texture", "mat3", "mat4", "cube", "texture3d"};
            info["name"] = shader->GetName();
            info["usesLighting"] = shader->UsesLighting();
            nlohmann::json state = nlohmann::json::object();
            const Rendering::ShaderStateHints &hints = shader->GetStateHints();
            if (hints.blend) state["blend"] = *hints.blend;
            if (hints.cull) state["cull"] = *hints.cull;
            if (hints.depthWrite) state["depthWrite"] = *hints.depthWrite;
            if (hints.queue) state["queue"] = *hints.queue;
            info["state"] = std::move(state);
            nlohmann::json params = nlohmann::json::array();
            for (const Rendering::ShaderParam &param : shader->GetParams())
            {
                nlohmann::json entry{{"name", param.name}, {"type", typeNames[static_cast<std::size_t>(param.type)]}};
                switch (param.type)
                {
                case ShaderParamType::Float: entry["default"] = param.defaultValue[0]; break;
                case ShaderParamType::Int: entry["default"] = static_cast<int>(param.defaultValue[0]); break;
                case ShaderParamType::Bool: entry["default"] = param.defaultValue[0] != 0.0f; break;
                case ShaderParamType::Vec2: entry["default"] = std::vector<float>{param.defaultValue[0], param.defaultValue[1]}; break;
                case ShaderParamType::Vec3:
                    entry["default"] = std::vector<float>{param.defaultValue[0], param.defaultValue[1], param.defaultValue[2]};
                    break;
                case ShaderParamType::Vec4:
                case ShaderParamType::Color: entry["default"] = param.defaultValue; break;
                case ShaderParamType::Texture:
                case ShaderParamType::Cube:
                case ShaderParamType::Texture3D:
                    entry["default"] = param.defaultTexture;
                    entry["slot"] = param.slot;
                    break;
                case ShaderParamType::Mat3: entry["default"] = std::vector<float>{1, 0, 0, 0, 1, 0, 0, 0, 1}; break;
                case ShaderParamType::Mat4: entry["default"] = std::vector<float>{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; break;
                }
                if (!param.label.empty()) entry["label"] = param.label;
                if (param.min) entry["min"] = *param.min;
                if (param.max) entry["max"] = *param.max;
                params.push_back(std::move(entry));
            }
            info["params"] = std::move(params);

            // The cooked data: which payloads the manifest has, and whether the host's renderer could use them
            const std::filesystem::path directory = shader->GetCookedDirectory();
            if (const auto manifestText = IO::Vfs::Instance().ReadText(directory / "manifest.json"))
            {
                try
                {
                    const nlohmann::json manifest = nlohmann::json::parse(*manifestText);
                    for (const auto &[name, value] : manifest.at("payloads").items())
                    {
                        cook["targets"].push_back(name);
                    }
                }
                catch (const std::exception &)
                {
                    message = "the cooked manifest is not valid JSON";
                }
            }
            if (Renderer::Common::IRenderer *renderer = Application::GetInstance().GetWindow().GetRenderer(); renderer != nullptr)
            {
                if (const auto target = renderer->GetUserShaderTarget())
                {
                    std::string reason;
                    if (shader->MakeBlob(*target, reason))
                    {
                        status = "cooked";
                    }
                    else
                    {
                        status = reason.find("stale") != std::string::npos ? "stale" : "not-cooked";
                        message = SanitizeForLog(reason, 400);
                    }
                }
            }
            else if (!cook["targets"].empty())
            {
                status = "cooked";
            }
        }

        // The last cook this host ran decides over a stale or missing payload: its diagnostics are what the author fixes
        if (const auto last = _shaderCooks.find(meta->uuid.ToString()); last != _shaderCooks.end())
        {
            const ShaderCookState &state = last->second;
            for (const std::string &line : state.lines)
            {
                cook["diagnostics"].push_back(SanitizeForLog(line, 600));
            }
            if (!state.ran)
            {
                if (status != "cooked")
                {
                    status = "unavailable";
                    message = SanitizeForLog(state.summary, 400);
                }
            }
            else if (!state.ok)
            {
                status = "failed";
                message = SanitizeForLog(state.summary, 400);
            }
        }
        cook["status"] = status;
        if (!message.empty())
        {
            cook["message"] = message;
        }
        info["cook"] = std::move(cook);

        BufferWriter response;
        WriteShaderInfo(response, info);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetImportSettings(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetImportSettingsCmd cmd = SetImportSettingsCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        if (!cmd.customData.is_object())
        {
            SendError(clientSocket, "customData must be a JSON object");
            return;
        }
        const std::size_t size = cmd.customData.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace).size();
        if (size > MaxImportSettingsBytes)
        {
            SendError(clientSocket, std::format("customData is {} bytes of JSON; at most {} are accepted", size,
                                                MaxImportSettingsBytes));
            return;
        }
        const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.path);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        auto &loader = IO::ResourceLoader::Instance();
        if (!loader.Exists(resolved->resourcePath))
        {
            SendError(clientSocket, "Not an asset: " + SanitizeForLog(resolved->resourcePath.ToString()));
            return;
        }
        if (auto saved = loader.SetImportSettings(resolved->resourcePath, cmd.customData); !saved)
        {
            SendError(clientSocket,
                      ClientText::Failure("Couldn't change the import settings of " + SanitizeForLog(resolved->resourcePath.ToString()),
                                          "the settings could not be saved", saved.error()));
            return;
        }

        // An asset made with the old settings is dropped, so the next use loads it with the new ones. A script has no
        // import settings, and LuaComponents point at its object, so it is never dropped.
        const std::shared_ptr<Base::Asset> held = loader.GetCached<Base::Asset>(resolved->resourcePath);
        if (held && std::dynamic_pointer_cast<LuaScript>(held) == nullptr)
        {
            (void)loader.Reload(resolved->resourcePath);
        }
        NoteViewChanged();
        _events.Push("assetsChanged", nlohmann::json{{"added", nlohmann::json::array()},
                                                     {"removed", nlohmann::json::array()},
                                                     {"modified", nlohmann::json::array({resolved->resourcePath.ToString()})}});
        ServerLog::PublicInfo("Changed the import settings of " + resolved->resourcePath.ToString());

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleReadTextAsset(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const ReadTextAssetCmd cmd = ReadTextAssetCmd::Deserialize(reader);
        // Never logs (a polled-rate command): a refusal is the Error response
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.path);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        if (!IsTextAssetPath(resolved->resourcePath.GetPath()))
        {
            SendError(clientSocket, "Not a text asset: " + shown + " (its extension isn't one ReadTextAsset reads)");
            return;
        }
        std::error_code error;
        if (!std::filesystem::is_regular_file(resolved->file, error))
        {
            SendError(clientSocket, "File not found: " + shown);
            return;
        }
        const std::uintmax_t fileSize = std::filesystem::file_size(resolved->file, error);
        if (error || fileSize > MaxTextAssetBytes)
        {
            SendError(clientSocket, std::format("{} is too large to read as text (at most {} bytes)", shown,
                                                MaxTextAssetBytes));
            return;
        }
        auto text = ReadTextFile(resolved->file);
        if (!text)
        {
            SendError(clientSocket, "Couldn't read " + shown + ": " + text.error()); // a stable reason, no path
            return;
        }
        if (!IsValidUtf8(*text))
        {
            SendError(clientSocket, shown + " isn't valid UTF-8 text");
            return;
        }

        BufferWriter response;
        WriteTextData(response, *text);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleWriteTextAsset(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const WriteTextAssetCmd cmd = WriteTextAssetCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.path);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        if (!IsTextAssetPath(resolved->resourcePath.GetPath()))
        {
            SendError(clientSocket, "Not a text asset: " + shown + " (its extension isn't one WriteTextAsset writes)");
            return;
        }
        if (cmd.text.size() > MaxTextAssetBytes)
        {
            SendError(clientSocket, std::format("The text is {} bytes; at most {} are accepted", cmd.text.size(),
                                                MaxTextAssetBytes));
            return;
        }
        if (cmd.text.find('\0') != std::string::npos || !IsValidUtf8(cmd.text))
        {
            SendError(clientSocket, "The text must be valid UTF-8 without NUL characters");
            return;
        }
        if (resolved->resourcePath.ToString() == ProtectedScenePath())
        {
            SendError(clientSocket, shown + " is the open scene's file: save the scene with SaveSceneToFile");
            return;
        }
        std::error_code error;
        if (std::filesystem::exists(resolved->file, error) && !std::filesystem::is_regular_file(resolved->file, error))
        {
            SendError(clientSocket, shown + " isn't a file");
            return;
        }
        if (!std::filesystem::is_directory(resolved->file.parent_path(), error))
        {
            SendError(clientSocket, "The folder of " + shown + " doesn't exist (create it with CreateFolder)");
            return;
        }
        if (auto written = IO::WriteTextFileAtomically(resolved->file, cmd.text); !written)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't write " + shown, "the file could not be written", written.error()));
            return;
        }
        NoteAssetWritten(resolved->resourcePath, true);
        ServerLog::Info("Wrote " + shown);

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleCreateScriptAsset(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const CreateScriptAssetCmd cmd = CreateScriptAssetCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.path);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        if (LowerAscii(resolved->resourcePath.GetExtension()) != ".lua" || resolved->resourcePath.GetStem().empty())
        {
            SendError(clientSocket, "A script's path must end in .lua: " + shown);
            return;
        }
        std::error_code error;
        if (std::filesystem::exists(resolved->file, error))
        {
            SendError(clientSocket, shown + " already exists");
            return;
        }

        const std::string className = cmd.className.empty() ? resolved->resourcePath.GetStem() : cmd.className;
        const std::string scriptText = Scripting::MakeLuaScriptTemplate(className);
        std::filesystem::create_directories(resolved->file.parent_path(), error);
        if (error)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't create the folder of " + shown, ClientText::Reason(error), error.message()));
            return;
        }
        if (auto written = IO::WriteTextFileAtomically(resolved->file, scriptText); !written)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't write " + shown, "the file could not be written", written.error()));
            return;
        }
        NoteAssetWritten(resolved->resourcePath, false);
        ServerLog::Info("Created script " + shown);

        const Math::UUID uuid = IO::ResourceLoader::Instance().GetOrMintUUID(resolved->resourcePath);
        BufferWriter response;
        WriteAssetCreated(response, resolved->resourcePath.ToString(), uuid.ToString());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleCreateFolder(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const CreateFolderCmd cmd = CreateFolderCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.path);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        std::error_code error;
        if (std::filesystem::exists(resolved->file, error))
        {
            if (!std::filesystem::is_directory(resolved->file, error))
            {
                SendError(clientSocket, "A file is in the way: " + shown);
                return;
            }
        }
        else
        {
            std::filesystem::create_directories(resolved->file, error);
            if (error)
            {
                SendError(clientSocket, ClientText::Failure("Couldn't create " + shown, ClientText::Reason(error), error.message()));
                return;
            }
            ServerLog::Info("Created folder " + shown);
        }

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    // ==================== Moving assets (protocol 1.24.0) ====================

    std::expected<void, std::string> EditorServer::RenameForMove(const std::filesystem::path &from,
                                                                 const std::filesystem::path &to)
    {
        if (_moveRename)
        {
            return _moveRename(from, to);
        }
        std::error_code error;
        std::error_code sameError;
        if (std::filesystem::exists(to, error) && std::filesystem::equivalent(from, to, sameError) && !sameError)
        {
            // One file or folder under two spellings (a case-only rename on a case-insensitive file system): through a
            // temporary name beside it, as a direct rename onto itself may be refused or do nothing
            std::filesystem::path temporary = from;
            temporary += ".n2move-tmp";
            std::filesystem::rename(from, temporary, error);
            if (!error)
            {
                std::filesystem::rename(temporary, to, error);
                if (error)
                {
                    std::error_code ignored;
                    std::filesystem::rename(temporary, from, ignored);
                }
            }
        }
        else
        {
            error.clear();
            std::filesystem::rename(from, to, error);
        }
        if (error)
        {
            return std::unexpected(ClientText::Failure("", ClientText::Reason(error), error.message()));
        }
        return {};
    }

    namespace
    {
        /// Whether `path` is `prefix` or inside it (both res:// relative paths, already case-folded)
        bool SameOrInside(const std::string &path, const std::string &prefix)
        {
            return path == prefix || (path.size() > prefix.size() && path.starts_with(prefix) && path[prefix.size()] == '/');
        }

        /// The folders above `folder` that don't exist yet, made; the topmost of them (empty when none was missing)
        std::filesystem::path CreateMissingFolders(const std::filesystem::path &folder, std::error_code &error)
        {
            std::filesystem::path topmost;
            for (std::filesystem::path probe = folder; !probe.empty() && !std::filesystem::exists(probe, error);
                 probe = probe.parent_path())
            {
                topmost = probe;
                if (probe == probe.parent_path())
                {
                    break;
                }
            }
            error.clear();
            if (!topmost.empty())
            {
                std::filesystem::create_directories(folder, error);
            }
            return topmost;
        }

        /// Removes `folder` and the folders above it up to `topmost`, while they are empty (what CreateMissingFolders made)
        void RemoveCreatedFolders(const std::filesystem::path &folder, const std::filesystem::path &topmost)
        {
            if (topmost.empty())
            {
                return;
            }
            for (std::filesystem::path probe = folder; !probe.empty(); probe = probe.parent_path())
            {
                std::error_code ignored;
                if (!std::filesystem::is_empty(probe, ignored) || ignored)
                {
                    return;
                }
                std::filesystem::remove(probe, ignored);
                if (probe == topmost || probe == probe.parent_path())
                {
                    return;
                }
            }
        }
    }

    void EditorServer::HandleMoveAsset(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const MoveAssetCmd cmd = MoveAssetCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        auto result = MoveAssets(cmd.moves);
        if (!result)
        {
            SendError(clientSocket, result.error());
            return;
        }
        BufferWriter response;
        WriteAssetsMoved(response, *result);
        SendResponse(clientSocket, response.Release());
    }

    std::expected<nlohmann::json, std::string> EditorServer::MoveAssets(const nlohmann::json &moves)
    {
        if (!moves.is_array() || moves.empty())
        {
            return std::unexpected("moves must be a JSON array of {from, to} objects, at least one");
        }
        if (moves.size() > MaxMoveEntries)
        {
            return std::unexpected(std::format("At most {} moves are accepted in one call; {} were sent", MaxMoveEntries,
                                               moves.size()));
        }

        auto &loader = IO::ResourceLoader::Instance();
        const std::filesystem::path assetsRoot = _project->root / "assets";
        std::error_code error;
        const std::filesystem::path canonicalRoot = std::filesystem::weakly_canonical(assetsRoot, error);
        if (error)
        {
            return std::unexpected("The project's assets folder can't be resolved");
        }

        struct Entry
        {
            IO::ResourcePath from;
            IO::ResourcePath to;
            std::filesystem::path fromFile;
            std::filesystem::path toFile;
            bool folder = false;
        };
        std::vector<Entry> entries;
        entries.reserve(moves.size());
        std::size_t totalAssets = 0;
        // While a prefab stage is open, the parked scene's file (still the open scene's)
        const std::string openScene = ProtectedScenePath();
        const std::string openSceneKey = openScene.empty() ? std::string{} : LowerAscii(IO::ResourcePath(openScene).GetPath());

        // ---- 1. Every entry checked before anything changes ----
        for (std::size_t index = 0; index < moves.size(); ++index)
        {
            const nlohmann::json &move = moves[index];
            if (!move.is_object() || !move.contains("from") || !move.contains("to") || !move.at("from").is_string() ||
                !move.at("to").is_string())
            {
                return std::unexpected(std::format("moves[{}] must be an object with the strings from and to", index));
            }
            const std::string fromText = move.at("from").get<std::string>();
            const std::string toText = move.at("to").get<std::string>();

            const auto from = ResolveAssetPath(assetsRoot, fromText);
            if (!from)
            {
                return std::unexpected(from.error());
            }
            const std::string shownFrom = SanitizeForLog(from->resourcePath.ToString());
            // A link is refused, as ListAssets leaves links out: looked at before links are resolved
            if (std::filesystem::is_symlink(canonicalRoot / FromUtf8(IO::ResourcePath(fromText).GetPath()), error) ||
                std::filesystem::is_symlink(from->file, error))
            {
                return std::unexpected(shownFrom + " is a symbolic link: links are not moved");
            }
            Entry entry;
            entry.from = from->resourcePath;
            entry.fromFile = from->file;
            if (std::filesystem::is_directory(from->file, error))
            {
                entry.folder = true;
            }
            else if (std::filesystem::is_regular_file(from->file, error))
            {
                if (!loader.Exists(from->resourcePath))
                {
                    return std::unexpected("Not an asset: " + shownFrom +
                                           " (a file the engine does not index only moves with its folder)");
                }
            }
            else
            {
                return std::unexpected("Not found: " + shownFrom);
            }

            const auto to = ResolveAssetPath(assetsRoot, toText);
            if (!to)
            {
                return std::unexpected(to.error());
            }
            // The name as the client spelled it: an existing path takes the file system's spelling, which would turn a
            // case-only rename back into the old name
            const std::string newName = IO::ResourcePath(toText).GetFilename();
            std::error_code sameError;
            const bool sameEntry = std::filesystem::exists(to->file, error) &&
                                   std::filesystem::equivalent(from->file, to->file, sameError) && !sameError;
            if (sameEntry)
            {
                if (newName == from->resourcePath.GetFilename())
                {
                    return std::unexpected(shownFrom + " is already there");
                }
                // A case-only rename of the same file or folder
                const std::string folder = to->resourcePath.GetParent().GetPath();
                entry.to = IO::ResourcePath(IO::PathType::Resource, folder.empty() ? newName : folder + "/" + newName);
                entry.toFile = to->file.parent_path() / FromUtf8(newName);
            }
            else
            {
                entry.to = to->resourcePath;
                entry.toFile = to->file;
            }
            const std::string shownTo = SanitizeForLog(entry.to.ToString());
            if (entry.to == entry.from)
            {
                return std::unexpected(shownFrom + " is already there");
            }
            if (!sameEntry && std::filesystem::exists(entry.toFile, error))
            {
                return std::unexpected(std::format("{} already exists: a move never replaces anything", shownTo));
            }
            // Ignoring ASCII case on every platform, so a project moved between file systems never ends up with two names
            // that one of them takes for the same
            const std::string newKey = LowerAscii(entry.to.GetFilename());
            if (std::filesystem::is_directory(entry.toFile.parent_path(), error))
            {
                for (std::filesystem::directory_iterator sibling(entry.toFile.parent_path(), error), end;
                     !error && sibling != end; sibling.increment(error))
                {
                    if (LowerAscii(IO::PathToUtf8(sibling->path().filename())) != newKey)
                    {
                        continue;
                    }
                    std::error_code siblingError;
                    if (!std::filesystem::equivalent(sibling->path(), from->file, siblingError) || siblingError)
                    {
                        return std::unexpected(std::format("{} would clash with {}, which differs only in letter case",
                                                           shownTo, SanitizeForLog(IO::PathToUtf8(sibling->path().filename()))));
                    }
                }
                error.clear();
            }
            if (!entry.folder && LowerAscii(entry.to.GetExtension()) != LowerAscii(entry.from.GetExtension()))
            {
                return std::unexpected(std::format("{} would change its extension (to {}): a move keeps the kind of file",
                                                   shownFrom, shownTo));
            }
            const std::string fromKey = LowerAscii(entry.from.GetPath());
            const std::string toKey = LowerAscii(entry.to.GetPath());
            if (entry.folder && toKey != fromKey && SameOrInside(toKey, fromKey))
            {
                return std::unexpected(std::format("{} can't be moved into itself ({})", shownFrom, shownTo));
            }
            if (!openSceneKey.empty() && SameOrInside(openSceneKey, fromKey))
            {
                return std::unexpected(std::format("{} {} the open scene's file: save the scene elsewhere with "
                                                   "SaveSceneToFile first, or open another scene",
                                                   shownFrom, entry.folder ? "holds" : "is"));
            }
#ifdef _WIN32
            {
                // MAX_PATH less a margin, for the deepest file a folder moves too
                std::size_t longest = entry.toFile.native().size();
                if (entry.folder)
                {
                    for (std::filesystem::recursive_directory_iterator walk(entry.fromFile, error), end;
                         !error && walk != end; walk.increment(error))
                    {
                        const std::size_t length =
                            entry.toFile.native().size() + walk->path().native().size() - entry.fromFile.native().size();
                        longest = std::max(longest, length);
                    }
                    error.clear();
                }
                if (longest > MaxWindowsMovePath)
                {
                    return std::unexpected(std::format("Moving {} to {} would make a path of {} characters; Windows "
                                                       "allows {} here", shownFrom, shownTo, longest, MaxWindowsMovePath));
                }
            }
#endif
            totalAssets += loader.AssetsUnder(entry.from).size();
            if (totalAssets > MaxMovedAssets)
            {
                return std::unexpected(std::format("At most {} assets are moved in one call", MaxMovedAssets));
            }
            entries.push_back(std::move(entry));
        }
        // No entry may touch another's paths: the order they run in would decide the result
        for (std::size_t a = 0; a < entries.size(); ++a)
        {
            for (std::size_t b = a + 1; b < entries.size(); ++b)
            {
                for (const IO::ResourcePath *pathA : {&entries[a].from, &entries[a].to})
                {
                    for (const IO::ResourcePath *pathB : {&entries[b].from, &entries[b].to})
                    {
                        const std::string keyA = LowerAscii(pathA->GetPath());
                        const std::string keyB = LowerAscii(pathB->GetPath());
                        if (SameOrInside(keyA, keyB) || SameOrInside(keyB, keyA))
                        {
                            return std::unexpected(std::format("moves[{}] and moves[{}] overlap ({} and {}): send them "
                                                               "as separate calls",
                                                               a, b, SanitizeForLog(pathA->ToString()),
                                                               SanitizeForLog(pathB->ToString())));
                        }
                    }
                }
            }
        }

        // ---- 2. The moves, all or nothing ----
        struct Done
        {
            const Entry *entry;
            std::filesystem::path createdFolder;
        };
        std::vector<Done> done;
        const auto rollback = [&]()
        {
            std::vector<std::string> left;
            for (auto it = done.rbegin(); it != done.rend(); ++it)
            {
                const Entry &entry = *it->entry;
                auto back = loader.MovePath(entry.to, entry.from,
                                            [&] { return RenameForMove(entry.toFile, entry.fromFile); });
                if (!back)
                {
                    ServerLog::Error(std::format("Couldn't move {} back to {}: {}", SanitizeForLog(entry.to.ToString()),
                                                 SanitizeForLog(entry.from.ToString()), SanitizeForLog(back.error(), 300)));
                    left.push_back(entry.from.ToString() + " -> " + entry.to.ToString());
                    continue;
                }
                RemoveCreatedFolders(entry.toFile.parent_path(), it->createdFolder);
            }
            done.clear();
            return left;
        };
        // The message for a failure after `done` was moved: those are moved back first
        const auto undone = [&](std::string message)
        {
            const bool hadEarlier = !done.empty();
            const std::vector<std::string> left = rollback();
            if (left.empty())
            {
                message += hadEarlier ? " (the moves before it were undone: nothing was moved)" : "";
            }
            else
            {
                message += "; moving the earlier entries back failed too, so these stay moved:";
                for (const std::string &one : left)
                {
                    message += " " + SanitizeForLog(one) + ";";
                }
                message.pop_back();
            }
            return message;
        };
        const auto failed = [&](const Entry &entry, const std::string &why)
        {
            return undone(std::format("Couldn't move {} to {}: {}", SanitizeForLog(entry.from.ToString()),
                                      SanitizeForLog(entry.to.ToString()), why));
        };

        std::vector<std::pair<const Entry *, std::vector<IO::ResourceLoader::MovedAsset>>> results;
        for (const Entry &entry : entries)
        {
            std::error_code folderError;
            const std::filesystem::path created = CreateMissingFolders(entry.toFile.parent_path(), folderError);
            if (folderError)
            {
                return std::unexpected(failed(entry, ClientText::Failure("", ClientText::Reason(folderError),
                                                                         folderError.message())));
            }
            auto moved = loader.MovePath(entry.from, entry.to, [&] { return RenameForMove(entry.fromFile, entry.toFile); });
            if (!moved)
            {
                RemoveCreatedFolders(entry.toFile.parent_path(), created);
                return std::unexpected(failed(entry, moved.error()));
            }
            done.push_back(Done{&entry, created});
            results.emplace_back(&entry, std::move(*moved));
        }

        // ---- 3. project.n2proj: the scene list and the startup scene follow their files ----
        {
            IO::ProjectFile changed = _project->file;
            bool projectChanged = false;
            const auto follow = [&](std::string &text)
            {
                const IO::ResourcePath path(text);
                if (text.empty() || path.GetType() != IO::PathType::Resource)
                {
                    return;
                }
                for (const Entry &entry : entries)
                {
                    const std::string &old = entry.from.GetPath();
                    if (path == entry.from || (entry.folder && path.GetPath().starts_with(old + "/")))
                    {
                        text = "res://" + entry.to.GetPath() + path.GetPath().substr(old.size());
                        projectChanged = true;
                        return;
                    }
                }
            };
            follow(changed.startupScene);
            for (std::string &scene : changed.scenes)
            {
                follow(scene);
            }
            if (projectChanged)
            {
                if (auto saved = SaveProject(std::move(changed)); !saved)
                {
                    return std::unexpected(undone("Couldn't rewrite the scene paths of " +
                                                  std::string(IO::ProjectFile::FileName) + ": " + saved.error()));
                }
            }
        }

        // ---- 4. The open scene's scripts follow their files; nothing runs again ----
        std::unordered_map<IO::ResourcePath, IO::ResourcePath, IO::ResourcePath::Hash> newPathOf;
        for (const auto &[entry, moved] : results)
        {
            for (const IO::ResourceLoader::MovedAsset &asset : moved)
            {
                newPathOf[asset.from] = asset.to;
                if (asset.type == LuaScript::ResourceTypeName)
                {
                    Scripting::ScriptDeclarationCache::Instance().Forget(asset.from);
                }
            }
        }
        if (Scene *scene = SceneManager::GetCurScene())
        {
            for (const auto &object : scene->GetAllGameObjects())
            {
                if (!object || object->IsDestroyed())
                {
                    continue;
                }
                for (Scripting::LuaComponent *lua : object->GetComponents<Scripting::LuaComponent>())
                {
                    if (const auto found = newPathOf.find(lua->GetScriptPath()); found != newPathOf.end())
                    {
                        lua->RetargetScript(found->second);
                    }
                }
            }
        }

        // ---- 5. What a move cannot fix: scripts that still name an old module or res:// path ----
        struct Needle
        {
            std::string text;  ///< what is searched for
            std::string shown; ///< what the warning names
        };
        std::vector<Needle> needles;
        for (const Entry &entry : entries)
        {
            const std::string old = entry.from.ToString();
            if (entry.folder)
            {
                needles.push_back({old + "/", old + "/"});
                std::string module = entry.from.GetPath();
                std::ranges::replace(module, '/', '.');
                needles.push_back({"\"" + module + ".", module + "."});
                needles.push_back({"'" + module + ".", module + "."});
            }
            else
            {
                needles.push_back({old, old});
                if (LowerAscii(entry.from.GetExtension()) == ".lua")
                {
                    const std::string module = Scripting::LuaRuntime::PathToModuleName(entry.from);
                    needles.push_back({"\"" + module + "\"", module});
                    needles.push_back({"'" + module + "'", module});
                }
            }
        }
        nlohmann::json warnings = nlohmann::json::array();
        {
            std::set<std::string> said;
            std::size_t scripts = 0;
            for (std::filesystem::recursive_directory_iterator walk(canonicalRoot,
                                                                    std::filesystem::directory_options::skip_permission_denied,
                                                                    error),
                 end;
                 !error && walk != end && scripts < MaxMoveScanScripts && warnings.size() < MaxMoveWarnings;
                 walk.increment(error))
            {
                std::error_code entryError;
                if (walk->is_symlink(entryError))
                {
                    walk.disable_recursion_pending();
                    continue;
                }
                if (!walk->is_regular_file(entryError) || LowerAscii(IO::PathToUtf8(walk->path().extension())) != ".lua")
                {
                    continue;
                }
                ++scripts;
                if (walk->file_size(entryError) > MaxTextAssetBytes || entryError)
                {
                    continue;
                }
                const auto text = ReadTextFile(walk->path());
                if (!text)
                {
                    continue;
                }
                const std::string script =
                    IO::ResourcePath(IO::PathType::Resource, IO::PathToUtf8(walk->path().lexically_relative(canonicalRoot)))
                        .ToString();
                for (const Needle &needle : needles)
                {
                    if (warnings.size() >= MaxMoveWarnings)
                    {
                        break;
                    }
                    if (text->find(needle.text) != std::string::npos)
                    {
                        std::string warning = SanitizeForLog(script) + " still names " + SanitizeForLog(needle.shown);
                        if (said.insert(warning).second)
                        {
                            warnings.push_back(std::move(warning));
                        }
                    }
                }
            }
            error.clear();
        }

        // ---- 6. The answer, the event and the log line ----
        nlohmann::json movedJson = nlohmann::json::array();
        nlohmann::json eventMoved = nlohmann::json::array();
        IO::ResourceLoader::RescanResult changes;
        std::size_t assetCount = 0;
        for (const auto &[entry, moved] : results)
        {
            if (entry->folder)
            {
                movedJson.push_back({{"from", entry->from.ToString()}, {"to", entry->to.ToString()}});
            }
            for (const IO::ResourceLoader::MovedAsset &asset : moved)
            {
                nlohmann::json item{{"from", asset.from.ToString()},
                                    {"to", asset.to.ToString()},
                                    {"uuid", asset.uuid.ToString()},
                                    {"type", asset.type}};
                if (eventMoved.size() < MaxEventMovedAssets)
                {
                    eventMoved.push_back(item);
                }
                movedJson.push_back(std::move(item));
                changes.removed.push_back(asset.from);
                changes.added.push_back(asset.to);
                ++assetCount;
            }
        }
        std::sort(changes.added.begin(), changes.added.end());
        std::sort(changes.removed.begin(), changes.removed.end());
        ApplyAssetChanges(changes, &eventMoved);

        ServerLog::Info(std::format("Moved {} {} ({} asset{}; first: {} -> {})", entries.size(),
                                    entries.size() == 1 ? "entry" : "entries", assetCount, assetCount == 1 ? "" : "s",
                                    SanitizeForLog(entries.front().from.ToString()),
                                    SanitizeForLog(entries.front().to.ToString())));
        for (const nlohmann::json &warning : warnings)
        {
            ServerLog::Warn("After the move: " + warning.get<std::string>());
        }
        return nlohmann::json{{"moved", std::move(movedJson)}, {"warnings", std::move(warnings)}};
    }

    // ==================== Prefab assets (EN3, protocol 1.19.0) ====================

    namespace
    {
        /// Whether a res:// path (already resolved) names a .prefab file: the extension in any case, and a name before it
        bool IsPrefabPath(const IO::ResourcePath &path)
        {
            return LowerAscii(path.GetExtension()) == PrefabFile::Extension && !path.GetStem().empty();
        }

        /// The prefab file a UUID or a res:// path names, resolved inside the assets folder. A UUID must belong to an
        /// indexed asset of the type Prefab; a path need not be indexed yet.
        std::expected<ResolvedScenePath, std::string> ResolvePrefabAsset(const std::filesystem::path &assetsRoot,
                                                                         const std::string &uuidOrPath)
        {
            std::string path = uuidOrPath;
            if (!uuidOrPath.starts_with("res://"))
            {
                const auto uuid = Math::UUID::FromString(uuidOrPath);
                if (!uuid.has_value())
                {
                    return std::unexpected("Expected a res:// path or a prefab asset UUID: " +
                                           EditorServer::SanitizeForLog(uuidOrPath));
                }
                const IO::AssetMetadata *meta = IO::ResourceLoader::Instance().GetMetadata(uuid.value());
                if (meta == nullptr || meta->resourcePath.GetType() != IO::PathType::Resource)
                {
                    return std::unexpected("No asset has the UUID " + uuid.value().ToString());
                }
                if (meta->resourceType != PrefabFile::ResourceTypeName)
                {
                    return std::unexpected(uuid.value().ToString() + " is not a prefab asset");
                }
                path = meta->resourcePath.ToString();
            }
            auto resolved = EditorServer::ResolveAssetPath(assetsRoot, path);
            if (resolved && !IsPrefabPath(resolved->resourcePath))
            {
                return std::unexpected("Not a prefab asset: " + EditorServer::SanitizeForLog(resolved->resourcePath.ToString()) +
                                       " (a prefab's path ends in .prefab)");
            }
            return resolved;
        }

        /// A prefab file's JSON, read from disk (not from the loader's cache, so what was written last is what is used)
        /// and checked as PrefabFile::Load checks it. The messages name the asset as the client knows it.
        std::expected<nlohmann::json, std::string> ReadPrefabFile(const ResolvedScenePath &resolved)
        {
            const std::string shown = EditorServer::SanitizeForLog(resolved.resourcePath.ToString());
            std::error_code error;
            if (!std::filesystem::is_regular_file(resolved.file, error))
            {
                return std::unexpected("Prefab not found: " + shown);
            }
            const std::uintmax_t fileSize = std::filesystem::file_size(resolved.file, error);
            if (error || fileSize > MaxClipboardBytes)
            {
                return std::unexpected(std::format("{} is larger than {} MiB", shown, MaxClipboardBytes / (1024 * 1024)));
            }
            auto text = ReadTextFile(resolved.file);
            if (!text)
            {
                return std::unexpected("Couldn't read " + shown + ": " + text.error());
            }
            auto parsed = PrefabFile::Parse(*text);
            if (!parsed)
            {
                return std::unexpected(shown + " is not a usable prefab: " + parsed.error());
            }
            return std::move(*parsed);
        }

        /// The JSON of a prefab file made from an object: Prefab::Serialize's form. The root's own prefabReference is
        /// left out (a file is not linked to itself); `prefabName` and `rootName`, when given, replace the names.
        nlohmann::json PrefabJsonOf(const std::shared_ptr<GameObject> &object, const std::optional<std::string> &prefabName,
                                    const std::optional<std::string> &rootName)
        {
            nlohmann::json prefab = Prefab(object->GetName(), object).Serialize();
            nlohmann::json &root = prefab["rootObject"];
            root.erase("prefabReference");
            if (prefabName)
            {
                prefab["name"] = *prefabName;
            }
            if (rootName)
            {
                root["name"] = *rootName;
            }
            return prefab;
        }

        /// The prefab file's asset UUID: the .meta's, else (not indexed yet) what the file gets when it is first scanned
        Math::UUID PrefabAssetUuid(const IO::ResourcePath &path)
        {
            return IO::ResourceLoader::Instance().GetOrMintUUID(path);
        }
    }

    void EditorServer::HandleCreatePrefab(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const CreatePrefabCmd cmd = CreatePrefabCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        const auto resolved = ResolveAssetPath(_project->root / "assets", cmd.path);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        if (!IsPrefabPath(resolved->resourcePath))
        {
            SendError(clientSocket, "A prefab's path must end in .prefab: " + shown);
            return;
        }
        std::error_code error;
        if (std::filesystem::exists(resolved->file, error))
        {
            if (!std::filesystem::is_regular_file(resolved->file, error))
            {
                SendError(clientSocket, shown + " isn't a file");
                return;
            }
            if (!cmd.overwrite)
            {
                SendError(clientSocket, shown + " already exists");
                return;
            }
        }

        if (entity->IsPrefabLinked())
        {
            CreatePrefabVariant(clientSocket, entity, *resolved);
            return;
        }
        // Instances inside it are written as links
        nlohmann::json created = PrefabJsonOf(entity, std::nullopt, std::nullopt);
        CollapseForFile(created, "CreatePrefab");
        const std::string text = SceneFileText(created);
        if (text.size() > MaxClipboardBytes)
        {
            SendError(clientSocket, std::format("The prefab would be larger than {} MiB as text and can't be saved",
                                                MaxClipboardBytes / (1024 * 1024)));
            return;
        }
        std::filesystem::create_directories(resolved->file.parent_path(), error);
        if (error)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't create the folder of " + shown, ClientText::Reason(error), error.message()));
            return;
        }
        if (auto written = IO::WriteTextFileAtomically(resolved->file, text); !written)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't write " + shown, "the file could not be written", written.error()));
            return;
        }
        NoteAssetWritten(resolved->resourcePath, true);
        ServerLog::Info("Created prefab " + shown);

        // The link is the scene edit: one undo step. Undoing it leaves the file, as undoing a save leaves the scene file.
        const Math::UUID uuid = PrefabAssetUuid(resolved->resourcePath);
        const std::optional<Math::UUID> before = entity->GetPrefabReference();
        if (!before.has_value() || before.value() != uuid)
        {
            entity->SetPrefabReference(uuid);
            MarkSceneChanged({entity->GetUUID().ToString()});
            RecordEdit(Labelled("Create Prefab", entity->GetName()),
                       PrefabLinkOp(entity->GetUUID().ToString(), before, uuid));
        }

        BufferWriter response;
        WriteAssetCreated(response, resolved->resourcePath.ToString(), uuid.ToString());
        SendResponse(clientSocket, response.Release());
    }

    namespace
    {
        bool MatchIds(const nlohmann::json &from, const nlohmann::json &to, std::unordered_map<std::string, std::string> &ids);
    }

    void EditorServer::CreatePrefabVariant(const int clientSocket, const std::shared_ptr<GameObject> &entity,
                                           const ResolvedScenePath &resolved)
    {
        // Since 1.34.0. A prefab made from an instance is a VARIANT of the instance's prefab: its root is a link to that
        // base with the instance's overrides, so a change of the base still reaches it. The instance then becomes a bare
        // link to the variant. Its objects get the ids an instance of the variant has (they derive through the variant's
        // root), and every reference to the old ones follows.
        const std::string name = SanitizeForLog(entity->GetName());
        if (entity->GetPrefabLink().has_value())
        {
            SendError(clientSocket, std::format("'{}' is inside another prefab instance: a variant is made from an outermost "
                                                "instance", name));
            return;
        }
        const std::string shown = SanitizeForLog(resolved.resourcePath.ToString());
        PrefabNesting::ResourcePrefabSource source;
        nlohmann::json base = entity->Serialize();
        if (!PrefabNesting::Collapse(base, source) || !base.contains("prefabInstance"))
        {
            SendError(clientSocket, std::format("The prefab '{}' is an instance of can't be read (see the log)", name));
            return;
        }
        const Math::UUID variantUuid = PrefabAssetUuid(resolved.resourcePath);
        if (const auto basePrefab = Math::UUID::FromString(base["prefabInstance"].value("prefab", std::string{}));
            basePrefab && *basePrefab == variantUuid)
        {
            SendError(clientSocket, shown + " is the prefab of this instance: a variant needs a file of its own");
            return;
        }
        // The variant's root: the instance's link under an id of the variant's own
        base["uuid"] = Math::UUID::Random().ToString();
        nlohmann::json variantFile{{"name", entity->GetName()}, {"rootObject", base}};
        const std::string text = SceneFileText(variantFile);
        if (text.size() > MaxClipboardBytes)
        {
            SendError(clientSocket, std::format("The prefab would be larger than {} MiB as text and can't be saved",
                                                MaxClipboardBytes / (1024 * 1024)));
            return;
        }

        // The instance as a bare link to the variant, checked to have the same objects before anything is written
        const std::string linkId = entity->GetUUID().ToString();
        nlohmann::json bare{{"uuid", linkId}, {"name", entity->GetName()}, {"prefabInstance", {{"prefab", variantUuid.ToString()}}}};
        if (const auto place = base.find("positionable"); place != base.end() && place->is_object())
        {
            bare["positionable"] = *place;
        }
        OverlayPrefabSource withVariant;
        withVariant.overlay.emplace(variantUuid.ToString(), base);
        nlohmann::json rebuilt = JsonLimits::IterativeCopy(bare);
        PrefabNesting::ExpandReport report;
        PrefabNesting::Expand(rebuilt, withVariant, report);
        std::unordered_map<std::string, std::string> ids;
        if (report.errors > 0 || report.droppedChanges > 0 || !MatchIds(entity->Serialize(), rebuilt, ids))
        {
            SendError(clientSocket, std::format("'{}' can't become an instance of a variant: its objects would not match (see "
                                                "the log)", name));
            return;
        }

        std::error_code error;
        std::filesystem::create_directories(resolved.file.parent_path(), error);
        if (error)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't create the folder of " + shown, ClientText::Reason(error), error.message()));
            return;
        }
        if (auto written = IO::WriteTextFileAtomically(resolved.file, text); !written)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't write " + shown, "the file could not be written", written.error()));
            return;
        }
        NoteAssetWritten(resolved.resourcePath, true);
        (void)IO::ResourceLoader::Instance().LoadByUUID<PrefabFile>(variantUuid);
        ServerLog::Info("Created prefab variant " + shown);

        // One undo step. Undoing it leaves the file, as undoing CreatePrefab does.
        if (const EditOutcome done = RebuildPrefabInstance(linkId, bare, Labelled("Create Prefab Variant", entity->GetName()), &ids);
            !done)
        {
            SendError(clientSocket, "The variant was written, but the instance couldn't be linked to it: " + done.error());
            return;
        }
        BufferWriter response;
        WriteAssetCreated(response, resolved.resourcePath.ToString(), variantUuid.ToString());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleInstantiatePrefab(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const InstantiatePrefabCmd cmd = InstantiatePrefabCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        if (cmd.hasPosition && !(std::isfinite(cmd.position.x) && std::isfinite(cmd.position.y) &&
                                 std::isfinite(cmd.position.z)))
        {
            SendError(clientSocket, "The position has a value that isn't a finite number");
            return;
        }

        // Everything about the file is checked before anything is built, so a refused one changes nothing
        const auto resolved = ResolvePrefabAsset(_project->root / "assets", cmd.uuidOrPath);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const auto prefab = ReadPrefabFile(*resolved);
        if (!prefab)
        {
            SendError(clientSocket, prefab.error());
            return;
        }
        const nlohmann::json &rootJson = prefab->at("rootObject");
        const ClipboardScan scan =
            ScanTree(*prefab, {&rootJson}, [](std::string_view name) { return IsValidAssetName(name); });
        if (scan.values > MaxClipboardValues)
        {
            SendError(clientSocket, std::format("The prefab has more than {} values", MaxClipboardValues));
            return;
        }
        if (scan.objects > MaxClipboardObjects)
        {
            SendError(clientSocket, std::format("The prefab has more than {} objects", MaxClipboardObjects));
            return;
        }
        if (scan.badAssetPath)
        {
            SendError(clientSocket, "The prefab names an asset path outside the project's assets folder");
            return;
        }

        std::shared_ptr<GameObject> parent;
        if (!cmd.parentId.empty())
        {
            parent = FindEntity(*scene, cmd.parentId);
            if (parent == nullptr)
            {
                SendError(clientSocket, NotFoundMessage("Parent", cmd.parentId));
                return;
            }
        }
        const std::size_t levelsAbove = parent != nullptr ? parent->GetHierarchyDepth() + 1 : 0;
        if (levelsAbove + scan.levels > JsonLimits::MaxHierarchyDepth)
        {
            SendError(clientSocket,
                      std::format("The prefab would nest deeper than the {} levels a scene may have",
                                  JsonLimits::MaxHierarchyDepth));
            return;
        }

        // A link to the prefab, expanded (nested prefabs, docs/serialization.html "Prefab links"): the prefab's objects
        // with ids derived from a fresh link id, so a save writes the instance back as a link and a change of the prefab
        // reaches it. The link takes the prefab root's name and place. A reference to anything outside the prefab is
        // left empty (nothing is looked up in the scene).
        const Math::UUID prefabUuid = PrefabAssetUuid(resolved->resourcePath);
        nlohmann::json link{{"uuid", Math::UUID::Random().ToString()},
                            {"prefabInstance", {{"prefab", prefabUuid.ToString()}}}};
        if (const auto name = rootJson.find("name"); name != rootJson.end() && name->is_string())
        {
            link["name"] = *name;
        }
        if (const auto place = rootJson.find("positionable"); place != rootJson.end())
        {
            link["positionable"] = *place;
        }
        OverlayPrefabSource source; // this file as just read, other prefabs through the loader
        // Copied without recursion: nlohmann's copy recurses once per JSON level and overflows a Debug build's stack at
        // the hierarchy cap (the depth-capped prefab test)
        source.overlay.emplace(prefabUuid.ToString(), JsonLimits::IterativeCopy(rootJson));
        // The loader holds the prefab too: a later change of the file is compared with what this instance was expanded
        // from, which ApplyAssetChanges reads from the loader before it reloads the file (PropagatePrefabChanges)
        (void)IO::ResourceLoader::Instance().LoadByUUID<PrefabFile>(prefabUuid);
        PrefabNesting::ExpandReport report;
        PrefabNesting::Expand(link, source, report);
        if (report.errors > 0)
        {
            SendError(clientSocket, "The prefab couldn't be instantiated: a prefab it links to can't be expanded (see the log)");
            return;
        }
        std::vector<std::shared_ptr<GameObject>> roots;
        try
        {
            ReferenceResolver resolver;
            roots.push_back(GameObject::Deserialize(link, &resolver));
            resolver.ResolveAll();
        }
        catch (const std::exception &e)
        {
            SendError(clientSocket, "The prefab couldn't be instantiated: " + SanitizeForLog(e.what()));
            return;
        }
        if (roots.empty() || roots.front() == nullptr)
        {
            SendError(clientSocket, "The prefab couldn't be instantiated (see the log)");
            return;
        }
        const std::shared_ptr<GameObject> root = roots.front();

        if (const std::optional<std::string> refused = AttachRoots(*scene, parent, roots, cmd.siblingIndex))
        {
            SendError(clientSocket, *refused);
            return;
        }
        if (cmd.hasPosition)
        {
            // In the world, after the parent is known; an object without a transform gets one to be placed with
            if (root->GetPositionable() == nullptr)
            {
                root->CreatePositionable();
            }
            root->GetPositionable()->SetPosition(cmd.position);
        }

        MarkSceneChanged(SubtreeIds(*root));
        RecordEdit(Labelled("Instantiate", root->GetName()), CreatedOp(*root));

        BufferWriter response;
        WriteEntityCreated(response, root->GetUUID().ToString());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleApplyPrefab(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const ApplyPrefabCmd cmd = ApplyPrefabCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        const std::optional<Math::UUID> link = entity->GetPrefabReference();
        if (!link.has_value())
        {
            SendError(clientSocket, std::format("'{}' isn't linked to a prefab", SanitizeForLog(entity->GetName())));
            return;
        }
        const auto resolved = ResolvePrefabAsset(_project->root / "assets", link->ToString());
        if (!resolved)
        {
            SendError(clientSocket, std::format("The prefab '{}' is linked to is gone: {}", SanitizeForLog(entity->GetName()),
                                                resolved.error()));
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        std::error_code error;
        if (!std::filesystem::is_regular_file(resolved->file, error))
        {
            SendError(clientSocket, "The prefab file no longer exists: " + shown);
            return;
        }

        // The prefab keeps its own name and its root object's: an instance is named for its place among its siblings
        std::optional<std::string> prefabName;
        std::optional<std::string> rootName;
        if (const auto current = ReadPrefabFile(*resolved); current)
        {
            prefabName = current->at("name").get<std::string>();
            const auto name = current->at("rootObject").find("name");
            if (name != current->at("rootObject").end() && name->is_string())
            {
                rootName = name->get<std::string>();
            }
        }
        if (entity->IsPrefabLinked() && entity->GetPrefabLink().has_value())
        {
            // A link inside another instance: its changes are that instance's overrides, saved on the outer link
            SendError(clientSocket, std::format("'{}' is inside another prefab instance: apply that one", SanitizeForLog(entity->GetName())));
            return;
        }
        nlohmann::json applied;
        if (entity->IsPrefabLinked())
        {
            // A link instance (nested prefabs): its content in the prefab's own ids, so an Apply does not renumber the
            // file; links inside it stay links. The root's place is the instance's own: the file keeps its root's.
            PrefabNesting::ResourcePrefabSource source;
            std::optional<nlohmann::json> root = PrefabNesting::InstanceAsPrefab(entity->Serialize(), source);
            if (!root)
            {
                SendError(clientSocket, "The prefab " + shown + " can't be read to apply to (see the log)");
                return;
            }
            if (rootName)
            {
                (*root)["name"] = *rootName;
            }
            if (const auto current = ReadPrefabFile(*resolved); current)
            {
                const nlohmann::json &fileRoot = current->at("rootObject");
                if (const auto place = fileRoot.find("positionable"); place != fileRoot.end() && place->is_object())
                {
                    for (const char *part : {"localPosition", "localRotation"})
                    {
                        if (const auto value = place->find(part); value != place->end())
                        {
                            (*root)["positionable"][part] = *value;
                        }
                    }
                }
            }
            applied = {{"name", prefabName.value_or(entity->GetName())}, {"rootObject", std::move(*root)}};
        }
        else
        {
            applied = PrefabJsonOf(entity, prefabName, rootName);
            CollapseForFile(applied, "ApplyPrefab");
        }
        const std::string text = SceneFileText(applied);
        if (text.size() > MaxClipboardBytes)
        {
            SendError(clientSocket, std::format("The prefab would be larger than {} MiB as text and can't be saved",
                                                MaxClipboardBytes / (1024 * 1024)));
            return;
        }
        if (auto written = IO::WriteTextFileAtomically(resolved->file, text); !written)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't write " + shown, "the file could not be written", written.error()));
            return;
        }
        // The instance applied from now is the prefab: PropagatePrefabChanges rebuilds it from its bare link (its added
        // objects became the prefab's, with ids derived from the link like the rest), the other instances keep their
        // overrides
        _appliedInstance = entity->IsPrefabLinked() ? entity->GetUUID().ToString() : std::string{};
        NoteAssetWritten(resolved->resourcePath, true);
        _appliedInstance.clear();
        ServerLog::Info("Applied to prefab " + shown);

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleUnpackPrefab(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const UnpackPrefabCmd cmd = UnpackPrefabCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }

        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        const std::optional<Math::UUID> before = entity->GetPrefabReference();
        if (!before.has_value())
        {
            SendError(clientSocket, std::format("'{}' isn't linked to a prefab", SanitizeForLog(entity->GetName())));
            return;
        }

        if (entity->GetPrefabLink().has_value())
        {
            // A link inside another instance is part of that one's content: unpacking it alone would not be saved
            SendError(clientSocket, std::format("'{}' is inside another prefab instance: unpack that one first",
                                                SanitizeForLog(entity->GetName())));
            return;
        }
        if (cmd.completely)
        {
            // Since 1.34.0: the object and everything under it become plain objects, the instances inside included (links
            // and legacy copies alike). One undo step through scene snapshots.
            auto snapshotBefore = std::make_shared<const std::string>(SnapshotScene(*scene));
            std::vector<std::shared_ptr<GameObject>> pending{entity};
            while (!pending.empty())
            {
                const std::shared_ptr<GameObject> object = pending.back();
                pending.pop_back();
                object->SetPrefabReference(std::nullopt);
                object->SetPrefabLinked(false);
                object->SetPrefabLink(std::nullopt);
                object->SetPrefabSource(std::nullopt);
                for (const auto &component : object->GetAllComponents())
                {
                    component->SetPrefabSource(std::nullopt);
                }
                for (const auto &child : object->GetChildren())
                {
                    pending.push_back(child);
                }
            }
            auto snapshotAfter = std::make_shared<const std::string>(SnapshotScene(*scene));
            EditOp op;
            op.undo = [this, snapshotBefore]() -> EditOutcome { return RestoreSceneSnapshot(*snapshotBefore); };
            op.redo = [this, snapshotAfter]() -> EditOutcome { return RestoreSceneSnapshot(*snapshotAfter); };
            op.undoBytes = snapshotBefore->size();
            op.redoBytes = snapshotAfter->size();
            MarkSceneChanged(SubtreeIds(*entity));
            RecordEdit(Labelled("Unpack Prefab Completely", entity->GetName()), std::move(op));
            BufferWriter response;
            WriteOk(response);
            SendResponse(clientSocket, response.Release());
            return;
        }
        if (entity->IsPrefabLinked())
        {
            // A link instance becomes plain objects: it and its own objects lose their link marks (links inside it stay
            // links). One undo step through scene snapshots (the marks are not in the history's own ops).
            auto snapshotBefore = std::make_shared<const std::string>(SnapshotScene(*scene));
            const Math::UUID rootId = entity->GetUUID();
            entity->SetPrefabReference(std::nullopt);
            entity->SetPrefabLinked(false);
            for (const auto &component : entity->GetAllComponents())
            {
                component->SetPrefabSource(std::nullopt);
            }
            std::vector<std::shared_ptr<GameObject>> pending(entity->GetChildren().begin(), entity->GetChildren().end());
            while (!pending.empty())
            {
                const std::shared_ptr<GameObject> object = pending.back();
                pending.pop_back();
                if (object->GetPrefabLink() == rootId)
                {
                    object->SetPrefabLink(std::nullopt);
                    object->SetPrefabSource(std::nullopt);
                    if (!object->IsPrefabLinked())
                    {
                        for (const auto &component : object->GetAllComponents())
                        {
                            component->SetPrefabSource(std::nullopt);
                        }
                    }
                }
                for (const auto &child : object->GetChildren())
                {
                    pending.push_back(child);
                }
            }
            auto snapshotAfter = std::make_shared<const std::string>(SnapshotScene(*scene));
            EditOp op;
            op.undo = [this, snapshotBefore]() -> EditOutcome { return RestoreSceneSnapshot(*snapshotBefore); };
            op.redo = [this, snapshotAfter]() -> EditOutcome { return RestoreSceneSnapshot(*snapshotAfter); };
            op.undoBytes = snapshotBefore->size();
            op.redoBytes = snapshotAfter->size();
            MarkSceneChanged(SubtreeIds(*entity));
            RecordEdit(Labelled("Unpack Prefab", entity->GetName()), std::move(op));
            BufferWriter response;
            WriteOk(response);
            SendResponse(clientSocket, response.Release());
            return;
        }

        entity->SetPrefabReference(std::nullopt);
        MarkSceneChanged({entity->GetUUID().ToString()});
        RecordEdit(Labelled("Unpack Prefab", entity->GetName()), PrefabLinkOp(entity->GetUUID().ToString(), before, std::nullopt));

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    // ==================== Prefab links (nested prefabs, protocol 1.33.0) ====================

    namespace
    {
        /// The outermost prefab link root `object` is in (itself counted), or null: overrides belong to that one, since a
        /// file stores an instance's changes on its outermost link
        std::shared_ptr<GameObject> OutermostLinkRoot(const std::shared_ptr<GameObject> &object)
        {
            std::shared_ptr<GameObject> found;
            for (std::shared_ptr<GameObject> at = object; at != nullptr; at = at->GetParent())
            {
                if (at->IsPrefabLinked())
                {
                    found = at;
                }
            }
            return found;
        }

        /// Finds the object with `id` in scene JSON (any depth), or null
        nlohmann::json *FindObjectJson(nlohmann::json &scene, const std::string &id)
        {
            std::vector<nlohmann::json *> pending;
            if (const auto roots = scene.find("rootGameObjects"); roots != scene.end() && roots->is_array())
            {
                for (auto &root : *roots)
                {
                    pending.push_back(&root);
                }
            }
            while (!pending.empty())
            {
                nlohmann::json *object = pending.back();
                pending.pop_back();
                if (!object->is_object())
                {
                    continue;
                }
                if (const auto uuid = object->find("uuid"); uuid != object->end() && uuid->is_string() &&
                                                            Math::UUID::FromString(uuid->get<std::string>()) == Math::UUID::FromString(id))
                {
                    return object;
                }
                if (const auto children = object->find("children"); children != object->end() && children->is_array())
                {
                    for (auto &child : *children)
                    {
                        pending.push_back(&child);
                    }
                }
            }
            return nullptr;
        }

        /// The kinds of change a link stores (its prefabInstance's lists), in PrefabOverridesInfo's order
        constexpr std::array<const char *, 5> ChangeKinds{"overrides", "removedObjects", "removedComponents",
                                                          "addedComponents", "addedChildren"};

        bool SameId(const nlohmann::json &a, const nlohmann::json &b)
        {
            return a.is_string() && b.is_string() && a.get<std::string>() == b.get<std::string>();
        }

        /**
         * Moves the entries of a link's prefabInstance that `targets` name out of it (the targets of
         * RevertPrefabOverrides and ApplyPrefabOverrides: {all}, {source, component?, path?}, {removedObject},
         * {removedComponent}, {addedChild}, {addedComponent}), and returns them as the lists of a prefabInstance. A
         * target that is not an object, names no kind or matches nothing is an error; `instance` may then be changed
         * already (callers work on a copy).
         */
        std::expected<nlohmann::json, std::string> TakeChanges(nlohmann::json &instance, const nlohmann::json &targets)
        {
            if (!targets.is_array() || targets.empty())
            {
                return std::unexpected(std::string("targets must be a non-empty array"));
            }
            nlohmann::json taken = nlohmann::json::object();
            auto take = [&](const char *key, const std::function<bool(const nlohmann::json &)> &matches) -> bool
            {
                const auto list = instance.find(key);
                if (list == instance.end() || !list->is_array())
                {
                    return false;
                }
                bool any = false;
                nlohmann::json kept = nlohmann::json::array();
                for (auto &entry : *list)
                {
                    if (matches(entry))
                    {
                        taken[key].push_back(std::move(entry));
                        any = true;
                    }
                    else
                    {
                        kept.push_back(std::move(entry));
                    }
                }
                if (kept.empty())
                {
                    instance.erase(key);
                }
                else
                {
                    *list = std::move(kept);
                }
                return any;
            };
            for (const auto &target : targets)
            {
                if (!target.is_object())
                {
                    return std::unexpected(std::string("Each target must be an object"));
                }
                bool found = false;
                if (target.contains("all"))
                {
                    for (const char *key : ChangeKinds)
                    {
                        found = take(key, [](const nlohmann::json &) { return true; }) || found;
                    }
                    found = true;
                }
                else if (target.contains("source"))
                {
                    found = take("overrides", [&](const nlohmann::json &entry)
                    {
                        return entry.is_object() && SameId(entry.value("source", nlohmann::json()), target["source"]) &&
                               (!target.contains("component") || SameId(entry.value("component", nlohmann::json()), target["component"])) &&
                               (!target.contains("path") || entry.value("path", nlohmann::json()) == target["path"]);
                    });
                }
                else if (target.contains("removedObject"))
                {
                    found = take("removedObjects", [&](const nlohmann::json &entry) { return SameId(entry, target["removedObject"]); });
                }
                else if (target.contains("removedComponent"))
                {
                    found = take("removedComponents", [&](const nlohmann::json &entry) { return SameId(entry, target["removedComponent"]); });
                }
                else if (target.contains("addedChild"))
                {
                    found = take("addedChildren", [&](const nlohmann::json &entry)
                    {
                        return entry.is_object() && entry.contains("object") && entry["object"].is_object() &&
                               SameId(entry["object"].value("uuid", nlohmann::json()), target["addedChild"]);
                    });
                }
                else if (target.contains("addedComponent"))
                {
                    found = take("addedComponents", [&](const nlohmann::json &entry)
                    {
                        return entry.is_object() && entry.contains("component") && entry["component"].is_object() &&
                               entry["component"].contains("data") &&
                               SameId(entry["component"]["data"].value("uuid", nlohmann::json()), target["addedComponent"]);
                    });
                }
                else
                {
                    return std::unexpected(std::string("A target names no override: use all, source, removedObject, "
                                                       "removedComponent, addedChild or addedComponent"));
                }
                if (!found)
                {
                    return std::unexpected(std::string("A target matches nothing the instance overrides"));
                }
            }
            return taken;
        }

        /// The ids of a source path ("a" or "a/b/c")
        std::vector<std::string> PathParts(const std::string &path)
        {
            std::vector<std::string> parts;
            std::size_t start = 0;
            while (true)
            {
                const std::size_t slash = path.find('/', start);
                parts.push_back(path.substr(start, slash == std::string::npos ? std::string::npos : slash - start));
                if (slash == std::string::npos)
                {
                    return parts;
                }
                start = slash + 1;
            }
        }

        std::string JoinParts(const std::vector<std::string> &parts, const std::size_t from, const std::size_t to)
        {
            std::string joined;
            for (std::size_t i = from; i < to; ++i)
            {
                if (i > from)
                {
                    joined += '/';
                }
                joined += parts[i];
            }
            return joined;
        }

        /// The source path an entry of a link's change list is placed by, the one its levels count links along: a
        /// component override's component path (a component is as deep as the link that owns it), else the object's
        std::optional<std::string> PlacingPath(const std::string_view kind, const nlohmann::json &entry)
        {
            const nlohmann::json *path = nullptr;
            if (kind == "removedObjects" || kind == "removedComponents")
            {
                path = &entry;
            }
            else if (entry.is_object())
            {
                const auto component = entry.find("component");
                if (kind == "overrides" && component != entry.end() && component->is_string())
                {
                    path = &*component;
                }
                else if (const auto source = entry.find("source"); source != entry.end())
                {
                    path = &*source;
                }
            }
            if (path == nullptr || !path->is_string())
            {
                return std::nullopt;
            }
            return path->get<std::string>();
        }

        /// A link's own values on the root of an instance inside a prefab: they are the outer prefab's, never the inner's
        bool IsLinkOwnPath(const std::string &path)
        {
            return path == "name" || path == "positionable.localPosition" || path == "positionable.localRotation";
        }

        /// Records how one outermost instance differs from its prefab (protocol 1.34.0's override marks)
        void MarkInstance(const GameObject &root, PrefabNesting::PrefabSource &source, PrefabOverrideMarks &marks)
        {
            nlohmann::json link = root.Serialize();
            if (!PrefabNesting::Collapse(link, source) || !link.contains("prefabInstance"))
            {
                return;
            }
            const nlohmann::json &instance = link["prefabInstance"];
            const std::string linkId = root.GetUUID().ToString();
            std::string rootSource;
            if (const auto prefab = Math::UUID::FromString(instance.value("prefab", std::string{})))
            {
                if (const nlohmann::json *prefabRoot = source.LoadRoot(*prefab); prefabRoot != nullptr && prefabRoot->is_object())
                {
                    rootSource = prefabRoot->value("uuid", std::string{});
                }
            }
            auto resolve = [&](const nlohmann::json &path) -> std::optional<std::string>
            {
                return path.is_string() ? PrefabNesting::ResolveSourcePath(linkId, rootSource, path.get<std::string>()) : std::nullopt;
            };
            bool any = false;
            for (const char *kind : ChangeKinds)
            {
                const auto list = instance.find(kind);
                if (list == instance.end() || !list->is_array())
                {
                    continue;
                }
                const std::string_view k = kind;
                for (const nlohmann::json &entry : *list)
                {
                    any = true;
                    if (!entry.is_object())
                    {
                        continue; // removed objects and components: only the instance's root shows them
                    }
                    const auto object = resolve(entry.value("source", nlohmann::json()));
                    if (object)
                    {
                        marks.overridden.insert(*object);
                    }
                    if (k == "overrides")
                    {
                        const std::string path = entry.value("path", std::string{});
                        if (entry.contains("component"))
                        {
                            if (const auto component = resolve(entry["component"]))
                            {
                                marks.componentPaths[*component].push_back(path);
                            }
                        }
                        else if (object)
                        {
                            marks.objectPaths[*object].push_back(path);
                        }
                    }
                    else if (k == "addedComponents" && entry.contains("component") && entry["component"].is_object())
                    {
                        if (const auto data = entry["component"].find("data"); data != entry["component"].end() && data->is_object())
                        {
                            if (const auto id = Math::UUID::FromString(data->value("uuid", std::string{})))
                            {
                                marks.addedComponents.insert(id->ToString());
                            }
                        }
                    }
                    else if (k == "addedChildren" && entry.contains("object") && entry["object"].is_object())
                    {
                        if (const auto id = Math::UUID::FromString(entry["object"].value("uuid", std::string{})))
                        {
                            marks.addedObjects.insert(id->ToString());
                        }
                    }
                }
            }
            if (any)
            {
                marks.overridden.insert(linkId);
            }
        }

        /// Where the changes of one outermost instance can go: the prefab at each level of a path's links (0 is the
        /// instance's own prefab, 1 the prefab of the link inside it that the path goes through, ...)
        struct LinkLevels
        {
            Scene &scene;
            const GameObject &root;
            std::string linkId;
            std::string rootSource;
            std::optional<Math::UUID> rootPrefab;

            LinkLevels(Scene &inScene, const GameObject &inRoot, PrefabNesting::PrefabSource &source)
                : scene(inScene), root(inRoot), linkId(inRoot.GetUUID().ToString()), rootPrefab(inRoot.GetPrefabReference())
            {
                if (rootPrefab)
                {
                    if (const nlohmann::json *prefabRoot = source.LoadRoot(*rootPrefab); prefabRoot != nullptr && prefabRoot->is_object())
                    {
                        rootSource = prefabRoot->value("uuid", std::string{});
                    }
                }
            }

            [[nodiscard]] std::shared_ptr<GameObject> ObjectAt(const std::string &path) const
            {
                const auto id = PrefabNesting::ResolveSourcePath(linkId, rootSource, path);
                const auto uuid = id ? Math::UUID::FromString(*id) : std::nullopt;
                return uuid ? scene.FindGameObjectByUUID(*uuid) : nullptr;
            }

            /// The deepest level an entry can be applied to, or -1 when it names nothing
            [[nodiscard]] int MaxLevel(const std::string_view kind, const nlohmann::json &entry) const
            {
                const auto placing = PlacingPath(kind, entry);
                if (!placing)
                {
                    return -1;
                }
                const int deepest = static_cast<int>(PathParts(*placing).size()) - 1;
                const bool objectPath = kind == "addedComponents" || kind == "addedChildren" ||
                                        (kind == "overrides" && !entry.contains("component"));
                if (objectPath && *placing != rootSource)
                {
                    // The root of a link inside: its values (but the link's own ones) and what is added to it can go into
                    // the inner prefab too, as that prefab's root
                    const std::shared_ptr<GameObject> object = ObjectAt(*placing);
                    if (object != nullptr && object->IsPrefabLinked() &&
                        !(kind == "overrides" && IsLinkOwnPath(entry.value("path", std::string{}))))
                    {
                        return deepest + 1;
                    }
                }
                return deepest;
            }

            /// The prefab that receives an entry at `level`: the one of the link its path's first `level` ids name
            [[nodiscard]] std::optional<Math::UUID> PrefabAt(const std::string &placing, const int level) const
            {
                if (level == 0)
                {
                    return rootPrefab;
                }
                const std::vector<std::string> parts = PathParts(placing);
                if (static_cast<std::size_t>(level) > parts.size())
                {
                    return std::nullopt;
                }
                const std::shared_ptr<GameObject> object = ObjectAt(JoinParts(parts, 0, static_cast<std::size_t>(level)));
                return object != nullptr && object->IsPrefabLinked() ? object->GetPrefabReference() : std::nullopt;
            }
        };

        /// A path with its first `level` ids taken off: what it names inside the prefab at that level; a path that named
        /// that prefab's root itself becomes the root's own id, `innerRoot`
        std::string StripPath(const std::string &path, const int level, const std::string &innerRoot)
        {
            const std::vector<std::string> parts = PathParts(path);
            if (static_cast<std::size_t>(level) >= parts.size())
            {
                return innerRoot;
            }
            return JoinParts(parts, static_cast<std::size_t>(level), parts.size());
        }

        /// An entry of a change list with its paths made relative to the prefab at `level`
        nlohmann::json StripEntry(const std::string_view kind, const nlohmann::json &entry, const int level, const std::string &innerRoot)
        {
            if (entry.is_string())
            {
                return StripPath(entry.get<std::string>(), level, innerRoot);
            }
            nlohmann::json out = entry;
            if (const auto source = out.find("source"); source != out.end() && source->is_string())
            {
                *source = StripPath(source->get<std::string>(), level, innerRoot);
            }
            if (kind == "overrides")
            {
                if (const auto component = out.find("component"); component != out.end() && component->is_string())
                {
                    *component = StripPath(component->get<std::string>(), level, innerRoot);
                }
            }
            return out;
        }

        /// Pairs the objects and components of two expansions of the same content (pre-order, children and components
        /// in order): old id -> new id. False when their shapes differ.
        bool MatchIds(const nlohmann::json &from, const nlohmann::json &to, std::unordered_map<std::string, std::string> &ids)
        {
            auto idOf = [](const nlohmann::json &value) -> std::optional<std::string>
            {
                const auto uuid = value.is_object() ? value.find("uuid") : value.end();
                if (!value.is_object() || uuid == value.end() || !uuid->is_string())
                {
                    return std::nullopt;
                }
                const auto parsed = Math::UUID::FromString(uuid->get<std::string>());
                return parsed ? std::optional<std::string>(parsed->ToString()) : std::nullopt;
            };
            auto list = [](const nlohmann::json &object, const char *key) -> const nlohmann::json *
            {
                const auto it = object.find(key);
                return it != object.end() && it->is_array() ? &*it : nullptr;
            };
            std::vector<std::pair<const nlohmann::json *, const nlohmann::json *>> pending{{&from, &to}};
            while (!pending.empty())
            {
                const auto [a, b] = pending.back();
                pending.pop_back();
                const auto idA = idOf(*a);
                const auto idB = idOf(*b);
                if (!idA || !idB)
                {
                    return false;
                }
                ids[*idA] = *idB;
                const nlohmann::json *componentsA = list(*a, "components");
                const nlohmann::json *componentsB = list(*b, "components");
                const std::size_t componentCount = componentsA ? componentsA->size() : 0;
                if (componentCount != (componentsB ? componentsB->size() : 0))
                {
                    return false;
                }
                for (std::size_t i = 0; i < componentCount; ++i)
                {
                    const nlohmann::json &ca = (*componentsA)[i];
                    const nlohmann::json &cb = (*componentsB)[i];
                    if (!ca.is_object() || !cb.is_object() || ca.value("type", std::string{}) != cb.value("type", std::string{}))
                    {
                        return false;
                    }
                    const auto dataA = ca.find("data");
                    const auto dataB = cb.find("data");
                    if (dataA != ca.end() && dataB != cb.end())
                    {
                        const auto componentA = idOf(*dataA);
                        const auto componentB = idOf(*dataB);
                        if (componentA && componentB)
                        {
                            ids[*componentA] = *componentB;
                        }
                    }
                }
                const nlohmann::json *childrenA = list(*a, "children");
                const nlohmann::json *childrenB = list(*b, "children");
                const std::size_t childCount = childrenA ? childrenA->size() : 0;
                if (childCount != (childrenB ? childrenB->size() : 0))
                {
                    return false;
                }
                for (std::size_t i = 0; i < childCount; ++i)
                {
                    pending.emplace_back(&(*childrenA)[i], &(*childrenB)[i]);
                }
            }
            return true;
        }
    }

    const PrefabOverrideMarks &EditorServer::CurrentOverrideMarks()
    {
        Scene *scene = SceneManager::GetCurScene();
        if (_overrideMarksValid && _overrideMarksScene == scene && _overrideMarksRevision == _sceneRevision)
        {
            return _overrideMarks;
        }
        _overrideMarks = {};
        _overrideMarksScene = scene;
        _overrideMarksRevision = _sceneRevision;
        _overrideMarksValid = true;
        if (scene == nullptr)
        {
            return _overrideMarks;
        }
        PrefabNesting::ResourcePrefabSource source;
        std::vector<std::shared_ptr<GameObject>> pending(scene->GetRootGameObjects().begin(), scene->GetRootGameObjects().end());
        while (!pending.empty())
        {
            const std::shared_ptr<GameObject> object = pending.back();
            pending.pop_back();
            if (object == nullptr || object->IsDestroyed())
            {
                continue;
            }
            if (object->IsPrefabLinked())
            {
                MarkInstance(*object, source, _overrideMarks); // an outermost instance: what is inside it is its content
                continue;
            }
            for (const auto &child : object->GetChildren())
            {
                pending.push_back(child);
            }
        }
        return _overrideMarks;
    }

    EditOutcome EditorServer::RebuildPrefabInstance(const std::string &rootId, const nlohmann::json &link, const std::string &label,
                                                    const std::unordered_map<std::string, std::string> *renumber)
    {
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            return std::unexpected(std::string("No scene loaded"));
        }
        auto before = std::make_shared<const std::string>(SnapshotScene(*scene));
        nlohmann::json sceneJson = nlohmann::json::parse(*before, nullptr, false);
        nlohmann::json *object = sceneJson.is_discarded() ? nullptr : FindObjectJson(sceneJson, rootId);
        if (object == nullptr)
        {
            return std::unexpected(std::string("The instance is not in the scene"));
        }
        nlohmann::json expanded = JsonLimits::IterativeCopy(link); // its added children can be deep
        PrefabNesting::ResourcePrefabSource source;
        PrefabNesting::ExpandReport report;
        PrefabNesting::Expand(expanded, source, report);
        if (report.errors > 0)
        {
            return std::unexpected(std::string("A prefab of the instance can't be expanded (see the log)"));
        }
        // An instance inside another object keeps what it was to that object (a link inside a link is not rebuilt here)
        for (const char *key : {"prefabLink", "prefabSource"})
        {
            if (const auto mark = object->find(key); mark != object->end())
            {
                expanded[key] = *mark;
            }
        }
        *object = std::move(expanded);
        if (renumber != nullptr)
        {
            // The instance's objects have new ids: every reference to the old ones, anywhere in the scene, follows them
            PrefabNesting::RenumberIds(sceneJson, *renumber);
        }
        auto after = std::make_shared<const std::string>(
            JsonLimits::IterativeDump(sceneJson, -1, ' ', false, nlohmann::json::error_handler_t::replace));
        if (*after == *before)
        {
            return {};
        }
        if (const EditOutcome restored = RestoreSceneSnapshot(*after); !restored)
        {
            return restored;
        }
        EditOp op;
        op.undo = [this, before]() -> EditOutcome { return RestoreSceneSnapshot(*before); };
        op.redo = [this, after]() -> EditOutcome { return RestoreSceneSnapshot(*after); };
        op.undoBytes = before->size();
        op.redoBytes = after->size();
        MarkSceneChanged({}, true);
        RecordEdit(label, std::move(op));
        return {};
    }

    void EditorServer::PropagatePrefabChanges(std::unordered_map<std::string, nlohmann::json> previous)
    {
        if (_stage != nullptr)
        {
            // The parked scene's instances were expanded from the content before the first change: keep that one
            for (const auto &[uuid, content] : previous)
            {
                _pendingPrefabChanges.try_emplace(uuid, content);
            }
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            return;
        }
        const auto before = std::make_shared<const std::string>(SnapshotScene(*scene));
        nlohmann::json sceneJson = nlohmann::json::parse(*before, nullptr, false);
        if (sceneJson.is_discarded())
        {
            return;
        }
        // Each outermost instance that uses a changed prefab: its link as it was (diffed against the old content), expanded
        // with the prefab as it is now. Ids are derived from the link ids, so the rebuilt objects keep theirs and every
        // reference to them resolves again when the snapshot is restored.
        OverlayPrefabSource oldContent;
        oldContent.overlay = std::move(previous);
        PrefabNesting::ResourcePrefabSource newContent;
        std::size_t rebuilt = 0;
        std::string firstName;
        for (nlohmann::json *instance : OutermostLinkRoots(sceneJson))
        {
            if (!UsesAnyPrefab(*instance, oldContent.overlay))
            {
                continue;
            }
            nlohmann::json link;
            if (!_appliedInstance.empty() && instance->value("uuid", std::string{}) == _appliedInstance)
            {
                // The instance ApplyPrefab wrote the prefab from: the prefab as it is now, with no overrides
                link = {{"uuid", _appliedInstance}, {"name", instance->value("name", std::string{})},
                        {"prefabInstance", {{"prefab", instance->value("prefabReference", std::string{})}}}};
                if (const auto place = instance->find("positionable"); place != instance->end() && place->is_object())
                {
                    for (const char *part : {"localPosition", "localRotation"})
                    {
                        if (const auto value = place->find(part); value != place->end())
                        {
                            link["positionable"][part] = *value;
                        }
                    }
                }
            }
            else if (_appliedLink && instance->value("uuid", std::string{}) == _appliedLink->first)
            {
                // The instance ApplyPrefabOverrides applied from: what it did not apply, on the prefabs as they are now
                link = JsonLimits::IterativeCopy(_appliedLink->second);
            }
            else
            {
                link = JsonLimits::IterativeCopy(*instance);
                if (!PrefabNesting::Collapse(link, oldContent) || !link.contains("prefabInstance"))
                {
                    continue; // its prefab is gone: left as it is
                }
            }
            PrefabNesting::ExpandReport report;
            PrefabNesting::Expand(link, newContent, report);
            if (report.errors > 0)
            {
                continue;
            }
            if (firstName.empty() && link.contains("name") && link["name"].is_string())
            {
                firstName = link["name"].get<std::string>();
            }
            *instance = std::move(link);
            ++rebuilt;
        }
        if (rebuilt == 0)
        {
            return;
        }
        auto after = std::make_shared<const std::string>(
            JsonLimits::IterativeDump(sceneJson, -1, ' ', false, nlohmann::json::error_handler_t::replace));
        if (*after == *before)
        {
            return;
        }
        if (const EditOutcome restored = RestoreSceneSnapshot(*after); !restored)
        {
            ServerLog::Warn("The prefab's instances couldn't be updated: " + restored.error());
            return;
        }
        EditOp op;
        op.undo = [this, before]() -> EditOutcome { return RestoreSceneSnapshot(*before); };
        op.redo = [this, after]() -> EditOutcome { return RestoreSceneSnapshot(*after); };
        op.undoBytes = before->size();
        op.redoBytes = after->size();
        MarkSceneChanged({}, true);
        RecordEdit(rebuilt == 1 ? "Update instance " + firstName : std::format("Update {} prefab instances", rebuilt), std::move(op));
        ServerLog::Info(std::format("Updated {} prefab instance{}", rebuilt, rebuilt == 1 ? "" : "s"));
    }

    void EditorServer::HandleGetPrefabOverrides(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetPrefabOverridesCmd cmd = GetPrefabOverridesCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        const std::shared_ptr<GameObject> root = OutermostLinkRoot(entity);
        if (root == nullptr)
        {
            SendError(clientSocket, std::format("'{}' isn't part of a prefab instance", SanitizeForLog(entity->GetName())));
            return;
        }
        nlohmann::json link = root->Serialize();
        PrefabNesting::ResourcePrefabSource source;
        if (!PrefabNesting::Collapse(link, source) || !link.contains("prefabInstance"))
        {
            SendError(clientSocket, std::format("The prefab '{}' is an instance of can't be read (see the log)",
                                                SanitizeForLog(root->GetName())));
            return;
        }
        const nlohmann::json &instance = link["prefabInstance"];
        std::string path;
        if (const auto prefab = Math::UUID::FromString(instance.value("prefab", std::string{})))
        {
            if (const IO::AssetMetadata *meta = IO::ResourceLoader::Instance().GetMetadata(*prefab))
            {
                path = meta->resourcePath.ToString();
            }
        }
        nlohmann::json info{{"rootId", root->GetUUID().ToString()},
                            {"prefab", instance.value("prefab", std::string{})},
                            {"path", path}};
        for (const char *key : ChangeKinds)
        {
            info[key] = instance.contains(key) ? instance[key] : nlohmann::json::array();
        }
        // Since 1.34.0. The res:// path of a prefab asset, or "" when it isn't indexed
        auto pathOf = [](const std::optional<Math::UUID> &prefab) -> std::string
        {
            const IO::AssetMetadata *meta = prefab ? IO::ResourceLoader::Instance().GetMetadata(*prefab) : nullptr;
            return meta != nullptr ? meta->resourcePath.ToString() : std::string{};
        };
        // The links entityId is in, outer to inner
        nlohmann::json linkPath = nlohmann::json::array();
        for (std::shared_ptr<GameObject> at = entity; at != nullptr; at = at->GetParent())
        {
            if (at->IsPrefabLinked())
            {
                const std::optional<Math::UUID> prefab = at->GetPrefabReference();
                linkPath.insert(linkPath.begin(), nlohmann::json{{"rootId", at->GetUUID().ToString()},
                                                                 {"prefab", prefab ? prefab->ToString() : std::string{}},
                                                                 {"path", pathOf(prefab)}});
            }
            if (at == root)
            {
                break;
            }
        }
        info["linkPath"] = std::move(linkPath);
        // Each entry: the scene ids it names (an object entry's objectId and componentId), and the prefabs it can be
        // applied to, level by level (ApplyPrefabOverrides' level is the index)
        const LinkLevels levels(*scene, *root, source);
        nlohmann::json applyTo = nlohmann::json::object();
        for (const char *kind : ChangeKinds)
        {
            nlohmann::json perEntry = nlohmann::json::array();
            for (nlohmann::json &entry : info[kind])
            {
                nlohmann::json choices = nlohmann::json::array();
                const auto placing = PlacingPath(kind, entry);
                const int deepest = levels.MaxLevel(kind, entry);
                for (int level = 0; placing && level <= deepest; ++level)
                {
                    const std::optional<Math::UUID> prefab = levels.PrefabAt(*placing, level);
                    choices.push_back({{"level", level}, {"prefab", prefab ? prefab->ToString() : std::string{}}, {"path", pathOf(prefab)}});
                }
                perEntry.push_back(std::move(choices));
                if (entry.is_object())
                {
                    const auto resolve = [&](const char *key) -> std::optional<std::string>
                    {
                        const auto value = entry.find(key);
                        return value != entry.end() && value->is_string()
                                   ? PrefabNesting::ResolveSourcePath(levels.linkId, levels.rootSource, value->get<std::string>())
                                   : std::nullopt;
                    };
                    if (const auto objectId = resolve("source"))
                    {
                        entry["objectId"] = *objectId;
                    }
                    if (std::string_view(kind) == "overrides")
                    {
                        if (const auto componentId = resolve("component"))
                        {
                            entry["componentId"] = *componentId;
                        }
                    }
                }
            }
            applyTo[kind] = std::move(perEntry);
        }
        info["applyTo"] = std::move(applyTo);
        BufferWriter response;
        WritePrefabOverrides(response, info);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleRevertPrefabOverrides(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const RevertPrefabOverridesCmd cmd = RevertPrefabOverridesCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        const std::shared_ptr<GameObject> root = OutermostLinkRoot(entity);
        if (root == nullptr)
        {
            SendError(clientSocket, std::format("'{}' isn't part of a prefab instance", SanitizeForLog(entity->GetName())));
            return;
        }
        if (!cmd.targets.is_array() || cmd.targets.empty())
        {
            SendError(clientSocket, "targets must be a non-empty array");
            return;
        }
        nlohmann::json link = root->Serialize();
        PrefabNesting::ResourcePrefabSource source;
        if (!PrefabNesting::Collapse(link, source) || !link.contains("prefabInstance"))
        {
            SendError(clientSocket, std::format("The prefab '{}' is an instance of can't be read (see the log)",
                                                SanitizeForLog(root->GetName())));
            return;
        }
        // Everything is checked first, so an unknown target changes nothing (the link is a copy)
        if (const auto taken = TakeChanges(link["prefabInstance"], cmd.targets); !taken)
        {
            SendError(clientSocket, taken.error());
            return;
        }
        if (const EditOutcome rebuilt = RebuildPrefabInstance(root->GetUUID().ToString(), link, Labelled("Revert", root->GetName()));
            !rebuilt)
        {
            SendError(clientSocket, "The instance couldn't be rebuilt: " + rebuilt.error());
            return;
        }
        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleApplyPrefabOverrides(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const ApplyPrefabOverridesCmd cmd = ApplyPrefabOverridesCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        const std::shared_ptr<GameObject> entity = FindEntity(*scene, cmd.entityId);
        if (entity == nullptr)
        {
            SendError(clientSocket, NotFoundMessage("Entity", cmd.entityId));
            return;
        }
        const std::shared_ptr<GameObject> root = OutermostLinkRoot(entity);
        if (root == nullptr)
        {
            SendError(clientSocket, std::format("'{}' isn't part of a prefab instance", SanitizeForLog(entity->GetName())));
            return;
        }
        if (cmd.level < -1)
        {
            SendError(clientSocket, "level must be -1 (the innermost prefab of each target) or a level of the link path (0 or more)");
            return;
        }
        nlohmann::json link = root->Serialize();
        PrefabNesting::ResourcePrefabSource source;
        if (!PrefabNesting::Collapse(link, source) || !link.contains("prefabInstance"))
        {
            SendError(clientSocket, std::format("The prefab '{}' is an instance of can't be read (see the log)",
                                                SanitizeForLog(root->GetName())));
            return;
        }
        // `link` keeps what is not applied: the instance is rebuilt from it once the prefabs are written
        const auto taken = TakeChanges(link["prefabInstance"], cmd.targets);
        if (!taken)
        {
            SendError(clientSocket, taken.error());
            return;
        }

        // The applied entries by the prefab that receives them, each with its paths made relative to that prefab
        struct Target
        {
            Math::UUID prefab;
            std::string prefix; // the path's ids above that prefab ("" for the instance's own prefab)
            nlohmann::json changes = nlohmann::json::object();
        };
        std::vector<Target> targets;
        const LinkLevels levels(*scene, *root, source);
        for (const char *kind : ChangeKinds)
        {
            const auto list = taken->find(kind);
            if (list == taken->end())
            {
                continue;
            }
            for (const nlohmann::json &entry : *list)
            {
                const auto placing = PlacingPath(kind, entry);
                const int deepest = levels.MaxLevel(kind, entry);
                if (!placing || deepest < 0)
                {
                    SendError(clientSocket, "An override of the instance names nothing it can be applied to");
                    return;
                }
                const int level = cmd.level < 0 ? deepest : cmd.level;
                if (level > deepest)
                {
                    SendError(clientSocket, std::format("A target is in {} prefab{} of the link path: it can't be applied to level {}",
                                                        deepest + 1, deepest == 0 ? "" : "s", level));
                    return;
                }
                const std::optional<Math::UUID> prefab = levels.PrefabAt(*placing, level);
                const nlohmann::json *prefabRoot = prefab ? source.LoadRoot(*prefab) : nullptr;
                if (prefabRoot == nullptr || !prefabRoot->is_object())
                {
                    SendError(clientSocket, std::format("The prefab at level {} of a target can't be read", level));
                    return;
                }
                const std::vector<std::string> parts = PathParts(*placing);
                const std::string prefix = JoinParts(parts, 0, std::min(parts.size(), static_cast<std::size_t>(level)));
                auto it = std::ranges::find_if(targets, [&](const Target &t) { return t.prefab == *prefab; });
                if (it != targets.end() && it->prefix != prefix)
                {
                    // Two instances of one prefab: what each gives it would compete
                    SendError(clientSocket, "The targets would apply to one prefab through two of its instances: apply "
                                            "them one instance at a time");
                    return;
                }
                if (it == targets.end())
                {
                    targets.push_back({*prefab, prefix});
                    it = targets.end() - 1;
                }
                it->changes[kind].push_back(StripEntry(kind, entry, level, prefabRoot->value("uuid", std::string{})));
            }
        }

        // Each prefab's new content: a link to it with only the applied changes, as the prefab in its own ids (a variant
        // stays a variant). Everything is checked before any file is written.
        struct Write
        {
            IO::ResourcePath resourcePath;
            std::filesystem::path file;
            std::string text;
        };
        std::vector<Write> writes;
        for (Target &target : targets)
        {
            const auto resolved = ResolvePrefabAsset(_project->root / "assets", target.prefab.ToString());
            if (!resolved)
            {
                SendError(clientSocket, "A prefab to apply to is gone: " + resolved.error());
                return;
            }
            const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
            const auto current = ReadPrefabFile(*resolved);
            if (!current)
            {
                SendError(clientSocket, current.error());
                return;
            }
            nlohmann::json changes = std::move(target.changes);
            changes["prefab"] = target.prefab.ToString();
            nlohmann::json applied{{"uuid", Math::UUID::Random().ToString()}, {"prefabInstance", std::move(changes)}};
            PrefabNesting::ExpandReport report;
            PrefabNesting::Expand(applied, source, report);
            if (report.errors > 0 || report.droppedChanges > 0)
            {
                SendError(clientSocket, std::format("The overrides can't be applied to {}: a change names something it does not "
                                                    "have (see the log)", shown));
                return;
            }
            std::optional<nlohmann::json> content = PrefabNesting::InstanceAsPrefab(applied, source);
            if (!content)
            {
                SendError(clientSocket, "The prefab " + shown + " can't be read to apply to (see the log)");
                return;
            }
            // A prefab can't come to contain itself: an instance of it, expanded with the new content, must expand
            OverlayPrefabSource check;
            check.overlay.emplace(target.prefab.ToString(), *content);
            nlohmann::json probe{{"uuid", Math::UUID::Random().ToString()}, {"prefabInstance", {{"prefab", target.prefab.ToString()}}}};
            PrefabNesting::ExpandReport probeReport;
            PrefabNesting::Expand(probe, check, probeReport);
            if (probeReport.errors > 0)
            {
                SendResponse(clientSocket, BuildDenial(ErrorCodePrefabCycle,
                                                       std::format("Applying would make {} contain itself (or fail to "
                                                                   "expand): nothing was written", shown)));
                return;
            }
            nlohmann::json file{{"name", current->value("name", std::string{})}, {"rootObject", std::move(*content)}};
            std::string text = SceneFileText(file);
            if (text.size() > MaxClipboardBytes)
            {
                SendError(clientSocket, std::format("{} would be larger than {} MiB as text and can't be saved", shown,
                                                    MaxClipboardBytes / (1024 * 1024)));
                return;
            }
            writes.push_back({resolved->resourcePath, resolved->file, std::move(text)});
        }
        for (const Write &write : writes)
        {
            if (auto written = IO::WriteTextFileAtomically(write.file, write.text); !written)
            {
                SendError(clientSocket, ClientText::Failure("Couldn't write " + SanitizeForLog(write.resourcePath.ToString()),
                                                            "the file could not be written", written.error()));
                return;
            }
        }
        // One update of the scene for all the files: the instance applied from is rebuilt from what it did not apply, the
        // other instances keep their overrides
        IO::ResourceLoader::RescanResult changes;
        for (const Write &write : writes)
        {
            switch (IO::ResourceLoader::Instance().RefreshAsset(write.resourcePath))
            {
            case IO::ResourceLoader::RefreshResult::Added:
                changes.added.push_back(write.resourcePath);
                break;
            case IO::ResourceLoader::RefreshResult::Missing:
                break;
            default:
                changes.modified.push_back(write.resourcePath);
                break;
            }
            ServerLog::Info("Applied overrides to prefab " + SanitizeForLog(write.resourcePath.ToString()));
        }
        _appliedLink.emplace(root->GetUUID().ToString(), std::move(link));
        ApplyAssetChanges(changes);
        _appliedLink.reset();

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    // ==================== The prefab stage (protocol 1.26.0) ====================

    namespace
    {
        constexpr std::string_view StageModeName(const EditorServer::PrefabStageMode mode)
        {
            return mode == EditorServer::PrefabStageMode::Context ? "context" : "isolated";
        }

        std::optional<EditorServer::PrefabStageMode> ParseStageMode(const std::string &text)
        {
            if (text.empty() || text == "isolated")
            {
                return EditorServer::PrefabStageMode::Isolated;
            }
            if (text == "context")
            {
                return EditorServer::PrefabStageMode::Context;
            }
            return std::nullopt;
        }

        /// The size and a hash of a file's bytes, what a stage compares to tell its own writes from another program's
        std::optional<std::pair<std::uintmax_t, std::size_t>> FileStamp(const std::filesystem::path &file)
        {
            auto text = ReadTextFile(file);
            if (!text)
            {
                return std::nullopt;
            }
            return std::pair<std::uintmax_t, std::size_t>{text->size(), std::hash<std::string>{}(*text)};
        }

        /// The objects of `scene` linked to the prefab `prefab` (its instances), in hierarchy order
        std::vector<std::shared_ptr<GameObject>> PrefabInstances(const Scene &scene, const Math::UUID &prefab)
        {
            std::vector<std::shared_ptr<GameObject>> found;
            scene.TraverseAll([&](const std::shared_ptr<GameObject> &object)
            {
                if (const std::optional<Math::UUID> &link = object->GetPrefabReference(); link.has_value() && *link == prefab)
                {
                    found.push_back(object);
                }
            });
            return found;
        }
    }

    bool EditorServer::IsRefusedWhilePrefabStageOpen(const uint8_t commandType)
    {
        switch (static_cast<CommandType>(commandType))
        {
        // Each saves, opens, swaps or plays "the loaded scene", which is the stage while it is open
        case CommandType::SaveSceneToFile:
        case CommandType::SaveScene:
        case CommandType::OpenScene:
        case CommandType::NewScene:
        case CommandType::LoadScene:
        case CommandType::CreateScene:
        case CommandType::DeleteScene:
        case CommandType::RestoreAutosave:
        case CommandType::DiscardAutosave:
        case CommandType::FlushAutosave:
        case CommandType::WritePlaySnapshot:
        // Prefab links: no instance inside a stage (a cycle can't be made), and the scene's own prefab commands wait
        case CommandType::CreatePrefab:
        case CommandType::InstantiatePrefab:
        case CommandType::ApplyPrefab:
        case CommandType::UnpackPrefab:
        case CommandType::RevertPrefabOverrides:
        case CommandType::ApplyPrefabOverrides:
        // One stage at a time
        case CommandType::OpenPrefabStage:
            return true;
        default:
            return false;
        }
    }

    std::string EditorServer::ProtectedScenePath() const
    {
        if (_stage != nullptr)
        {
            // The parked scene is still the open scene's file's (OpenScenePath answers for the loaded scene, the stage)
            return _stage->parkedScene != nullptr && _stage->parkedScene.get() == _openScene ? _openScenePath : std::string{};
        }
        return OpenScenePath();
    }

    std::shared_ptr<GameObject> EditorServer::StageRoot() const
    {
        const Scene *scene = SceneManager::GetCurScene();
        if (_stage == nullptr || scene == nullptr || scene->GetRootGameObjectCount() != 1)
        {
            return nullptr;
        }
        return scene->GetRootGameObjects().front();
    }

    GameObject *EditorServer::StageAnchor() const
    {
        if (_stage == nullptr || !_stage->anchor.has_value() || _stage->parkedScene == nullptr)
        {
            return nullptr;
        }
        return _stage->parkedScene->FindGameObjectByUUID(*_stage->anchor).get();
    }

    nlohmann::json EditorServer::GetPrefabStageInfo() const
    {
        if (_stage == nullptr)
        {
            return nlohmann::json{{"open", false}};
        }
        const Scene *parked = _stage->parkedScene.get();
        nlohmann::json info{
            {"open", true},
            {"prefabUuid", _stage->prefabUuid.ToString()},
            {"path", _stage->path},
            {"name", _stage->name},
            {"mode", StageModeName(_stage->mode)},
            {"dirty", _sceneRevision != _savedRevision},
            {"revision", _sceneRevision},
            {"savedRevision", _savedRevision},
            {"contextAvailable", parked != nullptr && !PrefabInstances(*parked, _stage->prefabUuid).empty()},
            {"rootLocked", _stage->mode == PrefabStageMode::Context},
            {"sceneName", parked != nullptr ? parked->sceneName : std::string{}},
            {"scenePath", ProtectedScenePath()},
            {"warnings", _stage->warnings},
            {"externalChange", _stage->externalChange},
            {"orphaned", _stage->orphaned},
        };
        if (_stage->anchor.has_value())
        {
            info["anchorEntityId"] = _stage->anchor->ToString();
        }
        return info;
    }

    void EditorServer::SendPrefabStageInfo(const int clientSocket)
    {
        BufferWriter response;
        WritePrefabStageInfo(response, GetPrefabStageInfo());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::PushPrefabStageChanged()
    {
        if (_stage != nullptr)
        {
            _stage->reportedDirty = _sceneRevision != _savedRevision;
        }
        _events.Push("prefabStageChanged", nlohmann::json{{"stage", GetPrefabStageInfo()}});
    }

    bool EditorServer::RefuseLockedStageRoot(const int clientSocket, const GameObject &entity)
    {
        if (_stage == nullptr || _stage->mode != PrefabStageMode::Context)
        {
            return false;
        }
        const std::shared_ptr<GameObject> root = StageRoot();
        if (root == nullptr || root.get() != &entity)
        {
            return false;
        }
        SendError(clientSocket, std::format("The root of the prefab '{}' is shown where its instance is (In Scene): its "
                                            "transform is locked. Switch to Isolated to edit it",
                                            SanitizeForLog(_stage->name)));
        return true;
    }

    void EditorServer::KeepStageRootPlaced()
    {
        if (_stage == nullptr || _stage->mode != PrefabStageMode::Context)
        {
            return;
        }
        const GameObject *anchor = StageAnchor();
        const std::shared_ptr<GameObject> root = StageRoot();
        if (anchor == nullptr || anchor->GetPositionable() == nullptr || root == nullptr || root->GetPositionable() == nullptr)
        {
            return;
        }
        const Transform placed = anchor->GetPositionable()->GetGlobalTransform();
        const Transform current = root->GetPositionable()->GetLocalTransform();
        if (!(current == placed))
        {
            // Not the anchor's: the file's (an Isolated edit undone or redone, a snapshot taken with the file's transform)
            _stage->rootFileTransform = current;
            root->GetPositionable()->SetLocalTransform(placed);
        }
    }

    void EditorServer::ApplyPrefabStageMode(const PrefabStageMode mode, const bool opening)
    {
        PrefabStage &stage = *_stage;
        if (!opening)
        {
            stage.modeCamera[static_cast<std::size_t>(stage.mode)] = _editorCamera;
        }
        const std::shared_ptr<GameObject> root = StageRoot();
        Positionable *rootPlace = root != nullptr ? root->GetPositionable() : nullptr;
        bool moved = false;
        if (mode == PrefabStageMode::Context)
        {
            const GameObject *anchor = StageAnchor();
            if (rootPlace != nullptr && anchor != nullptr && anchor->GetPositionable() != nullptr)
            {
                // The root is shown where the instance is: its own transform is what the file keeps
                if (!stage.rootFileTransform.has_value())
                {
                    stage.rootFileTransform = rootPlace->GetLocalTransform();
                }
                rootPlace->SetLocalTransform(anchor->GetPositionable()->GetGlobalTransform());
                moved = true;
            }
        }
        else if (stage.rootFileTransform.has_value())
        {
            if (rootPlace != nullptr)
            {
                rootPlace->SetLocalTransform(*stage.rootFileTransform);
                moved = true;
            }
            stage.rootFileTransform.reset();
        }
        stage.mode = mode;

        // Each mode keeps its own camera; the first In Scene view is the scene's camera, so the prefab appears in place
        const std::optional<EditorCameraState> &remembered = stage.modeCamera[static_cast<std::size_t>(mode)];
        if (remembered.has_value())
        {
            _editorCamera = *remembered;
        }
        else if (mode == PrefabStageMode::Context)
        {
            _editorCamera = stage.sceneCamera;
        }
        NoteViewChanged();

        if (moved && !opening)
        {
            // Not an edit: what was saved stays saved (the revision moves so clients refetch the root's transform)
            const bool clean = _sceneRevision == _savedRevision;
            ++_sceneRevision;
            if (clean)
            {
                _savedRevision = _sceneRevision;
            }
            NoteSceneChanged();
            PushSceneChanged(SubtreeIds(*root));
        }
    }

    void EditorServer::HandleOpenPrefabStage(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const OpenPrefabStageCmd cmd = OpenPrefabStageCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded: a prefab stage parks the open scene");
            return;
        }
        if (!scene->IsEditMode())
        {
            SendError(clientSocket, "A prefab stage opens over a scene opened for editing, not one that runs");
            return;
        }
        const std::optional<PrefabStageMode> mode = ParseStageMode(cmd.mode);
        if (!mode.has_value())
        {
            SendError(clientSocket, "mode must be \"isolated\" or \"context\", not '" + SanitizeForLog(cmd.mode) + "'");
            return;
        }
        if (_history.InGroup())
        {
            SendResponse(clientSocket, BuildDenial(ErrorCodeEditGroupOpen,
                                                   "An edit group is open: end it before opening a prefab stage"));
            return;
        }

        // Everything about the file is checked before anything changes, so a refused one leaves the scene as it is
        const auto resolved = ResolvePrefabAsset(_project->root / "assets", cmd.uuidOrPath);
        if (!resolved)
        {
            SendError(clientSocket, resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());
        const auto prefab = ReadPrefabFile(*resolved);
        if (!prefab)
        {
            SendError(clientSocket, prefab.error());
            return;
        }
        const nlohmann::json &rootJson = prefab->at("rootObject");
        const ClipboardScan scan =
            ScanTree(*prefab, {&rootJson}, [](std::string_view name) { return IsValidAssetName(name); });
        if (scan.values > MaxClipboardValues)
        {
            SendError(clientSocket, std::format("The prefab has more than {} values", MaxClipboardValues));
            return;
        }
        if (scan.objects > MaxClipboardObjects)
        {
            SendError(clientSocket, std::format("The prefab has more than {} objects", MaxClipboardObjects));
            return;
        }
        if (scan.badAssetPath)
        {
            SendError(clientSocket, "The prefab names an asset path outside the project's assets folder");
            return;
        }
        if (scan.levels > JsonLimits::MaxHierarchyDepth)
        {
            SendError(clientSocket, std::format("The prefab nests deeper than the {} levels a scene may have",
                                                JsonLimits::MaxHierarchyDepth));
            return;
        }
        const Math::UUID prefabUuid = PrefabAssetUuid(resolved->resourcePath);
        const std::string prefabName = prefab->at("name").get<std::string>();

        // The anchor (Context placement): the instance asked for, or the first one in the scene
        const std::vector<std::shared_ptr<GameObject>> instances = PrefabInstances(*scene, prefabUuid);
        std::optional<Math::UUID> anchor;
        if (!cmd.anchorEntityId.empty())
        {
            const std::shared_ptr<GameObject> asked = FindEntity(*scene, cmd.anchorEntityId);
            if (asked == nullptr)
            {
                SendError(clientSocket, NotFoundMessage("Entity", cmd.anchorEntityId));
                return;
            }
            const std::optional<Math::UUID> link = asked->GetPrefabReference();
            if (!link.has_value() || *link != prefabUuid)
            {
                SendError(clientSocket, std::format("'{}' isn't an instance of the prefab {}", SanitizeForLog(asked->GetName()),
                                                    shown));
                return;
            }
            anchor = asked->GetUUID();
        }
        else if (!instances.empty())
        {
            anchor = instances.front()->GetUUID();
        }

        // The stage: exactly the file's tree, with the file's own UUIDs (not InstantiatePrefab, which renumbers). A
        // reference resolves against the tree only: one to anything outside it is null, and is saved empty.
        std::unique_ptr<Scene> stageScene = Scene::Create(prefabName);
        stageScene->SetEditMode(true);
        ReferenceResolver resolver;
        std::shared_ptr<GameObject> root;
        // Links inside the prefab (nested prefabs) are shown expanded; SavePrefabStage collapses them again. The root
        // itself is the prefab's content, never a link to it.
        nlohmann::json expandedRoot;
        if (PrefabNesting::ContainsLinks(rootJson))
        {
            expandedRoot = JsonLimits::IterativeCopy(rootJson);
            PrefabNesting::Expand(expandedRoot, "Prefab stage");
        }
        try
        {
            root = GameObject::Deserialize(expandedRoot.is_null() ? rootJson : expandedRoot, &resolver);
        }
        catch (const std::exception &e)
        {
            SendError(clientSocket, shown + " is not a usable prefab: its objects can't be built (" +
                                        SanitizeForLog(e.what()) + ")");
            return;
        }
        if (root == nullptr)
        {
            SendError(clientSocket, shown + " is not a usable prefab: its root object can't be built");
            return;
        }
        stageScene->AddRootGameObject(root);
        resolver.ResolveAll();
        const std::size_t externalReferences = resolver.GetMissCount();
        std::size_t linkedObjects = 0;
        stageScene->TraverseAll([&](const std::shared_ptr<GameObject> &object)
        {
            // A legacy copy with a link (an expanded link is a real nested instance, saved as its link)
            if (object != root && object->GetPrefabReference().has_value() && !object->IsPrefabLinked())
            {
                ++linkedObjects;
            }
        });

        auto stage = std::make_unique<PrefabStage>();
        stage->prefabUuid = prefabUuid;
        stage->path = resolved->resourcePath.ToString();
        stage->name = prefabName;
        stage->anchor = anchor;
        if (const auto stamp = FileStamp(resolved->file); stamp.has_value())
        {
            stage->fileSize = stamp->first;
            stage->fileHash = stamp->second;
        }
        if (externalReferences > 0)
        {
            stage->warnings.push_back(std::format(
                "{} reference{} to objects outside the prefab {} cleared: a prefab can only refer to its own objects, and "
                "Save writes {} empty", externalReferences, externalReferences == 1 ? "" : "s",
                externalReferences == 1 ? "was" : "were", externalReferences == 1 ? "it" : "them"));
        }
        if (linkedObjects > 0)
        {
            stage->warnings.push_back(std::format(
                "The prefab contains {} linked object{} (nested prefab instance{}): edited as plain objects, the link{} kept "
                "in the file", linkedObjects, linkedObjects == 1 ? "" : "s", linkedObjects == 1 ? "" : "s",
                linkedObjects == 1 ? " is" : "s are"));
        }
        if (*mode == PrefabStageMode::Context && !anchor.has_value())
        {
            stage->warnings.push_back("No instance of the prefab is in the open scene: In Scene shows it at its own position");
        }

        // Park the open scene with everything that goes with it, and make the stage the loaded scene
        stage->parkedRevision = _sceneRevision;
        stage->parkedSavedRevision = _savedRevision;
        stage->sceneCamera = _editorCamera;
        stage->parkedAutosavePending = _autosavePending;
        stage->parkedAutosaveProtected = _autosaveProtected;
        stage->parkedAutosaveWarned = _autosaveWarned;
        stage->parkedProtectedAutosaveWarned = _protectedAutosaveWarned;
        stage->parkedLastAutosave = _lastAutosave;
        EditHistory stageHistory;
        stageHistory.SetLimits(_history.GetMaxSteps(), _history.GetMaxBytes());
        stageHistory.SetCoalesceWindow(_history.GetCoalesceWindow());
        stage->parkedHistory = std::move(_history);
        _history = std::move(stageHistory);
        stage->parkedScene = SceneManager::SwapLoadedScene(std::move(stageScene));
        _autosavePending = false;
        _stage = std::move(stage);

        // The stage starts saved, at a new revision (the revision only grows), with an empty history
        ++_sceneRevision;
        _savedRevision = _sceneRevision;
        _history.MarkSaved();
        NoteSceneChanged();
        ApplyPrefabStageMode(*mode, true);

        // Another scene for every client: every id it holds is invalid
        PushSceneChanged({}, true);
        PushHistoryChanged();
        PushPrefabStageChanged();
        ServerLog::PublicInfo(std::format("Opened prefab stage {} ({})", _stage->path, StageModeName(*mode)));
        SendPrefabStageInfo(clientSocket);
    }

    void EditorServer::HandleSetPrefabStageMode(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetPrefabStageModeCmd cmd = SetPrefabStageModeCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        if (_stage == nullptr)
        {
            SendError(clientSocket, "No prefab stage is open");
            return;
        }
        const std::optional<PrefabStageMode> mode = ParseStageMode(cmd.mode);
        if (!mode.has_value() || cmd.mode.empty())
        {
            SendError(clientSocket, "mode must be \"isolated\" or \"context\", not '" + SanitizeForLog(cmd.mode) + "'");
            return;
        }
        if (*mode != _stage->mode)
        {
            ApplyPrefabStageMode(*mode, false);
            PushPrefabStageChanged();
        }
        SendPrefabStageInfo(clientSocket);
    }

    void EditorServer::HandleSavePrefabStage(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        if (!payload.empty())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        if (_stage == nullptr)
        {
            SendError(clientSocket, "No prefab stage is open");
            return;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        if (_stage->orphaned)
        {
            SendError(clientSocket, std::format("The prefab file of '{}' was deleted: it can't be saved. Close the stage and "
                                                "discard the changes", SanitizeForLog(_stage->name)));
            return;
        }
        const Scene *scene = SceneManager::GetCurScene();
        const std::shared_ptr<GameObject> root = StageRoot();
        if (root == nullptr)
        {
            SendError(clientSocket, std::format("A prefab has exactly one root object, and the stage has {}: put every object "
                                                "under one root", scene != nullptr ? scene->GetRootGameObjectCount() : 0));
            return;
        }
        // A prefab can't contain an instance of itself (the stage refuses InstantiatePrefab; this is for pasted links)
        bool cycle = false;
        for (const std::shared_ptr<GameObject> &object : root->GetChildrenRecursive())
        {
            if (const std::optional<Math::UUID> &link = object->GetPrefabReference(); link.has_value() && *link == _stage->prefabUuid)
            {
                cycle = true;
                break;
            }
        }
        if (cycle)
        {
            SendResponse(clientSocket, BuildDenial(ErrorCodePrefabCycle,
                                                   std::format("An object under '{}' is linked to the prefab itself: unlink "
                                                               "it (a prefab can't contain itself)",
                                                               SanitizeForLog(root->GetName()))));
            return;
        }
        const auto resolved = ResolvePrefabAsset(_project->root / "assets", _stage->prefabUuid.ToString());
        if (!resolved)
        {
            SendError(clientSocket, "The prefab's file can't be found: " + resolved.error());
            return;
        }
        const std::string shown = SanitizeForLog(resolved->resourcePath.ToString());

        // The file's form: the root with the transform the file keeps (In Scene shows it at the anchor), the self link left
        // out, the prefab's own name kept (the root's is the root object's, which the stage may have renamed)
        nlohmann::json prefabJson;
        Positionable *rootPlace = root->GetPositionable();
        if (_stage->rootFileTransform.has_value() && rootPlace != nullptr)
        {
            const Transform placed = rootPlace->GetLocalTransform();
            rootPlace->SetLocalTransform(*_stage->rootFileTransform);
            prefabJson = PrefabJsonOf(root, _stage->name, std::nullopt);
            rootPlace->SetLocalTransform(placed);
        }
        else
        {
            prefabJson = PrefabJsonOf(root, _stage->name, std::nullopt);
        }
        // Links inside the prefab (shown expanded on the stage) are written as links
        CollapseForFile(prefabJson, "SavePrefabStage");
        const std::string text = SceneFileText(prefabJson);
        if (text.size() > MaxClipboardBytes)
        {
            SendError(clientSocket, std::format("The prefab would be larger than {} MiB as text and can't be saved",
                                                MaxClipboardBytes / (1024 * 1024)));
            return;
        }
        if (auto written = IO::WriteTextFileAtomically(resolved->file, text); !written)
        {
            SendError(clientSocket, ClientText::Failure("Couldn't write " + shown, "the file could not be written", written.error()));
            return;
        }
        // Our own write: the watcher's check that follows sees the file as the stage has it
        _stage->path = resolved->resourcePath.ToString();
        _stage->fileSize = text.size();
        _stage->fileHash = std::hash<std::string>{}(text);
        _stage->externalChange = false;
        _savedRevision = _sceneRevision;
        _history.MarkSaved();
        // The asset's cache is refreshed, so the next instantiation sees what was saved; assetsChanged {modified} follows
        NoteAssetWritten(resolved->resourcePath, true);
        PushSceneChanged();
        PushPrefabStageChanged();
        ServerLog::PublicInfo("Saved prefab " + shown);
        SendPrefabStageInfo(clientSocket);
    }

    void EditorServer::ClosePrefabStageNow()
    {
        if (_stage == nullptr)
        {
            return;
        }
        // A group left open on the stage's history goes with it
        (void)_history.CloseGroups();
        std::unique_ptr<PrefabStage> stage = std::move(_stage);
        std::unique_ptr<Scene> stageScene = SceneManager::SwapLoadedScene(std::move(stage->parkedScene));
        _history = std::move(stage->parkedHistory);
        _editorCamera = stage->sceneCamera;
        _autosavePending = stage->parkedAutosavePending;
        _autosaveProtected = stage->parkedAutosaveProtected;
        _autosaveWarned = stage->parkedAutosaveWarned;
        _protectedAutosaveWarned = stage->parkedProtectedAutosaveWarned;
        _lastAutosave = stage->parkedLastAutosave;
        // The revision only grows; the scene is as saved as it was when it was parked
        const bool wasSaved = stage->parkedRevision == stage->parkedSavedRevision;
        ++_sceneRevision;
        _savedRevision = wasSaved ? _sceneRevision : stage->parkedSavedRevision;
        if (stageScene != nullptr)
        {
            // Edit mode: nothing is attached, so this only lets the objects go
            stageScene->Clear();
            stageScene.reset();
        }
        NoteSceneChanged();
        NoteViewChanged();
        PushSceneChanged({}, true);
        PushHistoryChanged();
        PushPrefabStageChanged();
        // Prefabs saved while the scene was parked: its instances update now
        if (!_pendingPrefabChanges.empty())
        {
            std::unordered_map<std::string, nlohmann::json> pending = std::move(_pendingPrefabChanges);
            _pendingPrefabChanges.clear();
            PropagatePrefabChanges(std::move(pending));
        }
    }

    void EditorServer::DiscardPrefabStage(const std::string_view reason)
    {
        if (_stage == nullptr)
        {
            return;
        }
        const std::string path = _stage->path;
        const bool dirty = _sceneRevision != _savedRevision;
        ClosePrefabStageNow();
        ServerLog::Info(std::format("Closed the prefab stage {} without saving{} ({})", path,
                                    dirty ? ", dropping its unsaved changes" : "", reason));
    }

    void EditorServer::HandleClosePrefabStage(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const ClosePrefabStageCmd cmd = ClosePrefabStageCmd::Deserialize(reader);
        if (reader.HasData())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        if (_stage == nullptr)
        {
            SendError(clientSocket, "No prefab stage is open");
            return;
        }
        if (_sceneRevision != _savedRevision && !cmd.discard)
        {
            SendResponse(clientSocket, BuildDenial(ErrorCodeUnsavedChanges,
                                                   std::format("The prefab '{}' has unsaved changes: save it first, or close "
                                                               "with discard", SanitizeForLog(_stage->name))));
            return;
        }
        const std::string path = _stage->path;
        const bool dropped = _sceneRevision != _savedRevision;
        ClosePrefabStageNow();
        ServerLog::PublicInfo(std::format("Closed prefab stage {}{}", path, dropped ? " (unsaved changes discarded)" : ""));
        SendPrefabStageInfo(clientSocket);
    }

    void EditorServer::HandleGetPrefabStage(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        if (!payload.empty())
        {
            SendError(clientSocket, "Malformed payload: trailing bytes");
            return;
        }
        SendPrefabStageInfo(clientSocket);
    }

    void EditorServer::CheckPrefabStageFile()
    {
        if (_stage == nullptr || !_project)
        {
            return;
        }
        bool changed = false;
        const IO::AssetMetadata *meta = IO::ResourceLoader::Instance().GetMetadata(_stage->prefabUuid);
        std::filesystem::path file;
        if (meta != nullptr && meta->resourcePath.GetType() == IO::PathType::Resource)
        {
            if (const auto resolved = ResolveAssetPath(_project->root / "assets", meta->resourcePath.ToString()); resolved)
            {
                file = resolved->file;
                // A move keeps the UUID: the stage follows the file
                if (resolved->resourcePath.ToString() != _stage->path)
                {
                    _stage->path = resolved->resourcePath.ToString();
                    changed = true;
                }
            }
        }
        std::error_code error;
        const bool exists = !file.empty() && std::filesystem::is_regular_file(file, error);
        if (!exists)
        {
            if (!_stage->orphaned)
            {
                _stage->orphaned = true;
                changed = true;
                ServerLog::Warn(std::format("The prefab file of the open prefab stage ({}) was deleted: the stage can't be "
                                            "saved", _stage->path));
            }
        }
        else
        {
            if (_stage->orphaned)
            {
                _stage->orphaned = false;
                changed = true;
            }
            if (const auto stamp = FileStamp(file);
                stamp.has_value() && (stamp->first != _stage->fileSize || stamp->second != _stage->fileHash))
            {
                // Not the stage's own write: another program (or a client's other command) changed the file
                if (!_stage->externalChange)
                {
                    _stage->externalChange = true;
                    changed = true;
                }
                _stage->fileSize = stamp->first;
                _stage->fileHash = stamp->second;
            }
        }
        if (changed)
        {
            PushPrefabStageChanged();
        }
    }

    // ==================== Undo, redo and autosave (#6, E6) ====================

    std::string EditorServer::SnapshotScene(const Scene &scene) const
    {
        // A stage shown In Scene holds its root at the anchor: the snapshot has the file's transform, so a restore in
        // either mode starts from the same data (KeepStageRootPlaced places it again)
        Positionable *rootPlace = nullptr;
        std::optional<Transform> placed;
        if (_stage != nullptr && _stage->rootFileTransform.has_value() && &scene == SceneManager::GetCurScene())
        {
            if (const std::shared_ptr<GameObject> root = StageRoot(); root != nullptr && root->GetPositionable() != nullptr)
            {
                rootPlace = root->GetPositionable();
                placed = rootPlace->GetLocalTransform();
                rootPlace->SetLocalTransform(*_stage->rootFileTransform);
            }
        }
        // Without recursion: the scene can nest as deep as its cap
        std::string text = JsonLimits::IterativeDump(scene.Serialize(), -1, ' ', false, nlohmann::json::error_handler_t::replace);
        if (rootPlace != nullptr)
        {
            rootPlace->SetLocalTransform(*placed);
        }
        return text;
    }

    EditOutcome EditorServer::RestoreSceneSnapshot(const std::string &snapshot)
    {
        Scene *const current = SceneManager::GetCurScene();
        if (current == nullptr)
        {
            return std::unexpected(std::string("No scene loaded"));
        }
        if (JsonLimits::SceneJsonTooDeep(snapshot))
        {
            return std::unexpected(JsonLimits::SceneJsonTooDeepMessage());
        }
        const nlohmann::json sceneJson = nlohmann::json::parse(snapshot, nullptr, false);
        if (sceneJson.is_discarded())
        {
            return std::unexpected(std::string("The scene snapshot isn't valid JSON"));
        }
        // Built before anything is touched, so a snapshot that can't be built leaves the scene as it is
        std::unique_ptr<Scene> scene = Scene::FromJSON(sceneJson, true);
        if (scene == nullptr)
        {
            return std::unexpected(std::string("The scene couldn't be built again from its snapshot (see the log)"));
        }

        // The same scene as far as a client can tell: its UUID, its file, edit mode
        scene->sceneName = current->sceneName;
        scene->SetUUID(current->GetUUID());
        scene->SetResourcePath(current->GetResourcePath());
        scene->SetEditMode(true);
        Scene *const restored = scene.get();
        const bool wasOpenScene = current == _openScene;

        if (_stage != nullptr)
        {
            // The stage is never a stored scene: it is swapped in place, the old copy let go (edit mode, nothing attached)
            std::unique_ptr<Scene> replaced = SceneManager::SwapLoadedScene(std::move(scene));
            if (replaced != nullptr)
            {
                replaced->Clear();
                replaced.reset();
            }
            KeepStageRootPlaced();
            EditEffect stageEffect;
            stageEffect.full = true;
            return stageEffect;
        }

        SceneManager::AddScene(std::move(scene), true);
        SceneManager::ProcessAnyPendingSceneChange();
        if (SceneManager::GetCurScene() != restored)
        {
            return std::unexpected(std::string("The scene couldn't be loaded"));
        }
        if (wasOpenScene)
        {
            _openScene = restored;
        }

        // Every object is new: the ids are the same, but a client refetches everything
        EditEffect effect;
        effect.full = true;
        return effect;
    }

    void EditorServer::PushHistoryChanged()
    {
        _events.Push("historyChanged", nlohmann::json{{"canUndo", _history.CanUndo()},
                                                       {"canRedo", _history.CanRedo()},
                                                       {"label", _history.UndoLabel()},
                                                       {"redoLabel", _history.RedoLabel()},
                                                       {"undoCount", _history.Cursor()},
                                                       {"redoCount", _history.StepCount() - _history.Cursor()}});
    }

    void EditorServer::RecordEdit(std::string label, EditOp op)
    {
        // Undo is for a scene opened for editing: in any other (a host that plays) the ops would run component
        // callbacks and rebuild the scene as an edit-mode one
        const Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr || !scene->IsEditMode())
        {
            return;
        }
        const EditHistory::Recorded recorded = _history.Record(std::move(label), std::move(op));
        if (recorded == EditHistory::Recorded::NewStep)
        {
            PushHistoryChanged();
            NoteEditStepEnded();
        }
        else if (recorded == EditHistory::Recorded::Coalesced)
        {
            // The step before it changed (its label and place did not): no new event, but the scene did change
            NoteEditStepEnded();
        }
    }

    void EditorServer::CloseEditGroups()
    {
        const EditHistory::GroupEnd ended = _history.CloseGroups();
        if (ended != EditHistory::GroupEnd::NotOpen)
        {
            // CanUndo and CanRedo are false while a group is open, and may not be now
            PushHistoryChanged();
        }
        if (ended == EditHistory::GroupEnd::Committed)
        {
            NoteEditStepEnded();
            FlushAutosave();
        }
        else if (ended == EditHistory::GroupEnd::NoChange)
        {
            NoteGroupWithoutChange();
            FlushAutosave();
        }
    }

    void EditorServer::NoteGroupWithoutChange()
    {
        // The group's writes each moved the scene revision, and the scene is what it was before them: it is as saved as
        // it was (a state that was saved stays so, one that was not stays unsaved), and an autosave written for the
        // writes is out of date. The event carries the saved revision.
        if (_history.IsAtSavedState())
        {
            _savedRevision = _sceneRevision;
        }
        NoteEditStepEnded();
        PushSceneChanged();
    }

    void EditorServer::UndoOrRedo(int clientSocket, const bool undo)
    {
        if (SceneManager::GetCurScene() == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        if (!SceneManager::GetCurScene()->IsEditMode())
        {
            SendError(clientSocket, "Undo and redo work on a scene opened for editing, not on one that runs");
            return;
        }

        const size_t stepsBefore = _history.StepCount();
        std::expected<EditHistory::Applied, std::string> applied = undo ? _history.Undo() : _history.Redo();
        if (!applied)
        {
            if (_history.StepCount() != stepsBefore)
            {
                // A step failed halfway and the history was cleared: the scene may have changed in a way no step
                // describes, so a client refetches everything
                MarkSceneChanged({}, true);
                PushHistoryChanged();
            }
            SendError(clientSocket, applied.error());
            return;
        }

        // In Scene: the stage root stays at the anchor (an undone Isolated edit of it changes what the file keeps)
        KeepStageRootPlaced();
        // A change like any other (the revision only grows), and the scene is saved again when the step led back to
        // the state that was saved
        ++_sceneRevision;
        NoteSceneChanged();
        if (applied->effect.inexact)
        {
            // The scene isn't exactly what was saved even if the history says it is (a transform the object didn't
            // have before can't be taken away again)
            _history.ForgetSaved();
        }
        if (_history.IsAtSavedState())
        {
            _savedRevision = _sceneRevision;
        }
        PushSceneChanged(std::move(applied->effect.entityIds), applied->effect.full);
        PushHistoryChanged();
        NoteEditStepEnded();

        BufferWriter response;
        WriteEditResult(response, applied->label, _sceneRevision, _history.CanUndo(), _history.CanRedo(), _savedRevision);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleUndo(int clientSocket)
    {
        UndoOrRedo(clientSocket, true);
    }

    void EditorServer::HandleRedo(int clientSocket)
    {
        UndoOrRedo(clientSocket, false);
    }

    void EditorServer::HandleBeginEditGroup(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const BeginEditGroupCmd cmd = BeginEditGroupCmd::Deserialize(reader);

        std::string label = SanitizeForLog(cmd.label, 100);
        if (label.empty())
        {
            label = "Edit";
        }
        const bool outermost = !_history.InGroup();
        if (!_history.BeginGroup(std::move(label)))
        {
            SendError(clientSocket, std::format("Edit groups can't be nested more than {} deep",
                                                EditHistory::MaxGroupDepth));
            return;
        }
        if (outermost)
        {
            // CanUndo and CanRedo are false while the group is open
            PushHistoryChanged();
        }

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleEndEditGroup(int clientSocket)
    {
        const EditHistory::GroupEnd ended = _history.EndGroup();
        if (ended == EditHistory::GroupEnd::NotOpen)
        {
            SendError(clientSocket, "No edit group is open");
            return;
        }
        if (ended == EditHistory::GroupEnd::Committed || ended == EditHistory::GroupEnd::Empty ||
            ended == EditHistory::GroupEnd::NoChange)
        {
            PushHistoryChanged();
        }
        if (ended == EditHistory::GroupEnd::Committed)
        {
            NoteEditStepEnded();
        }
        else if (ended == EditHistory::GroupEnd::NoChange)
        {
            NoteGroupWithoutChange();
        }

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetHistory(int clientSocket)
    {
        nlohmann::json entries = nlohmann::json::array();
        for (const EditHistory::Entry &entry : _history.Entries())
        {
            entries.push_back(nlohmann::json{{"label", entry.label}, {"bytes", entry.bytes}});
        }

        BufferWriter response;
        WriteHistory(response, static_cast<uint32_t>(_history.Cursor()), entries);
        SendResponse(clientSocket, response.Release());
    }

    std::filesystem::path EditorServer::GetAutosaveFile() const
    {
        // A play host has no autosave: the files under .n2/autosave belong to the host that edits (the scene it plays
        // has no file of its own, so its autosave path would be the untitled scene's, which that host may have written)
        if (!_project || _playMode)
        {
            return {};
        }
        // A scene with a file is autosaved at the same path under .n2/autosave/ (the path was checked to be inside
        // assets/ when the scene was opened); one without, at a fixed name
        std::filesystem::path relative = ".untitled.scene";
        if (const std::string scenePath = OpenScenePath(); !scenePath.empty())
        {
            const std::filesystem::path candidate = FromUtf8(IO::ResourcePath(scenePath).GetPath()).lexically_normal();
            if (!candidate.empty() && candidate.is_relative() && !candidate.has_root_name() &&
                !candidate.has_root_directory() && *candidate.begin() != "..")
            {
                relative = candidate;
            }
        }
        return _project->root / ".n2" / "autosave" / relative;
    }

    void EditorServer::RemoveAutosaveFile(const std::filesystem::path &file)
    {
        if (file.empty())
        {
            return;
        }
        std::error_code error;
        std::filesystem::remove(file, error);
    }

    void EditorServer::ResetAutosaveState()
    {
        _autosavePending = false;
        _lastAutosave.reset();
        _autosaveWarned = false;
        _protectedAutosaveWarned = false;
        // An autosave from before is what a client may want to offer: nothing overwrites it until it decides
        std::error_code error;
        const std::filesystem::path file = GetAutosaveFile();
        _autosaveProtected = !file.empty() && std::filesystem::is_regular_file(file, error);
    }

    void EditorServer::NoteEditStepEnded()
    {
        // Written when the command is over (ExecuteCommand), so it sees the scene as the command left it
        _autosavePending = true;
    }

    void EditorServer::PrepareForShutdown()
    {
        DiscardPrefabStage("the host is shutting down");
        CloseEditGroups();
        DiscardWrittenAutosave();
    }

    void EditorServer::DiscardWrittenAutosave()
    {
        _autosavePending = false;
        if (_playMode)
        {
            return; // nothing a play host wrote, and nothing of the edit host's to remove
        }
        // No scene of this host's yet: whatever autosave is there belongs to an earlier session, not to this host
        const Scene *loaded = SceneManager::GetCurScene();
        if (!_autosaveProtected && loaded != nullptr && loaded == _openScene)
        {
            RemoveAutosaveFile(GetAutosaveFile());
        }
    }

    void EditorServer::FlushAutosave(const bool force)
    {
        // Nothing is written while an editor extension's call is in progress: its group is not a step yet, and the call
        // ends with the one flush ExecuteCommand makes
        if (!_autosavePending || _playMode || _invocation != nullptr)
        {
            return;
        }
        // A prefab stage is not the scene: the scene's autosave waits, parked with it, and the stage has none (v1)
        if (_stage != nullptr)
        {
            return;
        }
        const Scene *scene = SceneManager::GetCurScene();
        if (!_project || scene == nullptr)
        {
            _autosavePending = false;
            return;
        }
        if (_autosaveProtected)
        {
            _autosavePending = false;
            if (!_protectedAutosaveWarned)
            {
                _protectedAutosaveWarned = true;
                ServerLog::Warn("An autosave from an earlier session is kept, and none is written over it, until it is "
                             "restored or discarded (RestoreAutosave, DiscardAutosave) or the scene is saved");
            }
            return;
        }
        const std::filesystem::path file = GetAutosaveFile();
        if (_sceneRevision == _savedRevision)
        {
            // Nothing unsaved (undone back to the saved state): what the file holds is out of date
            _autosavePending = false;
            RemoveAutosaveFile(file);
            return;
        }
        const auto now = _autosaveClock ? _autosaveClock() : std::chrono::steady_clock::now();
        if (!force && _lastAutosave.has_value() && now - *_lastAutosave < _autosaveInterval)
        {
            return; // still due: the host's loop flushes it once the interval has passed
        }

        _autosavePending = false;
        _lastAutosave = now;
        std::error_code error;
        std::filesystem::create_directories(file.parent_path(), error);
        nlohmann::json autosaved = scene->Serialize();
        CollapseForFile(autosaved, "Autosave");
        const auto written = IO::WriteTextFileAtomically(file, SceneFileText(autosaved));
        if (!written && !_autosaveWarned)
        {
            // Once: a folder that can't be written would otherwise log after every edit
            _autosaveWarned = true;
            ServerLog::Warn("Couldn't write the autosave: " + written.error());
        }
        else if (written)
        {
            _autosaveWarned = false;
        }
    }

    void EditorServer::HandleGetAutosave(int clientSocket)
    {
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        if (SceneManager::GetCurScene() == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }

        nlohmann::json info{{"exists", false}};
        const std::filesystem::path file = GetAutosaveFile();
        std::error_code error;
        if (std::filesystem::is_regular_file(file, error))
        {
            info["exists"] = true;
            info["path"] = ClientPath(file); // .n2/autosave/<scene>.scene below the project, for a remote client
            const auto size = std::filesystem::file_size(file, error);
            info["size"] = error ? 0 : static_cast<uint64_t>(size);
            const auto modified = std::filesystem::last_write_time(file, error);
            if (!error)
            {
                const auto sinceEpoch = std::chrono::clock_cast<std::chrono::system_clock>(modified).time_since_epoch();
                info["modified"] = std::chrono::duration_cast<std::chrono::milliseconds>(sinceEpoch).count();
            }
            else
            {
                info["modified"] = 0;
            }
        }

        BufferWriter response;
        WriteAutosave(response, info);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleRestoreAutosave(int clientSocket)
    {
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        const std::filesystem::path file = GetAutosaveFile();
        std::error_code error;
        if (!std::filesystem::is_regular_file(file, error))
        {
            SendError(clientSocket, "There is no autosave of the open scene");
            return;
        }
        auto text = ReadTextFile(file);
        if (!text)
        {
            SendError(clientSocket, "Couldn't read the autosave: " + text.error());
            return;
        }

        // The nesting first: an autosave is a file, which is as untrusted as any other
        if (JsonLimits::SceneJsonTooDeep(*text))
        {
            SendError(clientSocket, "The autosave can't be used: " + JsonLimits::SceneJsonTooDeepMessage());
            return;
        }

        // One scene's autosave is not another's (every scene without a file shares a name for it)
        const nlohmann::json autosaved = nlohmann::json::parse(*text, nullptr, false);
        if (autosaved.is_object() && autosaved.contains("name") && autosaved.at("name").is_string() &&
            autosaved.at("name").get<std::string>() != scene->sceneName)
        {
            SendError(clientSocket, std::format("The autosave is of a scene named '{}', not '{}'",
                                                SanitizeForLog(autosaved.at("name").get<std::string>()),
                                                SanitizeForLog(scene->sceneName)));
            return;
        }

        // The scene as it is now, for undoing; the restore builds the autosave first, so one that isn't a valid scene
        // is an Error and changes nothing
        auto before = std::make_shared<const std::string>(SnapshotScene(*scene));
        const EditOutcome restored = RestoreSceneSnapshot(*text);
        if (!restored)
        {
            SendError(clientSocket, "The autosave can't be used: " + restored.error());
            return;
        }
        auto after = std::make_shared<const std::string>(std::move(*text));

        EditOp op;
        op.undo = [this, before]() -> EditOutcome { return RestoreSceneSnapshot(*before); };
        op.redo = [this, after]() -> EditOutcome { return RestoreSceneSnapshot(*after); };
        op.undoBytes = before->size();
        op.redoBytes = after->size();

        // The restored scene differs from the file: unsaved changes, every id new
        _autosaveProtected = false;
        MarkSceneChanged({}, true);
        RecordEdit("Restore autosave", std::move(op));
        SendSceneInfo(clientSocket, GetOpenSceneInfo());
    }

    void EditorServer::HandleDiscardAutosave(int clientSocket)
    {
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        if (SceneManager::GetCurScene() == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        RemoveAutosaveFile(GetAutosaveFile());
        _autosaveProtected = false;

        BufferWriter response;
        WriteOk(response);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleFlushAutosave(int clientSocket)
    {
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        if (SceneManager::GetCurScene() == nullptr)
        {
            SendError(clientSocket, "No scene loaded");
            return;
        }
        if (_sceneRevision == _savedRevision)
        {
            // An autosave that is there now is an earlier session's, and not what was asked about
            BufferWriter response;
            WriteAutosave(response, {{"exists", false}});
            SendResponse(clientSocket, response.Release());
            return;
        }
        if (_autosaveProtected)
        {
            SendError(clientSocket, "The unsaved changes can't be autosaved: an autosave from an earlier session is kept until "
                                    "it is restored or discarded, or the scene is saved");
            return;
        }
        // Also when the file was written before: it may have been deleted since
        _autosavePending = true;
        FlushAutosave(true);
        if (_autosaveWarned)
        {
            SendError(clientSocket, "The autosave couldn't be written (the host's log says why)");
            return;
        }
        HandleGetAutosave(clientSocket);
    }

    // ==================== Project and scene files ====================

    void EditorServer::SetProject(std::filesystem::path root, IO::ProjectFile project)
    {
        // What a non-admin reader sees as res:// is the project's assets folder (the project folder itself is user://,
        // and anything else under it reads as a hidden host path). HostRoots names the same folder res:// for an error
        // frame to a remote client (ClientText::Redact).
        const std::filesystem::path assets = root / "assets";
        _events.SetHostRoots({assets.string(), assets.generic_string()});
        // build.targets is checked when the editor writes it (SetBuildTargets), not when a project opens: a hand-edited
        // mistake there must not keep the project from opening, so it is reported instead
        if (auto targets = IO::BuildTargets::Validate(IO::BuildTargets::Of(project)); !targets)
        {
            ServerLog::Warn("project.n2proj: " + targets.error() + " (SetBuildTargets refuses to save until it is fixed)");
        }
        _project = ProjectState{std::move(root), std::move(project)};
    }

    std::expected<ResolvedScenePath, std::string> EditorServer::ResolveScenePath(const std::filesystem::path &assetsRoot,
                                                                                const std::string &path)
    {
        const std::string shown = SanitizeForLog(path);
        if (!IO::ProjectFile::IsScenePath(path))
        {
            return std::unexpected(std::format("Not a scene path: '{}' (expected res://<folder>/<name>.scene)", shown));
        }
        const IO::ResourcePath resourcePath(path);
        const std::filesystem::path relative = FromUtf8(resourcePath.GetPath());
        if (relative.is_absolute() || relative.has_root_name() || relative.has_root_directory())
        {
            return std::unexpected(std::format("Not a scene path inside the project: '{}'", shown));
        }

        // Lexically inside the assets folder, then also with symlinks resolved for the part that exists (as
        // ResolveSceneFile does), so a link inside assets/ can't lead a write elsewhere
        std::error_code error;
        const std::filesystem::path root = std::filesystem::weakly_canonical(assetsRoot, error);
        if (error)
        {
            return std::unexpected("The project's assets folder can't be resolved");
        }
        const std::filesystem::path file = (root / relative).lexically_normal();
        const std::filesystem::path parent = std::filesystem::weakly_canonical(file.parent_path(), error);
        if (error)
        {
            return std::unexpected(std::format("Can't resolve the folder of '{}'", shown));
        }
        const std::filesystem::path lexical = file.lexically_relative(root);
        const std::filesystem::path resolved = parent.lexically_relative(root);
        const auto outside = [](const std::filesystem::path &fromRoot)
        {
            return fromRoot.empty() || *fromRoot.begin() == "..";
        };
        if (outside(lexical) || (resolved != "." && outside(resolved)))
        {
            return std::unexpected(std::format("Not a scene path inside the project's assets folder: '{}'", shown));
        }

        // An existing file is resolved itself too: a symlinked file can't lead a read or write out of the folder, and
        // the path takes the spelling the file system has. That spelling, relative to the folder, is the scene's
        // res:// path, so "res://Scenes/main.scene" on a case-insensitive file system is the same scene (the same
        // UUID, the same .meta) as "res://scenes/Main.scene".
        std::filesystem::path target = parent / file.filename();
        if (std::error_code existsError; std::filesystem::exists(target, existsError))
        {
            target = std::filesystem::weakly_canonical(target, error);
            if (error)
            {
                return std::unexpected(std::format("Can't resolve '{}'", shown));
            }
        }
        const std::filesystem::path fromRoot = target.lexically_relative(root);
        if (outside(fromRoot))
        {
            return std::unexpected(std::format("Not a scene path inside the project's assets folder: '{}'", shown));
        }
        IO::ResourcePath canonicalPath(IO::PathType::Resource, IO::PathToUtf8(fromRoot));
        if (!IO::ProjectFile::IsScenePath(canonicalPath.ToString()))
        {
            // A link to a file that isn't a .scene
            return std::unexpected(std::format("Not a scene file: '{}'", shown));
        }
        return ResolvedScenePath{std::move(canonicalPath), std::move(target)};
    }

    std::string EditorServer::OpenScenePath() const
    {
        const Scene *loaded = SceneManager::GetCurScene();
        return loaded != nullptr && loaded == _openScene ? _openScenePath : std::string{};
    }

    void EditorServer::PushSceneChanged(std::vector<std::string> entityIds, const bool full)
    {
        nlohmann::json event{{"revision", _sceneRevision},
                             {"savedRevision", _savedRevision},
                             {"path", OpenScenePath()}};
        if (full)
        {
            // Every id a client holds is invalid, so which ones changed doesn't matter
            event["full"] = true;
        }
        else if (!entityIds.empty() && entityIds.size() <= MaxEventEntityIds)
        {
            event["entityIds"] = std::move(entityIds);
        }
        _events.Push("sceneChanged", std::move(event));
    }

    void EditorServer::MarkSceneChanged(std::vector<std::string> entityIds, const bool full)
    {
        ++_sceneRevision;
        NoteSceneChanged();
        PushSceneChanged(std::move(entityIds), full);
    }

    void EditorServer::SendError(int clientSocket, const std::string &message)
    {
        BufferWriter response;
        WriteError(response, message);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::LoadOpenedScene(std::unique_ptr<Scene> scene, std::string path)
    {
        // The scene that was open is left: what it hadn't saved is dropped, and so is its autosave
        DiscardWrittenAutosave();

        // This very object becomes the loaded scene (edit mode: built, never attached)
        Scene *const opened = scene.get();
        opened->SetEditMode(true);
        SceneManager::AddScene(std::move(scene), true);
        SceneManager::ProcessAnyPendingSceneChange();
        if (SceneManager::GetCurScene() != opened)
        {
            throw std::runtime_error("the scene couldn't be loaded");
        }
        _openScene = opened;
        _openScenePath = std::move(path);
        ++_sceneRevision;
        NoteSceneChanged();
        _savedRevision = _sceneRevision;
        // Another scene: nothing done to the last can be undone, and the empty history is the saved state
        _history.Clear();
        _history.MarkSaved();
        _animationPreview.reset();
        ResetAutosaveState();
        // Another scene: every id a client holds is invalid
        PushSceneChanged({}, true);
        PushHistoryChanged();
    }

    std::expected<OpenSceneInfo, std::string> EditorServer::GetOpenSceneInfo() const
    {
        const Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            return std::unexpected("No scene loaded");
        }
        return OpenSceneInfo{
            .path = OpenScenePath(),
            .name = scene->sceneName,
            .uuid = scene->GetUUID().ToString(),
            .revision = _sceneRevision,
            .savedRevision = _savedRevision,
        };
    }

    std::expected<OpenSceneInfo, std::string> EditorServer::OpenSceneFile(const std::string &path)
    {
        if (!_project)
        {
            return std::unexpected("No project: scene files need a host started with --project");
        }
        auto resolved = ResolveScenePath(_project->root / "assets", path);
        if (!resolved)
        {
            return std::unexpected(resolved.error());
        }
        const std::string resourcePath = resolved->resourcePath.ToString();

        std::error_code error;
        if (!std::filesystem::is_regular_file(resolved->file, error))
        {
            return std::unexpected("Scene file not found: " + SanitizeForLog(resourcePath));
        }
        auto text = ReadTextFile(resolved->file);
        if (!text)
        {
            return std::unexpected("Couldn't read " + SanitizeForLog(resourcePath) + ": " + text.error());
        }
        if (JsonLimits::SceneJsonTooDeep(*text))
        {
            return std::unexpected(SanitizeForLog(resourcePath) + ": " + JsonLimits::SceneJsonTooDeepMessage());
        }
        const nlohmann::json sceneJson = nlohmann::json::parse(*text, nullptr, false);
        if (sceneJson.is_discarded())
        {
            return std::unexpected("Not valid JSON: " + SanitizeForLog(resourcePath));
        }
        std::unique_ptr<Scene> scene = Scene::FromJSON(sceneJson, true);
        if (scene == nullptr)
        {
            return std::unexpected("Not a valid scene (see the log): " + SanitizeForLog(resourcePath));
        }

        // The file's asset UUID, the one its .meta stores (kept when the file moves): a scene's UUID is its file's. A
        // file added since the last scan is indexed now.
        auto &loader = IO::ResourceLoader::Instance();
        if (!loader.Exists(resolved->resourcePath))
        {
            (void)loader.Reload(resolved->resourcePath);
        }
        scene->SetUUID(loader.GetOrMintUUID(resolved->resourcePath));
        scene->SetResourcePath(resolved->resourcePath);

        LoadOpenedScene(std::move(scene), resourcePath);
        ServerLog::PublicInfo("Opened scene " + resourcePath);
        if (_extensions != nullptr)
        {
            // OnSceneOpened (E-X6): after the scene is loaded and the host's state is whole, never inside the load
            (void)RunExtensionHook("OnSceneOpened", nlohmann::json{{"scene", resourcePath}});
        }
        return GetOpenSceneInfo();
    }

    std::expected<OpenSceneInfo, std::string> EditorServer::NewSceneFile(const std::string &path, const std::string &name)
    {
        std::optional<ResolvedScenePath> resolved;
        if (!path.empty())
        {
            if (!_project)
            {
                return std::unexpected("No project: scene files need a host started with --project");
            }
            auto checked = ResolveScenePath(_project->root / "assets", path);
            if (!checked)
            {
                return std::unexpected(checked.error());
            }
            std::error_code error;
            if (std::filesystem::exists(checked->file, error))
            {
                return std::unexpected("A file already exists at " + SanitizeForLog(checked->resourcePath.ToString()) +
                                       " (open it with OpenScene)");
            }
            resolved = std::move(*checked);
        }

        std::string sceneName = name;
        if (sceneName.empty())
        {
            sceneName = resolved ? resolved->resourcePath.GetStem() : std::string("Untitled");
        }
        std::unique_ptr<Scene> scene = Scene::Create(sceneName);

        std::string resourcePath;
        if (resolved)
        {
            // Written before the switch: a file that can't be written leaves the loaded scene as it is
            std::error_code error;
            std::filesystem::create_directories(resolved->file.parent_path(), error);
            nlohmann::json created = scene->Serialize();
            CollapseForFile(created, "Save scene");
            if (auto written = IO::WriteTextFileAtomically(resolved->file, SceneFileText(created)); !written)
            {
                return std::unexpected(ClientText::Failure("Couldn't write " + SanitizeForLog(resolved->resourcePath.ToString()),
                                                           "the file could not be written", written.error()));
            }
            resourcePath = resolved->resourcePath.ToString();
            (void)IO::ResourceLoader::Instance().Reload(resolved->resourcePath);
            scene->SetUUID(IO::ResourceLoader::Instance().GetOrMintUUID(resolved->resourcePath));
            scene->SetResourcePath(resolved->resourcePath);
        }

        LoadOpenedScene(std::move(scene), resourcePath);
        ServerLog::Info(resourcePath.empty() ? "New scene " + SanitizeForLog(sceneName) + " (not saved to a file yet)"
                                          : "New scene " + SanitizeForLog(sceneName) + " at " + resourcePath);
        if (_extensions != nullptr)
        {
            // OnSceneOpened (E-X6) for a new scene too: its path is empty when it has no file yet
            (void)RunExtensionHook("OnSceneOpened", nlohmann::json{{"scene", resourcePath}});
        }
        return GetOpenSceneInfo();
    }

    std::expected<OpenSceneInfo, std::string> EditorServer::SaveSceneFile(const std::string &path)
    {
        Scene *scene = SceneManager::GetCurScene();
        if (scene == nullptr)
        {
            return std::unexpected("No scene loaded");
        }
        if (!_project)
        {
            return std::unexpected("No project: scene files need a host started with --project");
        }
        const std::string target = path.empty() ? OpenScenePath() : path;
        if (target.empty())
        {
            return std::unexpected("The open scene has no file yet: pass the path to save it to "
                                   "(res://<folder>/<name>.scene)");
        }
        auto resolved = ResolveScenePath(_project->root / "assets", target);
        if (!resolved)
        {
            return std::unexpected(resolved.error());
        }

        nlohmann::json sceneJson = scene->Serialize();
        CollapseForFile(sceneJson, "Save scene");
        // The autosave of the scene as it was named before this save, which may be another file
        const std::filesystem::path previousAutosave = GetAutosaveFile();
        std::error_code error;
        std::filesystem::create_directories(resolved->file.parent_path(), error);
        if (auto written = IO::WriteTextFileAtomically(resolved->file, SceneFileText(sceneJson)); !written)
        {
            return std::unexpected(ClientText::Failure("Couldn't write " + SanitizeForLog(resolved->resourcePath.ToString()),
                                                       "the file could not be written", written.error()));
        }
        // As SaveScene does: the stored snapshot is what loading this scene by name rebuilds
        SceneManager::UpdateScene(SceneManager::GetCurSceneIndex(), sceneJson);

        // The file is indexed (or its .meta brought up to date), and a cached copy of the old file dropped
        (void)IO::ResourceLoader::Instance().Reload(resolved->resourcePath);
        const std::string resourcePath = resolved->resourcePath.ToString();
        if (resourcePath != OpenScenePath())
        {
            // Saved as another file: that is the scene's file now, and its UUID the scene's
            scene->SetUUID(IO::ResourceLoader::Instance().GetOrMintUUID(resolved->resourcePath));
            scene->SetResourcePath(resolved->resourcePath);
            _openScene = scene;
            _openScenePath = resourcePath;
        }
        _savedRevision = _sceneRevision;
        // The history is kept (as in Unity): undoing back to this state is no unsaved change
        _history.MarkSaved();
        // The scene is on disk: an autosave is out of date, and one found at open is no longer a reason to wait
        RemoveAutosaveFile(previousAutosave);
        RemoveAutosaveFile(GetAutosaveFile());
        _autosavePending = false;
        _autosaveProtected = false;
        PushSceneChanged();
        ServerLog::PublicInfo("Saved scene " + resourcePath);
        if (_extensions != nullptr)
        {
            // OnSceneSaved (E-X6): the file is written and the history marked saved; the hook reads and cannot fail the save
            (void)RunExtensionHook("OnSceneSaved", nlohmann::json{{"scene", resourcePath}});
        }
        return GetOpenSceneInfo();
    }

    std::expected<void, std::string> EditorServer::SaveProject(IO::ProjectFile changed)
    {
        if (auto saved = changed.Save(_project->root); !saved)
        {
            return std::unexpected(ClientText::Failure("Couldn't save " + std::string(IO::ProjectFile::FileName),
                                                       "the file could not be written", saved.error()));
        }
        _project->file = std::move(changed);
        _events.Push("projectChanged", nlohmann::json::object());
        return {};
    }

    void EditorServer::SendSceneInfo(int clientSocket, const std::expected<OpenSceneInfo, std::string> &info)
    {
        BufferWriter response;
        if (info)
        {
            WriteSceneInfo(response, info->path, info->name, info->uuid, info->revision, info->savedRevision);
        }
        else
        {
            WriteError(response, info.error());
        }
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::SendProjectInfo(int clientSocket)
    {
        BufferWriter response;
        // The project's folders are the host's: a local client (the launcher, the single user) gets them, a remote one
        // gets empty strings (audit F10; the shape of the response is the same)
        const bool local = IsLocalClient();
        WriteProjectInfo(response, local ? Utf8(_project->root) : std::string{},
                         local ? Utf8(IO::ResourceLoader::Instance().GetUserDataRoot()) : std::string{},
                         _project->file.ToJson());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetPlugins(int clientSocket)
    {
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        // A server no host gave a report: a closed gate, so this lists the project's plugins and loads nothing
        const HostPlugins closed =
            _plugins ? HostPlugins{} : LoadHostPlugins(_project->file, _project->root, {.readOnly = _readOnly});
        BufferWriter response;
        WritePlugins(response, HostPluginsInfo(_plugins ? *_plugins : closed, IsLocalClient()));
        SendResponse(clientSocket, response.Release());
    }

    nlohmann::json EditorServer::BuildGateInfo(HostBuildGate &gate, const bool needsTooling) const
    {
        gate = DecideHostBuildGate({.allowBuilds = _buildAllowed,
                                    .readOnly = _readOnly,
                                    .hasProject = _project.has_value(),
                                    .toolingFound = !needsTooling || _buildTooling.Available()});
        nlohmann::json info{{"allowed", _buildAllowed},
                            {"gate", std::string(HostBuildGateName(gate))},
                            {"reason", std::string(HostBuildGateReason(gate))},
                            {"ok", false}};
        if (gate == HostBuildGate::NoTooling)
        {
            info["detail"] = _buildTooling.unavailable;
        }
        if (!_buildOwner.empty())
        {
            info["owner"] = _buildOwner;
        }
        return info;
    }

    void EditorServer::EnsureBuildRunner()
    {
        if (!_build)
        {
            _build = std::make_unique<HostBuildRunner>(HostBuildRunner::Config{.program = _buildTooling.node,
                                                                              .prefix = {_buildTooling.script.string()},
                                                                              .projectRoot = _project->root,
                                                                              .allowPlugins = _buildAllowPlugins});
        }
    }

    void EditorServer::HandleBuildArtifact(const int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const BuildArtifactCmd cmd = BuildArtifactCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        HostBuildGate gate = HostBuildGate::Open;
        nlohmann::json info = BuildGateInfo(gate);
        std::vector<uint8_t> data;
        if (gate == HostBuildGate::Open)
        {
            EnsureBuildRunner();
            BuildArtifactChunk chunk;
            const std::string error = _build->ReadArtifact(cmd.buildId, cmd.offset, cmd.maxBytes, chunk);
            info["ok"] = error.empty();
            if (!error.empty())
            {
                info["error"] = error;
            }
            else
            {
                info["name"] = chunk.name;
                info["size"] = chunk.size;
                info["buildId"] = chunk.buildId;
                info["offset"] = cmd.offset;
                data = std::move(chunk.data);
            }
        }
        BufferWriter response;
        WriteBuildArtifact(response, info, data);
        SendResponse(clientSocket, response.Release());
    }

    bool EditorServer::IsBuildCommand(const uint8_t commandType)
    {
        switch (static_cast<CommandType>(commandType))
        {
        case CommandType::BuildList:
        case CommandType::BuildDoctor:
        case CommandType::BuildStart:
        case CommandType::BuildCancel:
        case CommandType::GetBuildState:
        case CommandType::BuildArtifact:
        case CommandType::BuildFiles:
        case CommandType::BuildDelete:
        case CommandType::PluginStoreStart:
        case CommandType::GetPluginStore:
        case CommandType::PortOpen:
        case CommandType::PortData:
        case CommandType::PortClose:
        case CommandType::RemotePlayStart:
        case CommandType::RemotePlayStop:
        case CommandType::GetRemotePlay:
            return true;
        default:
            return false;
        }
    }

    void EditorServer::HandleRemotePlay(const int clientSocket, const uint8_t commandType,
                                        const std::vector<uint8_t> &payload)
    {
        const auto command = static_cast<CommandType>(commandType);
        BufferReader reader(payload);
        RemotePlayStartCmd start{};
        if (command == CommandType::RemotePlayStart)
        {
            start = RemotePlayStartCmd::Deserialize(reader);
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        HostBuildGate gate = HostBuildGate::Open;
        // The gate of the builds, without their tools: playing needs no n2build
        nlohmann::json info = BuildGateInfo(gate, false);
        std::string error;
        if (gate != HostBuildGate::Open)
        {
            error = info.at("reason").get<std::string>();
        }
        else if (_remotePlayProgram.empty() || !IsPlayStreamAvailable())
        {
            error = "This host can't stream: it needs a Linux build with N2ENGINE_REMOTE_PLAY";
        }
        else
        {
            if (!_remotePlay)
            {
                _remotePlay = std::make_unique<HostRemotePlay>(HostRemotePlay::Config{.program = _remotePlayProgram,
                                                                                      .projectRoot = _project->root,
                                                                                      .allowPlugins = _buildAllowPlugins});
            }
            if (command == CommandType::RemotePlayStart && _pluginStore && _pluginStore->Changing())
            {
                error = "The project's native plugins are being changed: play when that is done";
            }
            else if (command == CommandType::RemotePlayStart)
            {
                RemotePlaySettings settings;
                if (!start.codec.empty())
                {
                    settings.codec = start.codec;
                }
                settings.width = start.width != 0 ? start.width : settings.width;
                settings.height = start.height != 0 ? start.height : settings.height;
                settings.fps = start.fps != 0 ? start.fps : settings.fps;
                settings.bitrateKbps = start.bitrateKbps != 0 ? start.bitrateKbps : settings.bitrateKbps;
                error = CheckRemotePlaySettings(settings);
                if (error.empty())
                {
                    if (const auto written = WritePlaySnapshot(start.scenePath); !written)
                    {
                        error = written.error();
                    }
                    else
                    {
                        // OnBeforePlay (E-X6), as WritePlaySnapshot's command runs it: it warns, never blocks
                        if (_extensions != nullptr)
                        {
                            const std::string scene = start.scenePath.empty() ? OpenScenePath() : start.scenePath;
                            (void)RunExtensionHook("OnBeforePlay", nlohmann::json{{"scene", SanitizeForLog(scene, 300)}});
                        }
                        error = _remotePlay->Start(settings, *written);
                        if (error.empty())
                        {
                            const std::string user = CurrentIdentity().user;
                            ServerLog::Info(std::format("Remote play started by {} ({} {}x{} at {} fps)",
                                                        user.empty() ? "the client" : SanitizeForLog(user, 80),
                                                        settings.codec, settings.width, settings.height, settings.fps));
                        }
                    }
                }
            }
            else if (command == CommandType::RemotePlayStop)
            {
                _remotePlay->Stop();
            }
        }

        // The play's state, then this command's own answer: its error wins over the state's
        if (_remotePlay)
        {
            info.update(_remotePlay->State());
        }
        else
        {
            info["status"] = "idle";
        }
        info["ok"] = error.empty();
        if (!error.empty())
        {
            info["error"] = error;
        }
        BufferWriter response;
        WriteRemotePlay(response, info);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandlePort(const int clientSocket, const uint8_t commandType, const std::vector<uint8_t> &payload)
    {
        const auto command = static_cast<CommandType>(commandType);
        BufferReader reader(payload);
        PortOpenCmd open{};
        PortDataCmd data{};
        PortCloseCmd close{};
        if (command == CommandType::PortOpen)
        {
            open = PortOpenCmd::Deserialize(reader);
        }
        else if (command == CommandType::PortData)
        {
            data = PortDataCmd::Deserialize(reader);
        }
        else if (command == CommandType::PortClose)
        {
            close = PortCloseCmd::Deserialize(reader);
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        HostBuildGate gate = HostBuildGate::Open;
        const uint16_t streamed = _remotePlay ? _remotePlay->StreamPort() : uint16_t{0};
        // A remote play's stream needs no build tools
        nlohmann::json info = BuildGateInfo(gate, streamed == 0 && open.target != "play");
        std::vector<uint8_t> bytes;
        if (gate == HostBuildGate::Open)
        {
            EnsureBuildRunner();
            if (!_ports)
            {
                _ports = std::make_unique<HostPortForwarder>();
            }
            // A stream reaches only the port the running build serves on, or the remote play's: when one stops, or moves,
            // its streams go with it
            const uint16_t served = _build->ServedPort();
            _ports->Follow(served, streamed);
            switch (command)
            {
            case CommandType::PortOpen:
            {
                uint32_t stream = 0;
                std::string error;
                if (open.target == "play")
                {
                    error = streamed == 0 ? std::string("No remote play is running") : _ports->Open(streamed, stream);
                }
                else if (open.target.empty() || open.target == "build")
                {
                    error = served == 0 ? std::string("No game is being served: Build and Run the web target first")
                                        : _ports->Open(served, stream);
                }
                else
                {
                    error = "Unknown target: expected build or play";
                }
                info["ok"] = error.empty();
                if (!error.empty())
                {
                    info["error"] = error;
                }
                else
                {
                    info["stream"] = stream;
                }
                break;
            }
            case CommandType::PortData:
            {
                // Stream 0 moves nothing: it asks which streams are ready
                if (data.stream == 0)
                {
                    info["ok"] = true;
                    break;
                }
                PortExchange exchange;
                const std::string error = _ports->Exchange(data.stream, data.data, data.maxBytes, exchange);
                info["ok"] = error.empty();
                info["stream"] = data.stream;
                if (!error.empty())
                {
                    info["error"] = error;
                    break;
                }
                info["accepted"] = exchange.accepted;
                info["window"] = exchange.window;
                info["closed"] = exchange.closed;
                if (!exchange.error.empty())
                {
                    info["error"] = exchange.error;
                }
                bytes = std::move(exchange.data);
                break;
            }
            default:
                _ports->Close(close.stream);
                info["ok"] = true;
                info["stream"] = close.stream;
                break;
            }
            info["ready"] = _ports->Ready();
            info["streams"] = _ports->Count();
        }
        else
        {
            // Closed like the builds: ok is always there, and says no
            info["ok"] = false;
            info["error"] = info.at("reason");
        }

        BufferWriter response;
        WritePort(response, info, bytes);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleBuild(const int clientSocket, const uint8_t commandType, const std::vector<uint8_t> &payload)
    {
        const auto command = static_cast<CommandType>(commandType);
        BufferReader reader(payload);
        BuildDoctorCmd doctor;
        BuildStartCmd start;
        GetBuildStateCmd state{0};
        BuildDeleteCmd removal;
        switch (command)
        {
        case CommandType::BuildDelete:
            removal = BuildDeleteCmd::Deserialize(reader);
            break;
        case CommandType::BuildDoctor:
            doctor = BuildDoctorCmd::Deserialize(reader);
            break;
        case CommandType::BuildStart:
            start = BuildStartCmd::Deserialize(reader);
            break;
        case CommandType::GetBuildState:
            state = GetBuildStateCmd::Deserialize(reader);
            break;
        default:
            break;
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        HostBuildGate gate = HostBuildGate::Open;
        nlohmann::json info = BuildGateInfo(gate);

        if (gate == HostBuildGate::Open)
        {
            EnsureBuildRunner();
            // The answer to a start or a cancel is the state, without the log: the client reads that with GetBuildState
            constexpr uint32_t NoLines = std::numeric_limits<uint32_t>::max();
            switch (command)
            {
            case CommandType::BuildList:
            case CommandType::BuildDoctor:
            {
                const BuildQueryResult result = command == CommandType::BuildList ? _build->List() : _build->Doctor(doctor.target);
                info["ok"] = result.ok;
                if (!result.ok)
                {
                    info["error"] = result.error;
                }
                info["events"] = result.events;
                break;
            }
            case CommandType::BuildStart:
            {
                const std::string error = _pluginStore && _pluginStore->Changing()
                                              ? "The project's native plugins are being changed: build when that is done"
                                              : _build->Start({start.target, start.config, start.archive, start.serve});
                info["ok"] = error.empty();
                if (!error.empty())
                {
                    info["error"] = error;
                }
                else
                {
                    ServerLog::Info(std::format("build started: target={} config={} archive={} serve={}", SanitizeForLog(start.target),
                                                start.config.empty() ? "default" : SanitizeForLog(start.config),
                                                start.archive.empty() ? "none" : start.archive, start.serve));
                }
                info["state"] = _build->State(NoLines);
                break;
            }
            case CommandType::BuildCancel:
                _build->Cancel();
                info["ok"] = true;
                info["state"] = _build->State(NoLines);
                break;
            case CommandType::BuildFiles:
            case CommandType::BuildDelete:
            {
                bool carriedOut = true;
                std::string error;
                if (command == CommandType::BuildDelete)
                {
                    std::vector<std::string> ids;
                    constexpr std::size_t MaxIdBytes = 512;
                    if (!removal.ids.is_array() || removal.ids.size() > HostBuildRunner::MaxDeleteIds)
                    {
                        error = "ids must be an array of at most 200 strings";
                    }
                    for (const auto &id : removal.ids)
                    {
                        if (!error.empty())
                        {
                            break;
                        }
                        if (!id.is_string() || id.get_ref<const std::string &>().size() > MaxIdBytes)
                        {
                            error = "ids must be an array of at most 200 strings";
                            break;
                        }
                        ids.push_back(id.get<std::string>());
                    }
                    if (error.empty())
                    {
                        std::vector<std::string> deleted;
                        std::vector<std::pair<std::string, std::string>> failed;
                        error = _build->DeleteFiles(ids, deleted, failed);
                        info["deleted"] = deleted;
                        nlohmann::json failures = nlohmann::json::array();
                        for (const auto &[id, why] : failed)
                        {
                            failures.push_back({{"id", id}, {"error", why}});
                        }
                        info["failed"] = failures;
                        ServerLog::Info(std::format("build files deleted: {} of {} requested", deleted.size(), ids.size()));
                    }
                    carriedOut = error.empty();
                }
                std::vector<BuildFileEntry> listed;
                if (carriedOut || command == CommandType::BuildFiles)
                {
                    if (std::string listError = _build->ListFiles(listed); !listError.empty())
                    {
                        error = listError;
                        carriedOut = false;
                    }
                }
                nlohmann::json files = nlohmann::json::array();
                uint64_t totalBytes = 0;
                for (const BuildFileEntry &file : listed)
                {
                    totalBytes += file.size;
                    files.push_back({{"id", file.id},
                                     {"name", file.name},
                                     {"group", file.group},
                                     {"kind", file.kind},
                                     {"size", file.size},
                                     {"modifiedMs", file.modifiedMs},
                                     {"current", file.current}});
                }
                info["ok"] = carriedOut;
                if (!error.empty())
                {
                    info["error"] = error;
                }
                if (carriedOut)
                {
                    info["files"] = files;
                    info["totalBytes"] = totalBytes;
                }
                break;
            }
            default:
                info["ok"] = true;
                info["state"] = _build->State(state.afterSeq);
                break;
            }
        }

        BufferWriter response;
        WriteBuild(response, info);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandlePluginStore(const int clientSocket, const uint8_t commandType, const std::vector<uint8_t> &payload)
    {
        PluginStoreStartCmd start;
        const bool starts = static_cast<CommandType>(commandType) == CommandType::PluginStoreStart;
        if (starts)
        {
            BufferReader reader(payload);
            start = PluginStoreStartCmd::Deserialize(reader);
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        const HostBuildGate gate = DecideHostBuildGate({.allowBuilds = _pluginChangesAllowed,
                                                        .readOnly = _readOnly,
                                                        .hasProject = true,
                                                        .toolingFound = _pluginTooling.Available()});
        // loads and builds: whether this host would run a plugin that was added, and build it (each has its own flag)
        nlohmann::json info{{"allowed", _pluginChangesAllowed},
                            {"gate", std::string(HostBuildGateName(gate))},
                            {"reason", std::string(HostPluginStoreReason(gate))},
                            {"loads", _buildAllowPlugins},
                            {"builds", _buildAllowed},
                            {"ok", gate == HostBuildGate::Open}};
        if (gate == HostBuildGate::NoTooling)
        {
            info["detail"] = _pluginTooling.unavailable;
        }
        if (!_buildOwner.empty())
        {
            info["owner"] = _buildOwner;
        }

        if (gate == HostBuildGate::Open)
        {
            if (!_pluginStore)
            {
                _pluginStore = std::make_unique<HostPluginStore>(HostPluginStore::Config{.program = _pluginTooling.node,
                                                                                        .prefix = {_pluginTooling.script.string()},
                                                                                        .projectRoot = _project->root});
            }
            if (starts && start.action == "cancel")
            {
                _pluginStore->Cancel();
            }
            else if (starts)
            {
                std::string error;
                if (const bool changes = start.action == "add" || start.action == "remove";
                    changes && _build && _build->Status() == "running")
                {
                    error = "The host is building the project: change its plugins when that is done";
                }
                else
                {
                    error = _pluginStore->Start({start.action, start.name, start.version}, CurrentIdentity().user);
                }
                if (!error.empty())
                {
                    info["ok"] = false;
                    info["error"] = error;
                }
            }
            // The state first: a change that ends between the two lines is told in the next answer, never told before it is
            // in the project
            nlohmann::json state = _pluginStore->State();
            TakePluginChanges();
            info["state"] = std::move(state);
        }

        BufferWriter response;
        WritePluginStore(response, info);
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::TakePluginChanges()
    {
        if (!_pluginStore || !_project)
        {
            return;
        }
        std::ranges::move(_pluginStore->TakeChanges(), std::back_inserter(_pluginChangesToTake));
        while (!_pluginChangesToTake.empty() && std::chrono::steady_clock::now() >= _pluginChangesRetryAt)
        {
            const HostPluginStore::Change &change = _pluginChangesToTake.front();
            if (const auto listed = HostPluginStore::WithPlugin(_project->file.unknownKeys, change))
            {
                IO::ProjectFile file = _project->file;
                file.unknownKeys = *listed;
                if (const auto saved = SaveProject(std::move(file)); !saved)
                {
                    ServerLog::Error(std::format("The plugin {} was {}, but the project's build.plugins still says otherwise ({}): trying again",
                                                 change.name, change.removed ? "removed" : "added", saved.error()));
                    _pluginChangesRetryAt = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                    return;
                }
            }
            _pluginChangesToTake.erase(_pluginChangesToTake.begin());
        }
    }

    void EditorServer::SendNoProject(int clientSocket)
    {
        BufferWriter response;
        WriteError(response, "No project: the host wasn't started with --project");
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleOpenScene(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const OpenSceneCmd cmd = OpenSceneCmd::Deserialize(reader);
        SendSceneInfo(clientSocket, OpenSceneFile(cmd.path));
    }

    void EditorServer::HandleSaveSceneToFile(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SaveSceneToFileCmd cmd = SaveSceneToFileCmd::Deserialize(reader);
        SendSceneInfo(clientSocket, SaveSceneFile(cmd.path));
    }

    void EditorServer::HandleNewScene(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const NewSceneCmd cmd = NewSceneCmd::Deserialize(reader);
        SendSceneInfo(clientSocket, NewSceneFile(cmd.path, cmd.name));
    }

    void EditorServer::HandleGetOpenScene(int clientSocket)
    {
        SendSceneInfo(clientSocket, GetOpenSceneInfo());
    }

    void EditorServer::HandleGetProjectInfo(int clientSocket)
    {
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }
        SendProjectInfo(clientSocket);
    }

    void EditorServer::HandleSetProjectSettings(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetProjectSettingsCmd cmd = SetProjectSettingsCmd::Deserialize(reader);

        // Audit item 11: some of the project's settings are an admin's alone (determinism.luaSeed: a constant Lua hash
        // seed allows hash flooding, which the engine itself calls a security trade-off). SetProjectSettings is a Write
        // command, which an editor may run, so the block is checked here, before anything is applied or saved. A host
        // without authentication has no roles: its one user is the admin, as for every command.
        if (cmd.settings.is_object() && RequiresAccessToken())
        {
            const ConnectionIdentity identity = CurrentIdentity();
            if (identity.role != TokenRole::Admin)
            {
                for (const auto &[key, value] : cmd.settings.items())
                {
                    if (!IsAdminOnlySettingsBlock(key))
                    {
                        continue;
                    }
                    ServerLog::Warn(std::format("audit: denied user={} role={} command=SetProjectSettings setting={}{}",
                                                identity.user, TokenRoleName(identity.role), SanitizeForLog(key),
                                                PeerSuffix()));
                    SendResponse(clientSocket,
                                 BuildDenial(Protocol::ErrorCodeForbidden,
                                             std::format("forbidden: role {} is not allowed to change the project's '{}' settings: "
                                                         "determinism.luaSeed makes Lua's hash seed a constant, a security "
                                                         "trade-off that only an admin may accept",
                                                         TokenRoleName(identity.role), SanitizeForLog(key))));
                    return;
                }
            }
        }
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        if (auto applied = ApplySettingsPatch(cmd.settings); !applied)
        {
            BufferWriter response;
            WriteError(response, applied.error());
            SendResponse(clientSocket, response.Release());
            return;
        }
        ServerLog::PublicInfo("Project settings changed and saved");
        SendProjectInfo(clientSocket);
    }

    std::expected<void, std::string> EditorServer::ApplySettingsPatch(const nlohmann::json &patch)
    {
        if (!patch.is_object())
        {
            return std::unexpected("settings must be a JSON object: a merge patch (RFC 7386) for the project's settings");
        }

        // A merge patch: keys set to null are removed, objects merge recursively, anything else replaces
        nlohmann::json merged = _project->file.settings;
        merged.merge_patch(patch);

        // Only the blocks the patch touches are applied, live, before saving; the state they change is captured first,
        // so a refusal (or a failed save) puts back exactly what was running, including a block the previous settings
        // never had
        std::set<std::string> touched;
        for (const auto &[key, value] : patch.items())
        {
            touched.insert(key);
        }
        const ProjectSettingsSnapshot before = ProjectSettingsSnapshot::Capture();
        // Applied settings can change the picture (rendering.colorSpace, the lighting), applied or restored
        NoteViewChanged();
        if (const std::vector<std::string> problems = ApplyProjectSettings(merged, touched); !problems.empty())
        {
            before.Restore();
            std::string message = "Project settings refused:";
            for (const std::string &problem : problems)
            {
                message += " " + problem + ";";
            }
            message.pop_back();
            return std::unexpected(std::move(message));
        }

        IO::ProjectFile changed = _project->file;
        changed.settings = std::move(merged);
        if (auto saved = SaveProject(std::move(changed)); !saved)
        {
            before.Restore();
            return std::unexpected(saved.error());
        }
        return {};
    }

    nlohmann::json EditorServer::BuildPhysicsBackendsInfo() const
    {
        namespace Phys = N2Engine::Physics;
        const nlohmann::json settings = _project ? _project->file.settings : nlohmann::json::object();
        const std::optional<Phys::PhysicsBackendKind> configured = ReadPhysicsBackend(settings);
        // The default when the project does not say is physx (the setting's documented default)
        const Phys::PhysicsBackendKind current = configured.value_or(Phys::PhysicsBackendKind::PhysX);
        const Network::NetworkPreset preset = ReadNetworkSettings(settings).preset;

        std::string active;
        if (const Phys::IPhysicsBackend *backend = Application::GetInstance().Get3DPhysicsBackend())
        {
            active = std::string(backend->BackendId());
        }

        nlohmann::json backends = nlohmann::json::array();
        for (const Phys::PhysicsBackendDescription &description : Phys::DescribePhysicsBackends())
        {
            nlohmann::json features = nlohmann::json::array();
            nlohmann::json missing = nlohmann::json::array();
            for (const Phys::PhysicsFeature feature : Phys::kAllPhysicsFeatures)
            {
                (description.features.Has(feature) ? features : missing).push_back(std::string(Phys::FeatureId(feature)));
            }
            nlohmann::json entry = {
                {"id", std::string(Phys::ToString(description.kind))},
                {"displayName", std::string(Phys::DisplayName(description.kind))},
                {"compiledIn", description.compiledIn},
                {"determinism", std::string(Phys::ToString(description.determinism))},
                {"determinismDefault", std::string(Phys::ToString(description.determinismDefault))},
                {"features", std::move(features)},
                {"missingFeatures", std::move(missing)},
                {"supportsSnapshot", description.supportsSnapshot},
                {"supportsSetState", description.supportsSetState},
                {"deterministicSelectable", description.DeterministicSelectable()}};
            if (!description.compiledIn)
            {
                entry["note"] = "Not in this host's build: its declarations are unknown here and it cannot be chosen";
            }
            else if (!description.DeterministicSelectable())
            {
                std::string why = "The Deterministic preset needs ";
                if (description.determinism != Phys::DeterminismLevel::CrossPlatform)
                {
                    why += std::format("a backend that declares CrossPlatform determinism (this one declares {} at best)",
                                       Phys::ToString(description.determinism));
                    if (!description.features.IsComplete())
                    {
                        why += " and ";
                    }
                }
                if (!description.features.IsComplete())
                {
                    why += "every feature group (missing: ";
                    bool first = true;
                    for (const Phys::PhysicsFeature feature : description.features.Missing())
                    {
                        why += (first ? "" : ", ") + std::string(Phys::FeatureId(feature));
                        first = false;
                    }
                    why += ")";
                }
                entry["note"] = std::move(why);
            }
            backends.push_back(std::move(entry));
        }

        return nlohmann::json{{"current", std::string(Phys::ToString(current))},
                              {"configured", configured.has_value()},
                              {"active", active},
                              {"restartRequired", !active.empty() && active != Phys::ToString(current)},
                              {"networkPreset", std::string(Network::ToString(preset))},
                              {"backends", std::move(backends)}};
    }

    void EditorServer::HandleGetPhysicsBackends(int clientSocket)
    {
        BufferWriter response;
        WritePhysicsBackends(response, BuildPhysicsBackendsInfo());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetPhysicsBackend(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetPhysicsBackendCmd cmd = SetPhysicsBackendCmd::Deserialize(reader);
        namespace Phys = N2Engine::Physics;
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        const auto fail = [&](const std::string &message)
        {
            BufferWriter response;
            WriteError(response, message);
            SendResponse(clientSocket, response.Release());
        };

        const std::optional<Phys::PhysicsBackendKind> kind = Phys::ParsePhysicsBackendKind(cmd.backend);
        if (!kind)
        {
            fail(std::format("Unknown physics backend {}: expected \"physx\" or \"jolt\"", SanitizeForLog(cmd.backend)));
            return;
        }
        const Phys::PhysicsBackendDescription description = Phys::DescribePhysicsBackend(*kind);
        if (!description.compiledIn)
        {
            fail(std::format("This host's build has no {} backend (N2ENGINE_USE_{} is off), so physics.backend can't be "
                             "set to {}",
                             Phys::DisplayName(*kind), *kind == Phys::PhysicsBackendKind::PhysX ? "PHYSX" : "JOLT",
                             Phys::ToString(*kind)));
            return;
        }
        // The project would refuse to start (Application::Init) on a backend that can't be deterministic
        if (ReadNetworkSettings(_project->file.settings).preset == Network::NetworkPreset::Deterministic &&
            !description.DeterministicSelectable())
        {
            fail(std::format("network.preset is deterministic and {} does not declare what that preset needs (CrossPlatform "
                             "determinism and every feature group): choose another network preset first, or another backend",
                             Phys::DisplayName(*kind)));
            return;
        }

        if (auto applied = ApplySettingsPatch(nlohmann::json{{"physics", {{"backend", std::string(Phys::ToString(*kind))}}}});
            !applied)
        {
            fail(applied.error());
            return;
        }
        ServerLog::PublicInfo(std::format("physics.backend set to {} and saved; it takes effect at the next play session "
                                          "or host start",
                                          Phys::ToString(*kind)));
        BufferWriter response;
        WritePhysicsBackends(response, BuildPhysicsBackendsInfo());
        SendResponse(clientSocket, response.Release());
    }

    nlohmann::json EditorServer::BuildNetworkSettingsInfo() const
    {
        const nlohmann::json settings = _project ? _project->file.settings : nlohmann::json::object();
        NetworkPanel::NudgeInput nudge;
        if (const Scene *scene = SceneManager::GetCurScene())
        {
            for (const auto &go : scene->GetAllGameObjects())
            {
                if (go && !go->IsDestroyed() && go->HasComponent<Network::NetworkObject>())
                {
                    ++nudge.networkObjects;
                }
            }
        }
        return NetworkPanel::BuildSettingsInfo(settings, NetworkPanel::CurrentHostBuild(), nudge);
    }

    void EditorServer::HandleGetNetworkSettings(int clientSocket)
    {
        BufferWriter response;
        WriteNetworkSettings(response, BuildNetworkSettingsInfo());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetNetworkSettings(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetNetworkSettingsCmd cmd = SetNetworkSettingsCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        const auto patch = NetworkPanel::BuildChangePatch(_project->file.settings, cmd.preset, cmd.settings,
                                                          NetworkPanel::CurrentHostBuild());
        if (!patch)
        {
            BufferWriter response;
            WriteError(response, patch.error());
            SendResponse(clientSocket, response.Release());
            return;
        }
        // Nothing to change: no save, no projectChanged
        if (!patch->at("network").empty())
        {
            if (auto applied = ApplySettingsPatch(*patch); !applied)
            {
                BufferWriter response;
                WriteError(response, applied.error());
                SendResponse(clientSocket, response.Release());
                return;
            }
            ServerLog::PublicInfo("Network settings changed and saved; they take effect at the next play session or "
                                  "host start");
        }
        BufferWriter response;
        WriteNetworkSettings(response, BuildNetworkSettingsInfo());
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleGetNetworkValidation(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const GetNetworkValidationCmd cmd = GetNetworkValidationCmd::Deserialize(reader);
        const nlohmann::json settings = _project ? _project->file.settings : nlohmann::json::object();
        Network::NetworkPreset preset = ReadNetworkSettings(settings).preset;
        if (!cmd.preset.empty())
        {
            const std::optional<Network::NetworkPreset> parsed = Network::ParseNetworkPreset(cmd.preset);
            if (!parsed)
            {
                BufferWriter response;
                WriteError(response, std::format("Unknown network preset {}: expected \"none\", \"authoritative\" or "
                                                 "\"deterministic\"",
                                                 SanitizeForLog(cmd.preset)));
                SendResponse(clientSocket, response.Release());
                return;
            }
            preset = *parsed;
        }
        BufferWriter response;
        WriteNetworkValidation(response, NetworkPanel::BuildValidationReport(settings, preset,
                                                                             NetworkPanel::CurrentHostBuild()));
        SendResponse(clientSocket, response.Release());
    }

    void EditorServer::HandleSetBuildTargets(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetBuildTargetsCmd cmd = SetBuildTargetsCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        const nlohmann::json current = IO::BuildTargets::Of(_project->file);
        const auto changed = IO::BuildTargets::ApplyPatch(current, cmd.targets);
        if (!changed)
        {
            // The message names keys, never values (a refused secret is not echoed), with control characters quoted
            BufferWriter response;
            WriteError(response, changed.error());
            SendResponse(clientSocket, response.Release());
            return;
        }
        // Nothing to change: no save, no projectChanged
        if (*changed != current)
        {
            IO::ProjectFile file = _project->file;
            IO::BuildTargets::Set(file, *changed);
            if (auto saved = SaveProject(std::move(file)); !saved)
            {
                BufferWriter response;
                WriteError(response, saved.error());
                SendResponse(clientSocket, response.Release());
                return;
            }
            ServerLog::Info(std::format("Build targets saved ({} target{})", changed->size(), changed->size() == 1 ? "" : "s"));
        }
        SendProjectInfo(clientSocket);
    }

    void EditorServer::HandleSetBuildSettings(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetBuildSettingsCmd cmd = SetBuildSettingsCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        const auto refuse = [&](const std::string &message)
        {
            BufferWriter response;
            WriteError(response, message);
            SendResponse(clientSocket, response.Release());
        };
        if (!cmd.settings.is_object())
        {
            refuse("SetBuildSettings: settings must be a JSON object");
            return;
        }
        // strictFp and icon are the build-wide settings an editor writes; modules and targets have their own commands.
        // The messages name keys, never values.
        for (const auto &[key, value] : cmd.settings.items())
        {
            if (key == "strictFp")
            {
                if (!value.is_null() && !value.is_boolean())
                {
                    refuse("SetBuildSettings: strictFp must be true, false or null (null: automatic, on for a game that uses networking)");
                    return;
                }
            }
            else if (key == "icon")
            {
                if (!value.is_null()
                    && !(value.is_string() && IO::BuildTargets::IsIconPath(value.get_ref<const std::string &>())))
                {
                    refuse("SetBuildSettings: icon must be a res:// path to a .png inside the assets folder, or null");
                    return;
                }
            }
            else
            {
                refuse(std::format("SetBuildSettings: unknown setting {} (only strictFp and icon)", SanitizeForLog(key)));
                return;
            }
        }

        IO::ProjectFile file = _project->file;
        nlohmann::json &keys = file.unknownKeys;
        for (const auto &[key, value] : cmd.settings.items())
        {
            if (value.is_null())
            {
                if (const auto build = keys.find("build"); build != keys.end() && build->is_object())
                {
                    build->erase(key);
                    if (build->empty())
                    {
                        keys.erase("build");
                    }
                }
            }
            else
            {
                if (!keys.contains("build") || !keys["build"].is_object())
                {
                    keys["build"] = nlohmann::json::object();
                }
                keys["build"][key] = value;
            }
        }
        // Nothing to change: no save, no projectChanged
        if (file.unknownKeys != _project->file.unknownKeys)
        {
            if (auto saved = SaveProject(std::move(file)); !saved)
            {
                refuse(saved.error());
                return;
            }
            ServerLog::Info("Build settings saved");
        }
        SendProjectInfo(clientSocket);
    }

    void EditorServer::HandleSetStartupScene(int clientSocket, const std::vector<uint8_t> &payload)
    {
        BufferReader reader(payload);
        const SetStartupSceneCmd cmd = SetStartupSceneCmd::Deserialize(reader);
        if (!_project)
        {
            SendNoProject(clientSocket);
            return;
        }

        BufferWriter response;
        IO::ProjectFile changed = _project->file;
        if (cmd.path.empty())
        {
            changed.startupScene.clear();
        }
        else
        {
            const auto resolved = ResolveScenePath(_project->root / "assets", cmd.path);
            std::error_code error;
            if (!resolved || !std::filesystem::is_regular_file(resolved->file, error))
            {
                WriteError(response, resolved ? "Scene file not found: " + SanitizeForLog(cmd.path) : resolved.error());
                SendResponse(clientSocket, response.Release());
                return;
            }
            // Normalised, and added to the scene list if it isn't there
            changed.startupScene = resolved->resourcePath.ToString();
            if (std::ranges::find(changed.scenes, changed.startupScene) == changed.scenes.end())
            {
                changed.scenes.push_back(changed.startupScene);
            }
        }

        if (auto saved = SaveProject(std::move(changed)); !saved)
        {
            WriteError(response, saved.error());
            SendResponse(clientSocket, response.Release());
            return;
        }
        ServerLog::Info(_project->file.startupScene.empty() ? std::string("The project has no startup scene now")
                                                         : "Startup scene: " + _project->file.startupScene);
        SendProjectInfo(clientSocket);
    }

    void EditorServer::SendResponse(int /*clientSocket*/, std::vector<uint8_t> data)
    {
        // Main thread: recorded for ExecuteCommand to return; the network thread does the sending.
        // By value and moved, since a frame can be tens of MiB.
        _response = std::move(data);
    }
}
