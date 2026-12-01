#include "engine/plugins/PluginWorld.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/plugins/PluginComponent.hpp"
#include "engine/plugins/PluginComponentType.hpp"
#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        /// Objects and components take their numbers from one counter, so no number names both
        n2_object g_nextHandle = 1;

        /// The handles given so far. Main thread only: the callbacks, the only callers, run there.
        class Handles
        {
        public:
            n2_object Of(const GameObject &object)
            {
                std::weak_ptr<GameObject> weak = std::const_pointer_cast<GameObject>(object.shared_from_this());
                if (object.IsTornDown())
                {
                    return 0;
                }
                if (const auto found = _handles.find(weak); found != _handles.end())
                {
                    return found->second;
                }
                if (_objects.size() >= _sweepAt)
                {
                    Sweep();
                }
                const n2_object handle = g_nextHandle++;
                _objects.emplace(handle, weak);
                _handles.emplace(std::move(weak), handle);
                return handle;
            }

            GameObject::Ptr Find(const n2_object handle)
            {
                const auto found = _objects.find(handle);
                if (found == _objects.end())
                {
                    return nullptr;
                }
                GameObject::Ptr object = found->second.lock();
                if (!object || object->IsTornDown())
                {
                    // Gone for good: a torn-down object never comes back, and an expired one is freed
                    _handles.erase(found->second);
                    _objects.erase(found);
                    return nullptr;
                }
                return object;
            }

            [[nodiscard]] std::size_t Count() const { return _objects.size(); }

        private:
            /// Drops the handles of objects that are gone, so a game that makes and destroys objects keeps a bounded
            /// table: run when it doubled since the last sweep
            void Sweep()
            {
                for (auto it = _objects.begin(); it != _objects.end();)
                {
                    const GameObject::Ptr object = it->second.lock();
                    if (!object || object->IsTornDown())
                    {
                        _handles.erase(it->second);
                        it = _objects.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }
                _sweepAt = std::max<std::size_t>(kFirstSweep, _objects.size() * 2);
            }

            static constexpr std::size_t kFirstSweep = 1024;

            std::size_t _sweepAt = kFirstSweep;
            std::unordered_map<n2_object, std::weak_ptr<GameObject>> _objects;
            /// By owner, not by address: an address can be reused by the next object, an owner block cannot while a
            /// weak pointer holds it
            std::map<std::weak_ptr<GameObject>, n2_object, std::owner_less<>> _handles;
        };

        Handles &TheHandles()
        {
            static Handles handles;
            return handles;
        }

        /// The plugin components given handles (find_component), checked as a script's component reference is: gone
        /// once the component is freed or its object's teardown is over
        class ComponentHandles
        {
        public:
            n2_component_handle Of(PluginComponent &component)
            {
                std::weak_ptr<const bool> lifetime = component.GetLifetimeToken();
                if (const auto found = _handles.find(lifetime); found != _handles.end())
                {
                    return found->second;
                }
                if (_entries.size() >= _sweepAt)
                {
                    Sweep();
                }
                const n2_component_handle handle = g_nextHandle++;
                _entries.emplace(handle, Entry{component.GetGameObject().weak_from_this(), lifetime, &component});
                _handles.emplace(std::move(lifetime), handle);
                return handle;
            }

            PluginComponent *Find(const n2_component_handle handle)
            {
                const auto found = _entries.find(handle);
                if (found == _entries.end())
                {
                    return nullptr;
                }
                if (!Live(found->second))
                {
                    _handles.erase(found->second.lifetime);
                    _entries.erase(found);
                    return nullptr;
                }
                return found->second.component;
            }

        private:
            struct Entry
            {
                std::weak_ptr<GameObject> owner;
                std::weak_ptr<const bool> lifetime;
                PluginComponent *component = nullptr;
            };

            static bool Live(const Entry &entry)
            {
                const GameObject::Ptr owner = entry.owner.lock();
                return owner && !entry.lifetime.expired() && !owner->IsTornDown();
            }

            void Sweep()
            {
                for (auto it = _entries.begin(); it != _entries.end();)
                {
                    if (!Live(it->second))
                    {
                        _handles.erase(it->second.lifetime);
                        it = _entries.erase(it);
                    }
                    else
                    {
                        ++it;
                    }
                }
                _sweepAt = std::max<std::size_t>(1024, _entries.size() * 2);
            }

            std::size_t _sweepAt = 1024;
            std::unordered_map<n2_component_handle, Entry> _entries;
            std::map<std::weak_ptr<const bool>, n2_component_handle, std::owner_less<>> _handles;
        };

        ComponentHandles &TheComponentHandles()
        {
            static ComponentHandles handles;
            return handles;
        }

        /// How many WorldCallScopes are open on this thread: a world function works only inside one
        thread_local int t_depth = 0;

        /// The active flags set during the callbacks of this thread, applied when the outermost one ends
        thread_local std::vector<std::pair<std::weak_ptr<GameObject>, bool>> t_pendingActive;

        std::atomic<bool> g_saidNotNow{false};

        /// N2_OK during a callback on this thread, else N2_NOT_NOW (logged once in the process)
        int Now(const char *function)
        {
            if (t_depth > 0)
            {
                return N2_OK;
            }
            if (!g_saidNotNow.exchange(true))
            {
                Logger::Warn(std::string("A native plugin called the world function ") + function +
                             " outside a component callback, or on another thread: it answered N2_NOT_NOW (said once)");
            }
            return N2_NOT_NOW;
        }

        /// The live object for a world function, or the code to answer with
        int Resolve(const char *function, const n2_object handle, GameObject::Ptr &object)
        {
            if (const int now = Now(function); now != N2_OK)
            {
                return now;
            }
            object = TheHandles().Find(handle);
            return object ? N2_OK : N2_GONE;
        }

        int Resolve(const char *function, const n2_object handle, GameObject::Ptr &object, Positionable *&positionable)
        {
            if (const int code = Resolve(function, handle, object); code != N2_OK)
            {
                return code;
            }
            positionable = object->GetPositionable();
            return positionable != nullptr ? N2_OK : N2_NO_TRANSFORM;
        }

        bool FitsAFloat(const double value)
        {
            return std::isfinite(value) && std::fabs(value) <= static_cast<double>(std::numeric_limits<float>::max());
        }

        /// A zero-terminated name of at most N2_WORLD_MAX_NAME bytes, or false
        bool ReadName(const char *text, std::string &out)
        {
            if (text == nullptr)
            {
                return false;
            }
            const void *end = std::memchr(text, '\0', N2_WORLD_MAX_NAME + 1);
            if (end == nullptr)
            {
                return false;
            }
            out.assign(text, static_cast<const char *>(end));
            return true;
        }

        int CopyText(const std::string &text, char *buffer, const std::uint32_t capacity, std::uint32_t *length)
        {
            if (capacity > 0 && buffer == nullptr)
            {
                return N2_BAD_VALUE;
            }
            if (capacity > 0)
            {
                const std::size_t copied = std::min<std::size_t>(text.size(), capacity - 1);
                std::memcpy(buffer, text.data(), copied);
                buffer[copied] = '\0';
            }
            if (length != nullptr)
            {
                *length = static_cast<std::uint32_t>(std::min<std::size_t>(text.size(), UINT32_MAX));
            }
            return N2_OK;
        }

        bool IsSpace(const std::uint32_t space)
        {
            return space == N2_SPACE_LOCAL || space == N2_SPACE_WORLD;
        }

        // ----- objects -----

        int GetName(void *, const n2_object handle, char *buffer, const std::uint32_t capacity, std::uint32_t *length)
        {
            GameObject::Ptr object;
            const int code = Resolve("get_name", handle, object);
            return code != N2_OK ? code : CopyText(object->GetName(), buffer, capacity, length);
        }

        int GetTag(void *, const n2_object handle, char *buffer, const std::uint32_t capacity, std::uint32_t *length)
        {
            GameObject::Ptr object;
            const int code = Resolve("get_tag", handle, object);
            return code != N2_OK ? code : CopyText(object->GetTag(), buffer, capacity, length);
        }

        int GetActive(void *, const n2_object handle, std::int32_t *self, std::int32_t *inHierarchy)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("get_active", handle, object); code != N2_OK)
            {
                return code;
            }
            if (self != nullptr)
            {
                *self = object->IsActive() ? 1 : 0;
            }
            if (inHierarchy != nullptr)
            {
                *inHierarchy = object->IsActiveInHierarchy() ? 1 : 0;
            }
            return N2_OK;
        }

        int SetActive(void *, const n2_object handle, const std::int32_t active)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("set_active", handle, object); code != N2_OK)
            {
                return code;
            }
            // Later: now it would run on_enable or on_disable inside the callback that asked, perhaps its own
            t_pendingActive.emplace_back(object, active != 0);
            return N2_OK;
        }

        int GetParent(void *, const n2_object handle, n2_object *parent)
        {
            GameObject::Ptr object;
            if (parent == nullptr)
            {
                return Now("get_parent") != N2_OK ? N2_NOT_NOW : N2_BAD_VALUE;
            }
            if (const int code = Resolve("get_parent", handle, object); code != N2_OK)
            {
                return code;
            }
            const GameObject::Ptr found = object->GetParent();
            *parent = found ? HandleOf(*found) : 0;
            return N2_OK;
        }

        int GetChildCount(void *, const n2_object handle, std::uint32_t *count)
        {
            GameObject::Ptr object;
            if (count == nullptr)
            {
                return Now("get_child_count") != N2_OK ? N2_NOT_NOW : N2_BAD_VALUE;
            }
            if (const int code = Resolve("get_child_count", handle, object); code != N2_OK)
            {
                return code;
            }
            *count = static_cast<std::uint32_t>(std::min<std::size_t>(object->GetChildCount(), UINT32_MAX));
            return N2_OK;
        }

        int GetChild(void *, const n2_object handle, const std::uint32_t index, n2_object *child)
        {
            GameObject::Ptr object;
            if (child == nullptr)
            {
                return Now("get_child") != N2_OK ? N2_NOT_NOW : N2_BAD_VALUE;
            }
            if (const int code = Resolve("get_child", handle, object); code != N2_OK)
            {
                return code;
            }
            if (index >= object->GetChildCount())
            {
                return N2_BAD_VALUE;
            }
            const GameObject::Ptr found = object->GetChild(index);
            *child = found ? HandleOf(*found) : 0;
            return N2_OK;
        }

        int FindChild(void *, const n2_object handle, const char *name, const std::int32_t recursive, n2_object *child)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("find_child", handle, object); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (child == nullptr || !ReadName(name, wanted))
            {
                return N2_BAD_VALUE;
            }
            const GameObject::Ptr found = recursive != 0 ? object->FindChildRecursive(wanted) : object->FindChild(wanted);
            *child = found ? HandleOf(*found) : 0;
            return N2_OK;
        }

        template <typename Search>
        int FindInScene(const char *function, const n2_object handle, const char *text, n2_object *found,
                        const Search &search)
        {
            GameObject::Ptr object;
            if (const int code = Resolve(function, handle, object); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (found == nullptr || !ReadName(text, wanted))
            {
                return N2_BAD_VALUE;
            }
            const Scene *scene = object->GetScene();
            const GameObject::Ptr result = scene != nullptr ? search(*scene, wanted) : nullptr;
            *found = result ? HandleOf(*result) : 0;
            return N2_OK;
        }

        int FindObject(void *, const n2_object handle, const char *name, n2_object *found)
        {
            return FindInScene("find_object", handle, name, found,
                               [](const Scene &scene, const std::string &wanted)
                               { return scene.FindGameObject(wanted); });
        }

        int FindObjectWithTag(void *, const n2_object handle, const char *tag, n2_object *found)
        {
            return FindInScene("find_object_with_tag", handle, tag, found,
                               [](const Scene &scene, const std::string &wanted)
                               { return scene.FindGameObjectWithTag(wanted); });
        }

        int Destroy(void *, const n2_object handle)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("destroy", handle, object); code != N2_OK)
            {
                return code;
            }
            // As a script's GameObject:Destroy: queued by the scene, so no callback runs now
            if (!object->IsDestroyed())
            {
                object->Destroy();
            }
            return N2_OK;
        }

        // ----- transforms -----

        int GetPosition(void *, const n2_object handle, const std::uint32_t space, double *xyz)
        {
            GameObject::Ptr object;
            Positionable *positionable = nullptr;
            if (const int code = Resolve("get_position", handle, object, positionable); code != N2_OK)
            {
                return code;
            }
            if (xyz == nullptr || !IsSpace(space))
            {
                return N2_BAD_VALUE;
            }
            const Math::Vector3 value =
                space == N2_SPACE_WORLD ? positionable->GetPosition() : positionable->GetLocalPosition();
            xyz[0] = value.x;
            xyz[1] = value.y;
            xyz[2] = value.z;
            return N2_OK;
        }

        int SetPosition(void *, const n2_object handle, const std::uint32_t space, const double *xyz)
        {
            GameObject::Ptr object;
            Positionable *positionable = nullptr;
            if (const int code = Resolve("set_position", handle, object, positionable); code != N2_OK)
            {
                return code;
            }
            if (xyz == nullptr || !IsSpace(space) || !FitsAFloat(xyz[0]) || !FitsAFloat(xyz[1]) || !FitsAFloat(xyz[2]))
            {
                return N2_BAD_VALUE;
            }
            const Math::Vector3 value(static_cast<float>(xyz[0]), static_cast<float>(xyz[1]),
                                      static_cast<float>(xyz[2]));
            if (space == N2_SPACE_WORLD)
            {
                positionable->SetPosition(value);
            }
            else
            {
                positionable->SetLocalPosition(value);
            }
            return N2_OK;
        }

        int GetRotation(void *, const n2_object handle, const std::uint32_t space, double *xyzw)
        {
            GameObject::Ptr object;
            Positionable *positionable = nullptr;
            if (const int code = Resolve("get_rotation", handle, object, positionable); code != N2_OK)
            {
                return code;
            }
            if (xyzw == nullptr || !IsSpace(space))
            {
                return N2_BAD_VALUE;
            }
            const Math::Quaternion value =
                space == N2_SPACE_WORLD ? positionable->GetRotation() : positionable->GetLocalRotation();
            xyzw[0] = value.GetX();
            xyzw[1] = value.GetY();
            xyzw[2] = value.GetZ();
            xyzw[3] = value.GetW();
            return N2_OK;
        }

        int SetRotation(void *, const n2_object handle, const std::uint32_t space, const double *xyzw)
        {
            GameObject::Ptr object;
            Positionable *positionable = nullptr;
            if (const int code = Resolve("set_rotation", handle, object, positionable); code != N2_OK)
            {
                return code;
            }
            if (xyzw == nullptr || !IsSpace(space))
            {
                return N2_BAD_VALUE;
            }
            double lengthSquared = 0.0;
            for (int i = 0; i < 4; ++i)
            {
                if (!FitsAFloat(xyzw[i]))
                {
                    return N2_BAD_VALUE;
                }
                lengthSquared += xyzw[i] * xyzw[i];
            }
            const double length = std::sqrt(lengthSquared);
            // Zero, or so small that the normalised value is not a float's
            if (!(length > 1e-30) || !std::isfinite(length))
            {
                return N2_BAD_VALUE;
            }
            const Math::Quaternion value(static_cast<float>(xyzw[3] / length), static_cast<float>(xyzw[0] / length),
                                         static_cast<float>(xyzw[1] / length), static_cast<float>(xyzw[2] / length));
            if (space == N2_SPACE_WORLD)
            {
                positionable->SetRotation(value);
            }
            else
            {
                positionable->SetLocalRotation(value);
            }
            return N2_OK;
        }

        int GetScale(void *, const n2_object handle, const std::uint32_t space, double *xyz)
        {
            GameObject::Ptr object;
            Positionable *positionable = nullptr;
            if (const int code = Resolve("get_scale", handle, object, positionable); code != N2_OK)
            {
                return code;
            }
            if (xyz == nullptr || !IsSpace(space))
            {
                return N2_BAD_VALUE;
            }
            const Math::Vector3 value = space == N2_SPACE_WORLD ? positionable->GetScale() : positionable->GetLocalScale();
            xyz[0] = value.x;
            xyz[1] = value.y;
            xyz[2] = value.z;
            return N2_OK;
        }

        int SetScale(void *, const n2_object handle, const std::uint32_t space, const double *xyz)
        {
            GameObject::Ptr object;
            Positionable *positionable = nullptr;
            if (const int code = Resolve("set_scale", handle, object, positionable); code != N2_OK)
            {
                return code;
            }
            if (xyz == nullptr || !IsSpace(space) || !FitsAFloat(xyz[0]) || !FitsAFloat(xyz[1]) || !FitsAFloat(xyz[2]))
            {
                return N2_BAD_VALUE;
            }
            const Math::Vector3 value(static_cast<float>(xyz[0]), static_cast<float>(xyz[1]),
                                      static_cast<float>(xyz[2]));
            if (space == N2_SPACE_WORLD)
            {
                positionable->SetScale(value);
            }
            else
            {
                positionable->SetLocalScale(value);
            }
            return N2_OK;
        }

        // ----- fields of plugin components -----

        int FindComponent(void *, const n2_object handle, const char *typeName, n2_component_handle *found)
        {
            GameObject::Ptr object;
            if (const int code = Resolve("find_component", handle, object); code != N2_OK)
            {
                return code;
            }
            std::string wanted;
            if (found == nullptr || !ReadName(typeName, wanted))
            {
                return N2_BAD_VALUE;
            }
            n2_component_handle result = 0;
            for (const auto &component : object->GetAllComponents())
            {
                auto *plugin = dynamic_cast<PluginComponent *>(component.get());
                if (plugin != nullptr && !plugin->IsMissing() && plugin->GetTypeName() == wanted)
                {
                    result = TheComponentHandles().Of(*plugin);
                    break;
                }
            }
            *found = result;
            return N2_OK;
        }

        /// The live component and its field for a field function, or the code to answer with
        int ResolveField(const char *function, const n2_component_handle handle, const char *name,
                         PluginComponent *&component, std::size_t &index)
        {
            if (const int now = Now(function); now != N2_OK)
            {
                return now;
            }
            component = TheComponentHandles().Find(handle);
            if (component == nullptr)
            {
                return N2_GONE;
            }
            std::string wanted;
            if (!ReadName(name, wanted))
            {
                return N2_BAD_VALUE;
            }
            const std::optional<std::size_t> found = component->FindField(wanted);
            if (!found)
            {
                return N2_NO_FIELD;
            }
            index = *found;
            return N2_OK;
        }

        int GetField(void *, const n2_component_handle handle, const char *name, std::uint32_t *kind,
                     n2_field_value *value)
        {
            PluginComponent *component = nullptr;
            std::size_t index = 0;
            if (const int code = ResolveField("get_field", handle, name, component, index); code != N2_OK)
            {
                return code;
            }
            if (value == nullptr)
            {
                return N2_BAD_VALUE;
            }
            const PluginField &field = component->GetType()->fields[index];
            const PluginValue &current = component->GetValue(index);
            if (field.kind == N2_FIELD_STRING)
            {
                if (value->text.capacity > 0 && value->text.data == nullptr)
                {
                    return N2_BAD_VALUE;
                }
                const std::size_t copied = std::min<std::size_t>(current.text.size(), value->text.capacity);
                if (copied > 0)
                {
                    std::memcpy(value->text.data, current.text.data(), copied);
                }
                value->text.length = static_cast<std::uint32_t>(current.text.size());
            }
            else if (field.kind == N2_FIELD_BOOL || field.kind == N2_FIELD_INT || field.kind == N2_FIELD_ENUM)
            {
                value->integer = current.integer;
            }
            else
            {
                std::memcpy(value->number, current.number.data(), sizeof(value->number));
            }
            if (kind != nullptr)
            {
                *kind = field.kind;
            }
            return N2_OK;
        }

        int SetField(void *, const n2_component_handle handle, const char *name, const n2_field_value *value)
        {
            PluginComponent *component = nullptr;
            std::size_t index = 0;
            if (const int code = ResolveField("set_field", handle, name, component, index); code != N2_OK)
            {
                return code;
            }
            if (component->IsInCallback())
            {
                return N2_NOT_NOW;
            }
            const PluginField &field = component->GetType()->fields[index];
            if (value == nullptr ||
                (field.kind == N2_FIELD_STRING && value->text.length > 0 && value->text.data == nullptr))
            {
                return N2_BAD_VALUE;
            }
            // Checked as a callback's write, then set through the editor's path, which clamps to the range
            const std::optional<PluginValue> taken = PluginValueFromCall(field, *value, value->text.data);
            if (!taken)
            {
                return N2_BAD_VALUE;
            }
            // Nothing may be thrown into the plugin
            try
            {
                const nlohmann::json values{{field.info.name, PluginValueToJson(field, *taken)}};
                // The editor's own check first (EditorServer's SetComponentValues): a read-only field is refused
                if (ValidateFieldValues(component->DescribeFields(), values))
                {
                    return N2_BAD_VALUE;
                }
                component->SetEditorFields(values, nullptr);
            }
            catch (...)
            {
                return N2_BAD_VALUE;
            }
            return N2_OK;
        }

        n2_world MakeWorld()
        {
            n2_world world{};
            world.struct_size = static_cast<std::uint32_t>(sizeof(n2_world));
            world.context = nullptr;
            world.get_name = &GetName;
            world.get_tag = &GetTag;
            world.get_active = &GetActive;
            world.set_active = &SetActive;
            world.get_parent = &GetParent;
            world.get_child_count = &GetChildCount;
            world.get_child = &GetChild;
            world.find_child = &FindChild;
            world.find_object = &FindObject;
            world.find_object_with_tag = &FindObjectWithTag;
            world.destroy = &Destroy;
            world.get_position = &GetPosition;
            world.set_position = &SetPosition;
            world.get_rotation = &GetRotation;
            world.set_rotation = &SetRotation;
            world.get_scale = &GetScale;
            world.set_scale = &SetScale;
            world.find_component = &FindComponent;
            world.get_field = &GetField;
            world.set_field = &SetField;
            return world;
        }
    }

    const n2_world &World()
    {
        static const n2_world world = MakeWorld();
        return world;
    }

    n2_object HandleOf(const GameObject &object)
    {
        // An object no shared pointer owns (one made on the stack) cannot be named: weak_from_this is empty
        if (object.weak_from_this().expired())
        {
            return 0;
        }
        return TheHandles().Of(object);
    }

    std::shared_ptr<GameObject> ObjectOf(const n2_object handle)
    {
        return TheHandles().Find(handle);
    }

    std::size_t HandleCountForTesting()
    {
        return TheHandles().Count();
    }

    WorldCallScope::WorldCallScope()
    {
        ++t_depth;
    }

    WorldCallScope::~WorldCallScope()
    {
        --t_depth;
    }

    void FlushWorldChanges()
    {
        if (t_depth > 0)
        {
            return;
        }
        // Taken first: applying one runs callbacks, which queue and flush their own
        while (!t_pendingActive.empty())
        {
            std::vector<std::pair<std::weak_ptr<GameObject>, bool>> pending;
            pending.swap(t_pendingActive);
            for (auto &[weak, active] : pending)
            {
                const GameObject::Ptr object = weak.lock();
                if (object && !object->IsTornDown())
                {
                    object->SetActive(active);
                }
            }
        }
    }
}
