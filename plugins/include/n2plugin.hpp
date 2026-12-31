/*
 * Component types for N2Engine written as C++ classes (docs/scripting-lua.html#native-cpp, issue #563). A layer over
 * n2plugin.h in this one header: a plugin that uses it still links nothing of the engine, and the C interface is what
 * crosses the boundary, so the plugin and the engine may be built with different compilers. C++20, with exceptions.
 *
 *   #include <n2plugin.hpp>
 *
 *   namespace mine
 *   {
 *       struct Turner final : n2::Component
 *       {
 *           static constexpr const char *Name = "Turner";      // the component type "mine.Turner"
 *
 *           double speed = 90.0;                               // the initial values are the fields' defaults
 *           double angle = 0.0;
 *
 *           static void Describe(n2::Fields<Turner> &fields)
 *           {
 *               fields.Add("speed", &Turner::speed).Range(0.0, 3600.0).Tooltip("Degrees a second");
 *               fields.Add("angle", &Turner::angle).Replicated();
 *           }
 *
 *           void OnUpdate(double deltaTime) { angle += speed * deltaTime; }
 *       };
 *   }
 *
 *   N2_PLUGIN_ENTRY(mine)
 *   {
 *       return n2::RegisterPlugin(host, info, error, error_capacity, "mine", "1.0",
 *                                 [](n2::Plugin &plugin) { plugin.Add<mine::Turner>(); });
 *   }
 *
 * The rules:
 *   - The engine owns the values of the fields. They are copied into the members before each callback and the changed ones
 *     back after it, so a member that is a field is only current inside a callback, and not in the constructor: use OnAttach.
 *   - A callback is a public member function with one of the names below. One with another signature does not compile; a
 *     private one is not seen.
 *   - An exception that leaves a callback is the callback's failure: the engine logs the first of each component and drops
 *     what it wrote to the fields. Changes made to other members stay.
 *   - Members that are not fields are the component's own. They are in rollback snapshots only through SaveState and
 *     LoadState (docs/netcode.html#component-state).
 *   - Everything here is for the engine's main thread, but for AnyThread, and Object's functions for the time a callback runs.
 *   - A plugin that is linked into a player (the web, iOS) shares one program with other plugins: keep its classes in a
 *     namespace of its own.
 *
 * The callbacks, all optional:
 *   OnAttach(), OnEnable(), OnDisable(), OnDestroy()
 *   OnUpdate(double), OnFixedUpdate(double), OnLateUpdate(double)          seconds
 *   OnCollisionEnter, OnCollisionStay, OnCollisionExit, OnTriggerEnter, OnTriggerStay, OnTriggerExit, and the same six
 *   with 2D at the end                                                     (const n2::Contact &)
 *   OnMouseEnter(), OnMouseExit(), OnMouseDown(), OnMouseUp(), OnMouseUpAsButton()
 *   SaveState(n2::StateWriter &) const with LoadState(n2::StateReader &), and std::uint64_t HashState() const
 *
 * Entities, for many simple things (docs/entities.html#plugins), are plain structs and functions over arrays of them, which
 * the engine calls on several threads at once: see EntityFields, Plugin::AddEntityComponent and Plugin::AddSystem.
 */
#ifndef N2PLUGIN_HPP
#define N2PLUGIN_HPP

#if (defined(_MSVC_LANG) ? _MSVC_LANG : __cplusplus) < 202002L
#error "n2plugin.hpp needs C++20 (n2plugin.h works from C)"
#endif

#include "n2plugin.h"

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace n2
{
    // ----- values -----

    struct Vector2
    {
        double x = 0.0, y = 0.0;
        friend constexpr bool operator==(const Vector2 &, const Vector2 &) = default;
        friend constexpr Vector2 operator+(const Vector2 &a, const Vector2 &b) { return {a.x + b.x, a.y + b.y}; }
        friend constexpr Vector2 operator-(const Vector2 &a, const Vector2 &b) { return {a.x - b.x, a.y - b.y}; }
        friend constexpr Vector2 operator*(const Vector2 &a, const double s) { return {a.x * s, a.y * s}; }
    };

    struct Vector3
    {
        double x = 0.0, y = 0.0, z = 0.0;
        friend constexpr bool operator==(const Vector3 &, const Vector3 &) = default;
        friend constexpr Vector3 operator+(const Vector3 &a, const Vector3 &b)
        {
            return {a.x + b.x, a.y + b.y, a.z + b.z};
        }
        friend constexpr Vector3 operator-(const Vector3 &a, const Vector3 &b)
        {
            return {a.x - b.x, a.y - b.y, a.z - b.z};
        }
        friend constexpr Vector3 operator*(const Vector3 &a, const double s) { return {a.x * s, a.y * s, a.z * s}; }
    };

    struct Vector4
    {
        double x = 0.0, y = 0.0, z = 0.0, w = 0.0;
        friend constexpr bool operator==(const Vector4 &, const Vector4 &) = default;
    };

    /// The identity unless told otherwise
    struct Quaternion
    {
        double x = 0.0, y = 0.0, z = 0.0, w = 1.0;
        friend constexpr bool operator==(const Quaternion &, const Quaternion &) = default;
    };

    /// White unless told otherwise
    struct Color
    {
        double r = 1.0, g = 1.0, b = 1.0, a = 1.0;
        friend constexpr bool operator==(const Color &, const Color &) = default;
    };

    /// What a function of this header throws when the engine refuses it. Left to leave a callback, it is that callback's
    /// failure.
    class Error : public std::runtime_error
    {
    public:
        Error(const int code, const std::string &message) : std::runtime_error(message), _code(code) {}
        /// The N2_* code (N2_GONE, N2_NO_TRANSFORM, ...), or -1 for a failure that has none
        [[nodiscard]] int Code() const noexcept { return _code; }

    private:
        int _code;
    };

    // ----- the member types a field can have -----

    /**
     * How a member type is a field: its kind, and its value from and to the engine's. Specialise it for a type of your
     * own that is equality comparable, such as your math library's vector:
     *
     *   template <> struct n2::FieldTraits<glm::vec3>
     *   {
     *       static constexpr std::uint32_t Kind = N2_FIELD_VECTOR3;
     *       static void Read(const n2_field_value &from, glm::vec3 &to);    // from.number[0..2]
     *       static void Write(const glm::vec3 &from, n2_field_value &to);
     *   };
     */
    template <typename T>
    struct FieldTraits;

    namespace detail
    {
        template <typename T>
        concept Integer = std::integral<T> && !std::same_as<T, bool> && !std::same_as<T, char> &&
                          !std::same_as<T, wchar_t> && !std::same_as<T, char8_t> && !std::same_as<T, char16_t> &&
                          !std::same_as<T, char32_t>;
        template <typename T>
        concept Real = std::same_as<T, float> || std::same_as<T, double>;
    }

    template <>
    struct FieldTraits<bool>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_BOOL;
        static void Read(const n2_field_value &from, bool &to) { to = from.integer != 0; }
        static void Write(const bool &from, n2_field_value &to) { to.integer = from ? 1 : 0; }
    };

    /// An integer smaller than the field's 64 bits is given the nearest value it can hold
    template <detail::Integer T>
    struct FieldTraits<T>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_INT;
        static void Read(const n2_field_value &from, T &to) { to = Clamped<T>(from.integer); }
        static void Write(const T &from, n2_field_value &to) { to.integer = Clamped<std::int64_t>(from); }

    private:
        template <typename To, typename From>
        static To Clamped(const From value)
        {
            if (std::cmp_less(value, std::numeric_limits<To>::min()))
            {
                return std::numeric_limits<To>::min();
            }
            if (std::cmp_greater(value, std::numeric_limits<To>::max()))
            {
                return std::numeric_limits<To>::max();
            }
            return static_cast<To>(value);
        }
    };

    template <detail::Real T>
    struct FieldTraits<T>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_FLOAT;
        static void Read(const n2_field_value &from, T &to) { to = static_cast<T>(from.number[0]); }
        static void Write(const T &from, n2_field_value &to) { to.number[0] = static_cast<double>(from); }
    };

    /// An enum whose values are 0, 1, 2, ...: the indexes of the field's Options
    template <typename T>
        requires std::is_enum_v<T>
    struct FieldTraits<T>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_ENUM;
        static void Read(const n2_field_value &from, T &to)
        {
            to = static_cast<T>(static_cast<std::underlying_type_t<T>>(from.integer));
        }
        static void Write(const T &from, n2_field_value &to)
        {
            to.integer = static_cast<std::int64_t>(static_cast<std::underlying_type_t<T>>(from));
        }
    };

    template <>
    struct FieldTraits<Vector2>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_VECTOR2;
        static void Read(const n2_field_value &from, Vector2 &to) { to = {from.number[0], from.number[1]}; }
        static void Write(const Vector2 &from, n2_field_value &to)
        {
            to.number[0] = from.x;
            to.number[1] = from.y;
        }
    };

    template <>
    struct FieldTraits<Vector3>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_VECTOR3;
        static void Read(const n2_field_value &from, Vector3 &to)
        {
            to = {from.number[0], from.number[1], from.number[2]};
        }
        static void Write(const Vector3 &from, n2_field_value &to)
        {
            to.number[0] = from.x;
            to.number[1] = from.y;
            to.number[2] = from.z;
        }
    };

    namespace detail
    {
        template <typename T, std::uint32_t FieldKind>
        struct FourNumbers
        {
            static constexpr std::uint32_t Kind = FieldKind;
            static void Read(const n2_field_value &from, T &to)
            {
                to = {from.number[0], from.number[1], from.number[2], from.number[3]};
            }
            static void Write(const T &from, n2_field_value &to)
            {
                const auto &[first, second, third, fourth] = from;
                to.number[0] = first;
                to.number[1] = second;
                to.number[2] = third;
                to.number[3] = fourth;
            }
        };
    }

    template <>
    struct FieldTraits<Vector4> : detail::FourNumbers<Vector4, N2_FIELD_VECTOR4>
    {
    };
    template <>
    struct FieldTraits<Quaternion> : detail::FourNumbers<Quaternion, N2_FIELD_QUATERNION>
    {
    };
    template <>
    struct FieldTraits<Color> : detail::FourNumbers<Color, N2_FIELD_COLOR>
    {
    };

    /// A string is a field too, handled apart: its bytes are in the engine's buffer
    template <typename T>
    concept FieldType = std::same_as<T, std::string> || requires(T &value, n2_field_value &raw) {
        { FieldTraits<T>::Kind } -> std::convertible_to<std::uint32_t>;
        FieldTraits<T>::Read(raw, value);
        FieldTraits<T>::Write(value, raw);
        { value == value } -> std::convertible_to<bool>;
    };

    // ----- the engine's tables -----

    namespace detail
    {
        /// The tables of the plugin that is running: set at each entry, as plugins linked into one program share these.
        /// Both stay valid until the process ends.
        inline const n2_host *host = nullptr;
        inline const n2_world *world = nullptr;
        /// The table T was registered with
        template <typename T>
        inline const n2_host *hostOf = nullptr;

        inline int Fail(char *error, const std::uint32_t capacity, const char *message) noexcept
        {
            if (error != nullptr && capacity != 0)
            {
                std::snprintf(error, capacity, "%s", message);
            }
            return 1;
        }

        [[noreturn]] inline void Refused(const int code, const char *what)
        {
            const char *why = "refused";
            switch (code)
            {
            case N2_GONE:
                why = "the object or component is gone";
                break;
            case N2_NO_TRANSFORM:
                why = "the object has no transform";
                break;
            case N2_NO_FIELD:
                why = "the component has no such field";
                break;
            case N2_BAD_VALUE:
                why = "the value or index cannot be used";
                break;
            case N2_NOT_NOW:
                why = "this can only be asked during a callback, on the engine's thread";
                break;
            case N2_NO_BODY:
                why = "the object has no such body (Rigidbody or Rigidbody2D)";
                break;
            case N2_NO_ACTION:
                why = "there is no input action of that name";
                break;
            case N2_REFUSED:
                why = "the engine refused it, and its log says why";
                break;
            default:
                break;
            }
            throw Error(code, std::string(what) + ": " + why);
        }

        inline void Check(const int code, const char *what)
        {
            if (code != N2_OK)
            {
                Refused(code, what);
            }
        }

        inline const n2_world &World(const char *what)
        {
            if (world == nullptr)
            {
                Refused(N2_NOT_NOW, what);
            }
            return *world;
        }

        /// The table, when it has everything up to its last function so far. What came together is in it together.
        inline const n2_world &NewerWorld(const char *what)
        {
            const n2_world &table = World(what);
            if (table.struct_size < offsetof(n2_world, get_action) + sizeof(table.get_action))
            {
                throw Error(-1, std::string(what) + ": the engine is older than this function");
            }
            return table;
        }

        /// The table, when it has the entities and crowds
        inline const n2_world &EntityWorld(const char *what)
        {
            const n2_world &table = World(what);
            if (table.struct_size < offsetof(n2_world, raycast_entities) + sizeof(table.raycast_entities))
            {
                throw Error(-1, std::string(what) + ": the engine is older than this function");
            }
            return table;
        }

        /// A text the engine copies out: `get(buffer, capacity, length)` returns its code
        template <typename Get>
        std::string CopiedText(const Get &get, const char *what)
        {
            char small[128];
            std::uint32_t length = 0;
            Check(get(small, static_cast<std::uint32_t>(sizeof(small)), &length), what);
            if (length < sizeof(small))
            {
                return std::string(small, length);
            }
            std::string text(static_cast<std::size_t>(length) + 1, '\0');
            Check(get(text.data(), length + 1, &length), what);
            text.resize(length);
            return text;
        }
    }

    /// Writes "Plugin <name>: <text>" to the engine's log (N2_LOG_INFO, N2_LOG_WARN or N2_LOG_ERROR)
    inline void Log(const std::int32_t level, const std::string &text)
    {
        if (detail::host != nullptr)
        {
            detail::host->log(detail::host->context, level, text.c_str());
        }
    }

    /// What the game set for this plugin and this platform (n2_host.get_setting; docs/scripting-lua.html#native-plugins-settings);
    /// nothing when it is not set, or when the engine is older than the function
    inline std::optional<std::string> Setting(const char *key)
    {
        if (detail::host == nullptr || (detail::host->engine_features & N2_FEATURE_SETTINGS) == 0)
        {
            return std::nullopt;
        }
        const char *value = detail::host->get_setting(detail::host->context, key);
        return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
    }

    /// The app's own objects on Android and iOS (n2_platform); nothing elsewhere. Ask each time and keep nothing of it.
    inline std::optional<n2_platform> Platform()
    {
        n2_platform platform;
        std::memset(&platform, 0, sizeof(platform));
        platform.struct_size = static_cast<std::uint32_t>(sizeof(platform));
        if (detail::host == nullptr || (detail::host->engine_features & N2_FEATURE_PLATFORM) == 0 ||
            detail::host->get_platform(detail::host->context, &platform) != 0)
        {
            return std::nullopt;
        }
        return platform;
    }

    /**
     * Times the rest of a block for the profiler (docs/profiler.html#plugins); nothing on an engine without its recorder.
     * Any thread. `name` is a literal, looked up at the first use:
     *
     *     static n2::ProfileName name("Find path");
     *     const n2::ProfileScope scope(name);
     */
    class ProfileName
    {
    public:
        explicit ProfileName(const char *name) noexcept
            : _id(detail::host != nullptr && (detail::host->engine_features & N2_FEATURE_PROFILER) != 0
                      ? detail::host->profile_name(detail::host->context, name)
                      : 0)
        {
        }
        [[nodiscard]] std::uint32_t Id() const noexcept { return _id; }

    private:
        std::uint32_t _id;
    };
    class ProfileScope
    {
    public:
        explicit ProfileScope(const ProfileName &name) noexcept : _open(name.Id() != 0)
        {
            if (_open)
            {
                detail::host->profile_begin(detail::host->context, name.Id());
            }
        }
        ~ProfileScope()
        {
            if (_open)
            {
                detail::host->profile_end(detail::host->context);
            }
        }
        ProfileScope(const ProfileScope &) = delete;
        ProfileScope &operator=(const ProfileScope &) = delete;

    private:
        bool _open;
    };
    /// A number for this frame, on the main thread
    inline void ProfileCounter(const ProfileName &name, const double value) noexcept
    {
        if (name.Id() != 0)
        {
            detail::host->profile_counter(detail::host->context, name.Id(), value);
        }
    }

    /**
     * What a plugin may do on any thread, also one of an SDK (docs/scripting-lua.html#native-plugins-events). Made by
     * Plugin::ForAnyThread; copy it, and keep it as long as you like. It is for one plugin, where Log above goes by the
     * plugin that is running on the engine's thread.
     */
    class AnyThread
    {
    public:
        explicit AnyThread(const n2_host &host) noexcept : _host(&host) {}

        /// Hands scripts an event: Plugins.Get(plugin):On(name, function(data) ... end). The data is copied. False when it is
        /// refused (n2_host.post_event says when), or when the engine is older than the function.
        bool Post(const char *name, const std::string_view data = {}) const noexcept
        {
            return (_host->engine_features & N2_FEATURE_POST_EVENT) != 0 && data.size() <= std::numeric_limits<std::uint32_t>::max() &&
                   _host->post_event(_host->context, name, data.data(), static_cast<std::uint32_t>(data.size())) == 0;
        }

        /// As Log above. On an engine without N2_FEATURE_POST_EVENT, from the engine's thread only.
        void Log(const std::int32_t level, const char *text) const noexcept { _host->log(_host->context, level, text); }

    private:
        const n2_host *_host;
    };

    enum class Space : std::uint32_t
    {
        Local = N2_SPACE_LOCAL, ///< relative to the parent (the world's for a root object)
        World = N2_SPACE_WORLD,
    };

    class Object;

    /**
     * A component, a plugin's or the engine's own, named by a handle that can be kept: every use checks it, and throws an
     * Error (N2_GONE) once the component is gone. Empty when nothing was found.
     */
    class ComponentRef
    {
    public:
        constexpr ComponentRef() = default;
        explicit constexpr ComponentRef(const n2_component_handle handle) : _handle(handle) {}

        [[nodiscard]] explicit constexpr operator bool() const { return _handle != 0; }
        [[nodiscard]] constexpr n2_component_handle Handle() const { return _handle; }

        friend constexpr bool operator==(const ComponentRef &, const ComponentRef &) = default;

        /// Its type's name, as a scene saves it: "Rigidbody", "n2samplecpp.Follower"
        [[nodiscard]] std::string Type() const
        {
            const n2_world &world = detail::NewerWorld("Type");
            return detail::CopiedText([&](char *buffer, const std::uint32_t capacity, std::uint32_t *length)
                                      { return world.get_component_type(world.context, _handle, buffer, capacity, length); },
                                      "Type");
        }
        [[nodiscard]] inline Object Owner() const;
        /// Its own active flag, the tick beside it in the inspector. A change calls no OnEnable or OnDisable.
        [[nodiscard]] bool IsActive() const
        {
            const n2_world &world = detail::NewerWorld("IsActive");
            std::int32_t active = 0;
            detail::Check(world.get_component_active(world.context, _handle, &active), "IsActive");
            return active != 0;
        }
        /// Takes effect when the callback returns
        void SetActive(const bool active) const
        {
            const n2_world &world = detail::NewerWorld("SetActive");
            detail::Check(world.set_component_active(world.context, _handle, active ? 1 : 0), "SetActive");
        }

        /// A field that refers to an object, or to a component; an empty one when it refers to none
        [[nodiscard]] inline Object GetObjectField(const char *field) const;
        inline void SetObjectField(const char *field, const Object &value) const;
        [[nodiscard]] ComponentRef GetComponentField(const char *field) const
        {
            return ComponentRef(static_cast<n2_component_handle>(GetHandle(field, N2_FIELD_COMPONENT)));
        }
        void SetComponentField(const char *field, const ComponentRef &value) const
        {
            SetHandle(field, N2_FIELD_COMPONENT, value.Handle());
        }

        /// The field's value. T is a type a member could have for it: a double or float for a FLOAT, and so on. An INT can
        /// be read as a double too (a script's `health = 100` is one). Another kind is an Error (N2_BAD_VALUE). A std::string also reads an ENUM as its option's name, an asset as its UUID
        /// (empty for none), and a list or anything else as the JSON a scene saves for it.
        template <FieldType T>
        [[nodiscard]] T Get(const char *field) const
        {
            const n2_world &world = Table();
            n2_field_value value;
            std::memset(&value, 0, sizeof(value));
            std::uint32_t kind = 0;
            detail::Check(world.get_field(world.context, _handle, field, &kind, &value), field);
            T result{};
            if constexpr (std::same_as<T, std::string>)
            {
                if (kind == N2_FIELD_ENUM && HasOptions(world))
                {
                    return Option(world, field, static_cast<std::uint32_t>(value.integer));
                }
                RequireText(kind, field);
                // The first call gave only the length
                result.resize(value.text.length);
                if (!result.empty())
                {
                    value.text.data = result.data();
                    value.text.capacity = static_cast<std::uint32_t>(result.size());
                    detail::Check(world.get_field(world.context, _handle, field, &kind, &value), field);
                }
            }
            else
            {
                if constexpr (detail::Real<T>)
                {
                    if (kind == N2_FIELD_INT)
                    {
                        return static_cast<T>(value.integer);
                    }
                }
                RequireKind(kind, FieldTraits<T>::Kind, field);
                FieldTraits<T>::Read(value, result);
            }
            return result;
        }

        /// Sets the field as the editor does: clamped to its range; a read-only field, a value it cannot take or another
        /// kind of value is an Error (N2_BAD_VALUE), but a FLOAT takes a whole number. A std::string is taken as Get gives it, and an asset by its res:// path
        /// too. The physics and audio components pass the change on at once to a body or sound that is running.
        template <FieldType T>
        void Set(const char *field, const T &value) const
        {
            const n2_world &world = Table();
            n2_field_value raw;
            std::memset(&raw, 0, sizeof(raw));
            std::uint32_t kind = 0;
            detail::Check(world.get_field(world.context, _handle, field, &kind, &raw), field);
            if constexpr (std::same_as<T, std::string>)
            {
                if (kind == N2_FIELD_ENUM && HasOptions(world))
                {
                    raw.integer = IndexOf(world, field, value);
                    detail::Check(world.set_field(world.context, _handle, field, &raw), field);
                    return;
                }
                RequireText(kind, field);
                std::string copy = value; // the table takes a pointer to non-const bytes
                raw.text.data = copy.data();
                raw.text.length = static_cast<std::uint32_t>(copy.size());
                raw.text.capacity = raw.text.length;
                detail::Check(world.set_field(world.context, _handle, field, &raw), field);
            }
            else
            {
                if constexpr (detail::Integer<T>)
                {
                    if (kind == N2_FIELD_FLOAT)
                    {
                        raw.number[0] = static_cast<double>(value);
                        detail::Check(world.set_field(world.context, _handle, field, &raw), field);
                        return;
                    }
                }
                RequireKind(kind, FieldTraits<T>::Kind, field);
                FieldTraits<T>::Write(value, raw);
                detail::Check(world.set_field(world.context, _handle, field, &raw), field);
            }
        }

    private:
        static const n2_world &Table()
        {
            const n2_world &world = detail::World("a component's fields");
            if (world.struct_size < offsetof(n2_world, set_field) + sizeof(world.set_field))
            {
                throw Error(-1, "the engine is older than access to another component's fields");
            }
            return world;
        }

        static void RequireKind(const std::uint32_t kind, const std::uint32_t wanted, const char *field)
        {
            if (kind != wanted)
            {
                throw Error(N2_BAD_VALUE, std::string(field) + ": the field is of another kind than the type asked for");
            }
        }

        static void RequireText(const std::uint32_t kind, const char *field)
        {
            if (kind != N2_FIELD_ASSET && kind != N2_FIELD_JSON)
            {
                RequireKind(kind, N2_FIELD_STRING, field);
            }
        }

        static bool HasOptions(const n2_world &world)
        {
            return world.struct_size >= offsetof(n2_world, get_field_option) + sizeof(world.get_field_option);
        }

        std::string Option(const n2_world &world, const char *field, const std::uint32_t index) const
        {
            return detail::CopiedText([&](char *buffer, const std::uint32_t capacity, std::uint32_t *length)
                                      { return world.get_field_option(world.context, _handle, field, index, buffer, capacity,
                                                                      length); },
                                      field);
        }

        std::int64_t IndexOf(const n2_world &world, const char *field, const std::string &option) const
        {
            // An index past the last option throws N2_BAD_VALUE: there is none of that name
            std::uint32_t index = 0;
            while (Option(world, field, index) != option)
            {
                ++index;
            }
            return index;
        }

        std::uint64_t GetHandle(const char *field, const std::uint32_t wanted) const
        {
            const n2_world &world = Table();
            n2_field_value value;
            std::memset(&value, 0, sizeof(value));
            std::uint32_t kind = 0;
            detail::Check(world.get_field(world.context, _handle, field, &kind, &value), field);
            RequireKind(kind, wanted, field);
            return static_cast<std::uint64_t>(value.integer);
        }

        void SetHandle(const char *field, const std::uint32_t wanted, const std::uint64_t handle) const
        {
            static_cast<void>(GetHandle(field, wanted)); // of this kind, or an Error
            const n2_world &world = Table();
            n2_field_value value;
            std::memset(&value, 0, sizeof(value));
            value.integer = static_cast<std::int64_t>(handle);
            detail::Check(world.set_field(world.context, _handle, field, &value), field);
        }

        friend class Object;
        n2_component_handle _handle = 0;
    };

    /**
     * An object of the scene, named by a handle that can be kept across callbacks. Its functions ask the engine, so they
     * work only while a callback runs, and throw an Error when the engine refuses: N2_GONE once the object is destroyed
     * (ask IsAlive first when that can happen), N2_NO_TRANSFORM for a transform it does not have.
     */
    class Object
    {
    public:
        constexpr Object() = default;
        explicit constexpr Object(const n2_object handle) : _handle(handle) {}

        /// Whether it names an object at all (a find that found none gives an empty one). See IsAlive.
        [[nodiscard]] explicit constexpr operator bool() const { return _handle != 0; }
        [[nodiscard]] constexpr n2_object Handle() const { return _handle; }
        friend constexpr bool operator==(const Object &, const Object &) = default;

        /// Whether the object is still there
        [[nodiscard]] bool IsAlive() const
        {
            const n2_world &world = detail::World("IsAlive");
            const int code = world.get_active(world.context, _handle, nullptr, nullptr);
            if (code != N2_GONE)
            {
                detail::Check(code, "IsAlive");
            }
            return code == N2_OK;
        }

        [[nodiscard]] std::string Name() const { return Text(detail::World("Name").get_name, "Name"); }
        [[nodiscard]] std::string Tag() const { return Text(detail::World("Tag").get_tag, "Tag"); }

        /// The object's own active flag
        [[nodiscard]] bool IsActive() const { return ActiveFlags().first; }
        /// Whether it and all its parents are active
        [[nodiscard]] bool IsActiveInHierarchy() const { return ActiveFlags().second; }
        /// Takes effect when the callback returns
        void SetActive(const bool active) const
        {
            const n2_world &world = detail::World("SetActive");
            detail::Check(world.set_active(world.context, _handle, active ? 1 : 0), "SetActive");
        }
        /// Destroys it with its children at the end of the frame
        void Destroy() const
        {
            const n2_world &world = detail::World("Destroy");
            detail::Check(world.destroy(world.context, _handle), "Destroy");
        }

        /// Empty for a root object
        [[nodiscard]] Object Parent() const
        {
            const n2_world &world = detail::World("Parent");
            n2_object parent = 0;
            detail::Check(world.get_parent(world.context, _handle, &parent), "Parent");
            return Object(parent);
        }
        [[nodiscard]] std::uint32_t ChildCount() const
        {
            const n2_world &world = detail::World("ChildCount");
            std::uint32_t count = 0;
            detail::Check(world.get_child_count(world.context, _handle, &count), "ChildCount");
            return count;
        }
        [[nodiscard]] Object Child(const std::uint32_t index) const
        {
            const n2_world &world = detail::World("Child");
            n2_object child = 0;
            detail::Check(world.get_child(world.context, _handle, index, &child), "Child");
            return Object(child);
        }
        /// The first child of that name; with `recursive`, failing that, the first found among their descendants. Empty
        /// when there is none.
        [[nodiscard]] Object FindChild(const std::string &name, const bool recursive = false) const
        {
            const n2_world &world = detail::World("FindChild");
            n2_object child = 0;
            detail::Check(world.find_child(world.context, _handle, name.c_str(), recursive ? 1 : 0, &child), "FindChild");
            return Object(child);
        }
        /// The first object of that name in this object's scene, or an empty one
        [[nodiscard]] Object FindInScene(const std::string &name) const
        {
            const n2_world &world = detail::World("FindInScene");
            n2_object found = 0;
            detail::Check(world.find_object(world.context, _handle, name.c_str(), &found), "FindInScene");
            return Object(found);
        }
        /// The first object with that tag in this object's scene, or an empty one
        [[nodiscard]] Object FindInSceneWithTag(const std::string &tag) const
        {
            const n2_world &world = detail::World("FindInSceneWithTag");
            n2_object found = 0;
            detail::Check(world.find_object_with_tag(world.context, _handle, tag.c_str(), &found), "FindInSceneWithTag");
            return Object(found);
        }

        [[nodiscard]] bool HasTransform() const
        {
            const n2_world &world = detail::World("HasTransform");
            double xyz[3];
            const int code = world.get_position(world.context, _handle, N2_SPACE_LOCAL, xyz);
            if (code != N2_NO_TRANSFORM)
            {
                detail::Check(code, "HasTransform");
            }
            return code == N2_OK;
        }
        [[nodiscard]] Vector3 Position(const Space space = Space::World) const
        {
            return Read3(detail::World("Position").get_position, space, "Position");
        }
        void SetPosition(const Vector3 &position, const Space space = Space::World) const
        {
            Write3(detail::World("SetPosition").set_position, space, position, "SetPosition");
        }
        [[nodiscard]] Vector3 Scale(const Space space = Space::World) const
        {
            return Read3(detail::World("Scale").get_scale, space, "Scale");
        }
        void SetScale(const Vector3 &scale, const Space space = Space::World) const
        {
            Write3(detail::World("SetScale").set_scale, space, scale, "SetScale");
        }
        [[nodiscard]] Quaternion Rotation(const Space space = Space::World) const
        {
            const n2_world &world = detail::World("Rotation");
            double xyzw[4] = {0.0, 0.0, 0.0, 1.0};
            detail::Check(world.get_rotation(world.context, _handle, static_cast<std::uint32_t>(space), xyzw), "Rotation");
            return {xyzw[0], xyzw[1], xyzw[2], xyzw[3]};
        }
        /// Normalised by the engine
        void SetRotation(const Quaternion &rotation, const Space space = Space::World) const
        {
            const n2_world &world = detail::World("SetRotation");
            const double xyzw[4] = {rotation.x, rotation.y, rotation.z, rotation.w};
            detail::Check(world.set_rotation(world.context, _handle, static_cast<std::uint32_t>(space), xyzw), "SetRotation");
        }

        /// The object's first component of that type, or an empty one: "<plugin>.<component>" for a plugin's, and the
        /// engine's own by the name a scene saves ("Rigidbody", "Light", "LuaComponent")
        [[nodiscard]] ComponentRef FindComponent(const char *typeName) const
        {
            const n2_world &world = ComponentRef::Table();
            n2_component_handle found = 0;
            detail::Check(world.find_component(world.context, _handle, typeName, &found), "FindComponent");
            return ComponentRef(found);
        }
        /// Every component, in the inspector's order
        [[nodiscard]] std::vector<ComponentRef> Components() const
        {
            const n2_world &world = detail::NewerWorld("Components");
            std::vector<ComponentRef> components;
            n2_component_handle found = 0;
            int code = N2_OK;
            while ((code = world.get_component_at(world.context, _handle, static_cast<std::uint32_t>(components.size()),
                                                  &found)) == N2_OK)
            {
                components.emplace_back(found);
            }
            if (code != N2_BAD_VALUE) // the end of the list
            {
                detail::Check(code, "Components");
            }
            return components;
        }
        /// Adds a component, a plugin's or the engine's. None of its callbacks runs before this one is over, so its fields
        /// can be set first. An unknown type, or a second one of a type an object can have once, is an Error (N2_REFUSED).
        ComponentRef AddComponent(const char *typeName) const
        {
            const n2_world &world = detail::NewerWorld("AddComponent");
            n2_component_handle added = 0;
            detail::Check(world.add_component(world.context, _handle, typeName, &added), "AddComponent");
            return ComponentRef(added);
        }

        // ----- making objects -----

        /// A new object with a transform, at the root of this object's scene
        Object CreateInScene(const std::string &name) const { return Create(0, name); }
        /// A new object with a transform, this one's last child, at its place
        Object CreateChild(const std::string &name) const { return Create(_handle, name); }
        /// A copy of a prefab (its res:// path or UUID) at the root of this object's scene, at the prefab's own place or
        /// at the one given in world space. Its components start after this callback. An Error (N2_REFUSED) when there is
        /// no such prefab; the log says why.
        Object Spawn(const std::string &prefab) const { return Instantiate(0, prefab, nullptr, nullptr); }
        Object Spawn(const std::string &prefab, const Vector3 &position) const
        {
            return Instantiate(0, prefab, &position, nullptr);
        }
        Object Spawn(const std::string &prefab, const Vector3 &position, const Quaternion &rotation) const
        {
            return Instantiate(0, prefab, &position, &rotation);
        }
        /// The same as this object's last child, at the prefab's own place under it
        Object SpawnChild(const std::string &prefab) const { return Instantiate(_handle, prefab, nullptr, nullptr); }

        /// Moves it under `parent` when the callback returns (an empty one: makes it a root). It stays where it is in the
        /// world, or with keepWorld false keeps its local transform.
        void SetParent(const Object &parent, const bool keepWorld = true) const
        {
            const n2_world &world = detail::NewerWorld("SetParent");
            detail::Check(world.set_parent(world.context, _handle, parent._handle, keepWorld ? 1 : 0), "SetParent");
        }
        void SetName(const std::string &name) const
        {
            const n2_world &world = detail::NewerWorld("SetName");
            detail::Check(world.set_name(world.context, _handle, name.c_str()), "SetName");
        }
        void SetTag(const std::string &tag) const
        {
            const n2_world &world = detail::NewerWorld("SetTag");
            detail::Check(world.set_tag(world.context, _handle, tag.c_str()), "SetTag");
        }
        [[nodiscard]] int Layer() const
        {
            const n2_world &world = detail::NewerWorld("Layer");
            std::int32_t layer = 0;
            detail::Check(world.get_layer(world.context, _handle, &layer), "Layer");
            return layer;
        }
        void SetLayer(const int layer, const bool recursive = false) const
        {
            const n2_world &world = detail::NewerWorld("SetLayer");
            detail::Check(world.set_layer(world.context, _handle, layer, recursive ? 1 : 0), "SetLayer");
        }

        // ----- its body: a Rigidbody, or with 2D in the name a Rigidbody2D. Without one, an Error (N2_NO_BODY). -----

        /// Over the next step: for a push that lasts, call it every OnFixedUpdate
        void AddForce(const Vector3 &force) const { Push(N2_PHYSICS_3D, N2_PUSH_FORCE, force); }
        /// At once: a jump, a hit
        void AddImpulse(const Vector3 &impulse) const { Push(N2_PHYSICS_3D, N2_PUSH_IMPULSE, impulse); }
        /// Units a second
        [[nodiscard]] Vector3 Velocity() const { return Moving(N2_PHYSICS_3D).first; }
        void SetVelocity(const Vector3 &velocity) const { Move(N2_PHYSICS_3D, &velocity, nullptr); }
        /// Radians a second, about the world's axes
        [[nodiscard]] Vector3 AngularVelocity() const { return Moving(N2_PHYSICS_3D).second; }
        void SetAngularVelocity(const Vector3 &velocity) const { Move(N2_PHYSICS_3D, nullptr, &velocity); }

        void AddForce2D(const Vector2 &force) const { Push(N2_PHYSICS_2D, N2_PUSH_FORCE, {force.x, force.y, 0.0}); }
        void AddImpulse2D(const Vector2 &impulse) const
        {
            Push(N2_PHYSICS_2D, N2_PUSH_IMPULSE, {impulse.x, impulse.y, 0.0});
        }
        /// Counter-clockwise
        void AddTorque2D(const double torque) const { Push(N2_PHYSICS_2D, N2_PUSH_TORQUE, {0.0, 0.0, torque}); }
        void AddAngularImpulse2D(const double impulse) const
        {
            Push(N2_PHYSICS_2D, N2_PUSH_ANGULAR_IMPULSE, {0.0, 0.0, impulse});
        }
        [[nodiscard]] Vector2 Velocity2D() const
        {
            const Vector3 velocity = Moving(N2_PHYSICS_2D).first;
            return {velocity.x, velocity.y};
        }
        void SetVelocity2D(const Vector2 &velocity) const
        {
            const Vector3 value{velocity.x, velocity.y, 0.0};
            Move(N2_PHYSICS_2D, &value, nullptr);
        }
        /// Radians a second, counter-clockwise
        [[nodiscard]] double AngularVelocity2D() const { return Moving(N2_PHYSICS_2D).second.z; }
        void SetAngularVelocity2D(const double velocity) const
        {
            const Vector3 value{0.0, 0.0, velocity};
            Move(N2_PHYSICS_2D, nullptr, &value);
        }

    private:
        Object Create(const n2_object parent, const std::string &name) const
        {
            const n2_world &world = detail::NewerWorld("Create");
            n2_object created = 0;
            detail::Check(world.create_object(world.context, _handle, parent, name.c_str(), &created), "Create");
            return Object(created);
        }

        Object Instantiate(const n2_object parent, const std::string &prefab, const Vector3 *position,
                           const Quaternion *rotation) const
        {
            const n2_world &world = detail::NewerWorld("Spawn");
            double xyz[3] = {0.0, 0.0, 0.0};
            double xyzw[4] = {0.0, 0.0, 0.0, 1.0};
            if (position != nullptr)
            {
                xyz[0] = position->x;
                xyz[1] = position->y;
                xyz[2] = position->z;
            }
            if (rotation != nullptr)
            {
                xyzw[0] = rotation->x;
                xyzw[1] = rotation->y;
                xyzw[2] = rotation->z;
                xyzw[3] = rotation->w;
            }
            n2_object created = 0;
            detail::Check(world.instantiate_prefab(world.context, _handle, parent, prefab.c_str(),
                                                   position != nullptr ? xyz : nullptr,
                                                   rotation != nullptr ? xyzw : nullptr, &created),
                          "Spawn");
            return Object(created);
        }

        void Push(const std::uint32_t dimensions, const std::uint32_t push, const Vector3 &value) const
        {
            const n2_world &world = detail::NewerWorld("a push");
            const double xyz[3] = {value.x, value.y, value.z};
            detail::Check(world.push_body(world.context, _handle, dimensions, push, xyz), "a push");
        }

        std::pair<Vector3, Vector3> Moving(const std::uint32_t dimensions) const
        {
            const n2_world &world = detail::NewerWorld("a velocity");
            double linear[3] = {0.0, 0.0, 0.0};
            double angular[3] = {0.0, 0.0, 0.0};
            detail::Check(world.get_velocity(world.context, _handle, dimensions, linear, angular), "a velocity");
            return {{linear[0], linear[1], linear[2]}, {angular[0], angular[1], angular[2]}};
        }

        void Move(const std::uint32_t dimensions, const Vector3 *linear, const Vector3 *angular) const
        {
            const n2_world &world = detail::NewerWorld("a velocity");
            const Vector3 &value = linear != nullptr ? *linear : *angular;
            const double xyz[3] = {value.x, value.y, value.z};
            detail::Check(world.set_velocity(world.context, _handle, dimensions, linear != nullptr ? xyz : nullptr,
                                             angular != nullptr ? xyz : nullptr),
                          "a velocity");
        }

        std::string Text(int (*get)(void *, n2_object, char *, std::uint32_t, std::uint32_t *), const char *what) const
        {
            void *context = detail::World(what).context;
            return detail::CopiedText([&](char *buffer, const std::uint32_t capacity, std::uint32_t *length)
                                      { return get(context, _handle, buffer, capacity, length); },
                                      what);
        }

        std::pair<bool, bool> ActiveFlags() const
        {
            const n2_world &world = detail::World("IsActive");
            std::int32_t self = 0;
            std::int32_t inHierarchy = 0;
            detail::Check(world.get_active(world.context, _handle, &self, &inHierarchy), "IsActive");
            return {self != 0, inHierarchy != 0};
        }

        Vector3 Read3(int (*get)(void *, n2_object, std::uint32_t, double *), const Space space, const char *what) const
        {
            double xyz[3] = {0.0, 0.0, 0.0};
            detail::Check(get(detail::World(what).context, _handle, static_cast<std::uint32_t>(space), xyz), what);
            return {xyz[0], xyz[1], xyz[2]};
        }

        void Write3(int (*set)(void *, n2_object, std::uint32_t, const double *), const Space space, const Vector3 &value,
                    const char *what) const
        {
            const double xyz[3] = {value.x, value.y, value.z};
            detail::Check(set(detail::World(what).context, _handle, static_cast<std::uint32_t>(space), xyz), what);
        }

        n2_object _handle = 0;
    };

    inline Object ComponentRef::Owner() const
    {
        const n2_world &world = detail::NewerWorld("Owner");
        n2_object owner = 0;
        detail::Check(world.get_component_object(world.context, _handle, &owner), "Owner");
        return Object(owner);
    }

    inline Object ComponentRef::GetObjectField(const char *field) const
    {
        return Object(static_cast<n2_object>(GetHandle(field, N2_FIELD_OBJECT)));
    }

    inline void ComponentRef::SetObjectField(const char *field, const Object &value) const
    {
        SetHandle(field, N2_FIELD_OBJECT, value.Handle());
    }

    // ----- physics queries -----

    /// The bit of a layer by its name, for QueryOptions::layers (or several of them). An unknown name is an Error.
    [[nodiscard]] inline std::uint32_t LayerMask(const std::initializer_list<const char *> names)
    {
        const n2_world &world = detail::NewerWorld("LayerMask");
        std::uint32_t mask = 0;
        for (const char *name : names)
        {
            std::uint32_t one = 0;
            detail::Check(world.get_layer_mask(world.context, name, &one), name);
            mask |= one;
        }
        return mask;
    }

    struct QueryOptions
    {
        double maxDistance = 0.0;   ///< of a cast; 0 for no limit
        std::uint32_t layers = 0;   ///< LayerMask({...}); 0 for every layer but Ignore Raycast
        bool ignoreTriggers = false; ///< not for a 3D SphereCast
    };

    /// One collider a query found. An overlap gives its object and collider only.
    struct Hit
    {
        Object object;
        ComponentRef collider;
        Vector3 point;
        Vector3 normal;
        double distance = 0.0; ///< 0 for a start inside the collider
    };

    namespace detail
    {
        inline n2_query MakeQuery(const std::uint32_t dimensions, const std::uint32_t shape, const QueryOptions &options)
        {
            n2_query query;
            std::memset(&query, 0, sizeof(query));
            query.struct_size = static_cast<std::uint32_t>(sizeof(n2_query));
            query.hit_size = static_cast<std::uint32_t>(sizeof(n2_hit));
            query.dimensions = dimensions;
            query.shape = shape;
            query.flags = options.ignoreTriggers ? N2_QUERY_IGNORE_TRIGGERS : 0u;
            query.layer_mask = options.layers;
            query.max_distance = options.maxDistance;
            return query;
        }

        inline void Put(double (&to)[3], const Vector3 &from)
        {
            to[0] = from.x;
            to[1] = from.y;
            to[2] = from.z;
        }

        inline Hit ToHit(const n2_hit &hit)
        {
            return {Object(hit.object), ComponentRef(hit.collider), {hit.point[0], hit.point[1], hit.point[2]},
                    {hit.normal[0], hit.normal[1], hit.normal[2]}, hit.distance};
        }

        using QueryFunction = int (*)(void *, const n2_query *, n2_hit *, std::uint32_t, std::uint32_t *);

        inline std::vector<Hit> Collect(const QueryFunction run, const n2_query &query, const char *what)
        {
            void *context = NewerWorld(what).context;
            std::vector<n2_hit> raw(16);
            std::uint32_t found = 0;
            Check(run(context, &query, raw.data(), static_cast<std::uint32_t>(raw.size()), &found), what);
            if (found > raw.size())
            {
                raw.resize(found);
                Check(run(context, &query, raw.data(), found, &found), what);
            }
            std::vector<Hit> hits;
            hits.reserve(found);
            for (std::uint32_t i = 0; i < found && i < raw.size(); ++i)
            {
                hits.push_back(ToHit(raw[i]));
            }
            return hits;
        }

        inline std::optional<Hit> Nearest(const n2_query &query, const char *what)
        {
            const n2_world &table = NewerWorld(what);
            n2_hit hit;
            std::memset(&hit, 0, sizeof(hit));
            std::uint32_t found = 0;
            Check(table.cast(table.context, &query, &hit, 1, &found), what);
            return found != 0 ? std::optional<Hit>(ToHit(hit)) : std::nullopt;
        }

        inline n2_query Along(const std::uint32_t dimensions, const std::uint32_t shape, const Vector3 &origin,
                              const Vector3 &direction, const QueryOptions &options)
        {
            n2_query query = MakeQuery(dimensions, shape, options);
            Put(query.origin, origin);
            Put(query.direction, direction);
            return query;
        }
    }

    /// The nearest 3D collider along a ray in the loaded scene, or none. The direction need not be of length 1.
    [[nodiscard]] inline std::optional<Hit> Raycast(const Vector3 &origin, const Vector3 &direction,
                                                    const QueryOptions &options = {})
    {
        return detail::Nearest(detail::Along(N2_PHYSICS_3D, N2_SHAPE_RAY, origin, direction, options), "Raycast");
    }
    /// All of them, nearest first
    [[nodiscard]] inline std::vector<Hit> RaycastAll(const Vector3 &origin, const Vector3 &direction,
                                                     const QueryOptions &options = {})
    {
        n2_query query = detail::Along(N2_PHYSICS_3D, N2_SHAPE_RAY, origin, direction, options);
        query.flags |= N2_QUERY_ALL;
        return detail::Collect(detail::NewerWorld("RaycastAll").cast, query, "RaycastAll");
    }
    [[nodiscard]] inline std::optional<Hit> SphereCast(const Vector3 &origin, const double radius, const Vector3 &direction,
                                                       const QueryOptions &options = {})
    {
        n2_query query = detail::Along(N2_PHYSICS_3D, N2_SHAPE_SPHERE, origin, direction, options);
        query.radius = radius;
        return detail::Nearest(query, "SphereCast");
    }
    /// `from` and `to` are the centres of the capsule's round ends
    [[nodiscard]] inline std::optional<Hit> CapsuleCast(const Vector3 &from, const Vector3 &to, const double radius,
                                                        const Vector3 &direction, const QueryOptions &options = {})
    {
        n2_query query = detail::Along(N2_PHYSICS_3D, N2_SHAPE_CAPSULE, from, direction, options);
        detail::Put(query.end, to);
        query.radius = radius;
        return detail::Nearest(query, "CapsuleCast");
    }
    /// Every 3D collider that touches the shape, each once
    [[nodiscard]] inline std::vector<Hit> OverlapSphere(const Vector3 &center, const double radius,
                                                        const QueryOptions &options = {})
    {
        n2_query query = detail::MakeQuery(N2_PHYSICS_3D, N2_SHAPE_SPHERE, options);
        detail::Put(query.origin, center);
        query.radius = radius;
        return detail::Collect(detail::NewerWorld("OverlapSphere").overlap, query, "OverlapSphere");
    }
    [[nodiscard]] inline std::vector<Hit> OverlapBox(const Vector3 &center, const Vector3 &halfExtents,
                                                     const Quaternion &rotation = {}, const QueryOptions &options = {})
    {
        n2_query query = detail::MakeQuery(N2_PHYSICS_3D, N2_SHAPE_BOX, options);
        detail::Put(query.origin, center);
        detail::Put(query.half_extents, halfExtents);
        query.rotation[0] = rotation.x;
        query.rotation[1] = rotation.y;
        query.rotation[2] = rotation.z;
        query.rotation[3] = rotation.w;
        return detail::Collect(detail::NewerWorld("OverlapBox").overlap, query, "OverlapBox");
    }
    [[nodiscard]] inline std::vector<Hit> OverlapCapsule(const Vector3 &from, const Vector3 &to, const double radius,
                                                         const QueryOptions &options = {})
    {
        n2_query query = detail::MakeQuery(N2_PHYSICS_3D, N2_SHAPE_CAPSULE, options);
        detail::Put(query.origin, from);
        detail::Put(query.end, to);
        query.radius = radius;
        return detail::Collect(detail::NewerWorld("OverlapCapsule").overlap, query, "OverlapCapsule");
    }

    /// The same against the 2D colliders; a hit's z is 0
    [[nodiscard]] inline std::optional<Hit> Raycast2D(const Vector2 &origin, const Vector2 &direction,
                                                      const QueryOptions &options = {})
    {
        return detail::Nearest(detail::Along(N2_PHYSICS_2D, N2_SHAPE_RAY, {origin.x, origin.y, 0.0},
                                             {direction.x, direction.y, 0.0}, options),
                               "Raycast2D");
    }
    [[nodiscard]] inline std::vector<Hit> RaycastAll2D(const Vector2 &origin, const Vector2 &direction,
                                                       const QueryOptions &options = {})
    {
        n2_query query = detail::Along(N2_PHYSICS_2D, N2_SHAPE_RAY, {origin.x, origin.y, 0.0},
                                       {direction.x, direction.y, 0.0}, options);
        query.flags |= N2_QUERY_ALL;
        return detail::Collect(detail::NewerWorld("RaycastAll2D").cast, query, "RaycastAll2D");
    }
    [[nodiscard]] inline std::optional<Hit> CircleCast2D(const Vector2 &origin, const double radius, const Vector2 &direction,
                                                         const QueryOptions &options = {})
    {
        n2_query query = detail::Along(N2_PHYSICS_2D, N2_SHAPE_SPHERE, {origin.x, origin.y, 0.0},
                                       {direction.x, direction.y, 0.0}, options);
        query.radius = radius;
        return detail::Nearest(query, "CircleCast2D");
    }
    /// `angle` in radians, counter-clockwise
    [[nodiscard]] inline std::optional<Hit> BoxCast2D(const Vector2 &origin, const Vector2 &halfExtents, const double angle,
                                                      const Vector2 &direction, const QueryOptions &options = {})
    {
        n2_query query = detail::Along(N2_PHYSICS_2D, N2_SHAPE_BOX, {origin.x, origin.y, 0.0},
                                       {direction.x, direction.y, 0.0}, options);
        detail::Put(query.half_extents, {halfExtents.x, halfExtents.y, 0.0});
        query.angle = angle;
        return detail::Nearest(query, "BoxCast2D");
    }
    [[nodiscard]] inline std::vector<Hit> OverlapCircle2D(const Vector2 &center, const double radius,
                                                          const QueryOptions &options = {})
    {
        n2_query query = detail::MakeQuery(N2_PHYSICS_2D, N2_SHAPE_SPHERE, options);
        detail::Put(query.origin, {center.x, center.y, 0.0});
        query.radius = radius;
        return detail::Collect(detail::NewerWorld("OverlapCircle2D").overlap, query, "OverlapCircle2D");
    }
    [[nodiscard]] inline std::vector<Hit> OverlapBox2D(const Vector2 &center, const Vector2 &halfExtents,
                                                       const double angle = 0.0, const QueryOptions &options = {})
    {
        n2_query query = detail::MakeQuery(N2_PHYSICS_2D, N2_SHAPE_BOX, options);
        detail::Put(query.origin, {center.x, center.y, 0.0});
        detail::Put(query.half_extents, {halfExtents.x, halfExtents.y, 0.0});
        query.angle = angle;
        return detail::Collect(detail::NewerWorld("OverlapBox2D").overlap, query, "OverlapBox2D");
    }

    // ----- input -----

    /// A named action's state this frame: a button's, an axis's or a stick's
    struct InputState
    {
        bool exists = false;   ///< whether there is such an action; without one the rest is all nothing
        bool started = false;  ///< it began this frame: a button went down
        bool active = false;   ///< it is in effect: a button is held
        bool ended = false;    ///< it ended this frame: a button went up (not when its map was disabled or switched)
        double value = 0.0;    ///< 0 or 1, an axis, or a stick's length
        Vector2 direction;     ///< a stick; for anything else, the value in x
    };

    /// An action of the current action map, or of the one named. For OnUpdate: started and ended are of the frame.
    [[nodiscard]] inline InputState Input(const char *action, const char *map = nullptr)
    {
        const n2_world &world = detail::NewerWorld("Input");
        n2_action state;
        std::memset(&state, 0, sizeof(state));
        state.struct_size = static_cast<std::uint32_t>(sizeof(n2_action));
        const int code = world.get_action(world.context, map, action, &state);
        if (code == N2_NO_ACTION)
        {
            return {};
        }
        detail::Check(code, "Input");
        return {true, (state.flags & N2_ACTION_STARTED) != 0, (state.flags & N2_ACTION_ACTIVE) != 0,
                (state.flags & N2_ACTION_ENDED) != 0, state.number, {state.x, state.y}};
    }

    /// What a collision or trigger callback is told, from this object's side (n2_contact)
    struct Contact
    {
        Object other;                 ///< empty when the engine names none
        std::uint32_t pointCount = 0; ///< 0 for a trigger and for an exit
        Vector3 point;                ///< the first point, in world space
        Vector3 normal;               ///< there, from the other collider to this one
        Vector3 relativeVelocity;     ///< this body's minus the other's
    };

    // ----- a component's own state (rollback snapshots) -----

    /// Collects what SaveState writes. Numbers are little-endian, so every platform writes the same bytes: use types whose
    /// size is fixed (std::int32_t, not long).
    class StateWriter
    {
    public:
        template <typename T>
            requires(std::integral<T> || detail::Real<T> || std::is_enum_v<T>)
        void Write(const T value)
        {
            if constexpr (std::is_enum_v<T>)
            {
                Write(static_cast<std::underlying_type_t<T>>(value));
            }
            else if constexpr (std::same_as<T, float>)
            {
                Write(std::bit_cast<std::uint32_t>(value));
            }
            else if constexpr (std::same_as<T, double>)
            {
                Write(std::bit_cast<std::uint64_t>(value));
            }
            else
            {
                const auto bits = static_cast<std::uint64_t>(value);
                for (std::size_t i = 0; i < sizeof(T); ++i)
                {
                    _bytes.push_back(static_cast<unsigned char>((bits >> (8 * i)) & 0xFFu));
                }
            }
        }
        /// Its length (32 bits), then its bytes
        void Write(const std::string &text)
        {
            Write(static_cast<std::uint32_t>(text.size()));
            _bytes.insert(_bytes.end(), text.begin(), text.end());
        }

        void Clear() { _bytes.clear(); }
        [[nodiscard]] const std::vector<unsigned char> &Bytes() const { return _bytes; }

    private:
        std::vector<unsigned char> _bytes;
    };

    /// Reads it back in the same order. The bytes may come from another player: reading past the end is an Error, and
    /// LoadState must check the values it takes.
    class StateReader
    {
    public:
        StateReader(const void *data, const std::uint64_t size)
            : _data(static_cast<const unsigned char *>(data)), _size(data == nullptr ? 0 : size)
        {
        }

        template <typename T>
            requires(std::integral<T> || detail::Real<T> || std::is_enum_v<T>)
        [[nodiscard]] T Read()
        {
            if constexpr (std::is_enum_v<T>)
            {
                return static_cast<T>(Read<std::underlying_type_t<T>>());
            }
            else if constexpr (std::same_as<T, float>)
            {
                return std::bit_cast<float>(Read<std::uint32_t>());
            }
            else if constexpr (std::same_as<T, double>)
            {
                return std::bit_cast<double>(Read<std::uint64_t>());
            }
            else
            {
                const unsigned char *bytes = Take(sizeof(T));
                std::uint64_t bits = 0;
                for (std::size_t i = 0; i < sizeof(T); ++i)
                {
                    bits |= static_cast<std::uint64_t>(bytes[i]) << (8 * i);
                }
                return static_cast<T>(bits);
            }
        }
        [[nodiscard]] std::string ReadString()
        {
            const auto length = Read<std::uint32_t>();
            const unsigned char *bytes = Take(length);
            return std::string(reinterpret_cast<const char *>(bytes), length);
        }
        [[nodiscard]] std::uint64_t Remaining() const { return _size - _at; }

    private:
        const unsigned char *Take(const std::uint64_t count)
        {
            if (count > Remaining())
            {
                throw Error(-1, "the saved state is too short");
            }
            const unsigned char *from = _data + _at;
            _at += count;
            return from;
        }

        const unsigned char *_data;
        std::uint64_t _size;
        std::uint64_t _at = 0;
    };

    // ----- components -----

    namespace detail
    {
        struct Access;
    }

    /// The base of a component class
    class Component
    {
    protected:
        Component() = default;
        ~Component() = default;

        /// The object the component is on, in a callback
        [[nodiscard]] Object Self() const { return _self; }

    private:
        friend struct detail::Access;
        Object _self;
    };

    /// One field's description, given by Fields::Add: each function returns it, to be chained
    class Field
    {
    public:
        explicit Field(std::string name, const std::uint32_t kind) : _name(std::move(name))
        {
            std::memset(&_raw, 0, sizeof(_raw));
            _raw.kind = kind;
        }

        /// Integers and floating-point fields: the inspector keeps the value in it, and replication clamps to it
        Field &Range(const double minimum, const double maximum)
        {
            _raw.flags |= N2_FIELD_RANGE;
            _raw.minimum = minimum;
            _raw.maximum = maximum;
            return *this;
        }
        /// A network server sends it to its clients; with `step`, floating-point fields and vectors as whole steps
        Field &Replicated(const double step = 0.0)
        {
            _raw.flags |= N2_FIELD_REPLICATED;
            _raw.replication_step = step;
            return *this;
        }
        /// Shown by the inspector, not editable there
        Field &ReadOnly()
        {
            _raw.flags |= N2_FIELD_READ_ONLY;
            return *this;
        }
        /// Saved, but not shown by the inspector
        Field &Hidden()
        {
            _raw.flags |= N2_FIELD_HIDDEN;
            return *this;
        }
        Field &Tooltip(std::string text)
        {
            _tooltip = std::move(text);
            return *this;
        }
        /// An enum's names, in the order of its values from 0: what is saved and shown. Every enum field needs them.
        Field &Options(const std::initializer_list<const char *> names)
        {
            _options.assign(names.begin(), names.end());
            return *this;
        }
        /// The most bytes a string holds (without it 256, or the default's length when that is more; at most 4096)
        Field &Capacity(const std::uint32_t bytes)
        {
            _capacity = bytes;
            return *this;
        }

    private:
        friend struct detail::Access;

        n2_field _raw;
        std::string _name;
        std::string _tooltip;
        std::vector<std::string> _options;
        std::vector<const char *> _optionPointers;
        std::uint32_t _capacity = 0;
    };

    template <typename T>
    class Fields;

    namespace detail
    {
        /// A field and the member of T that holds it
        template <typename T>
        struct Binding
        {
            Field field;

            explicit Binding(Field description) : field(std::move(description)) {}
            Binding(const Binding &) = delete;
            Binding &operator=(const Binding &) = delete;
            virtual ~Binding() = default;

            /// The engine's value into the member
            virtual void Load(T &component, const n2_field_value &from) const = 0;
            /// The member into the engine's value, when it is not what Load read from it
            virtual void Store(const T &component, n2_field_value &to) const = 0;
            /// The member of a new component as the field's default
            virtual void Default(T &prototype, n2_field_value &to, std::uint32_t capacity) const = 0;
        };

        template <typename T, typename Member>
        struct MemberBinding final : Binding<T>
        {
            Member T::*member;

            MemberBinding(Field description, Member T::*pointer) : Binding<T>(std::move(description)), member(pointer) {}

            void Load(T &component, const n2_field_value &from) const override
            {
                if constexpr (std::same_as<Member, std::string>)
                {
                    if (from.text.length == 0)
                    {
                        (component.*member).clear();
                    }
                    else
                    {
                        (component.*member).assign(from.text.data, from.text.length);
                    }
                }
                else
                {
                    FieldTraits<Member>::Read(from, component.*member);
                }
            }

            void Store(const T &component, n2_field_value &to) const override
            {
                const Member &value = component.*member;
                if constexpr (std::same_as<Member, std::string>)
                {
                    if (value.size() <= to.text.capacity)
                    {
                        if (!value.empty())
                        {
                            std::memcpy(to.text.data, value.data(), value.size());
                        }
                        to.text.length = static_cast<std::uint32_t>(value.size());
                    }
                    else
                    {
                        // Too long: the engine sees the length, keeps the old text and says so
                        to.text.length = to.text.capacity + 1;
                    }
                }
                else
                {
                    // Left alone when the member still is what was read: a float member of a field that holds a double
                    // would round it, and so change a field nobody touched
                    Member given = value;
                    FieldTraits<Member>::Read(to, given);
                    if (!(given == value))
                    {
                        FieldTraits<Member>::Write(value, to);
                    }
                }
            }

            void Default(T &prototype, n2_field_value &to, const std::uint32_t capacity) const override
            {
                if constexpr (std::same_as<Member, std::string>)
                {
                    std::string &text = prototype.*member;
                    to.text.data = text.data();
                    to.text.length = static_cast<std::uint32_t>(text.size());
                    to.text.capacity = capacity != 0 ? capacity
                                       : text.size() > N2_PLUGIN_DEFAULT_TEXT ? to.text.length
                                                                              : 0;
                }
                else
                {
                    static_cast<void>(capacity);
                    FieldTraits<Member>::Write(prototype.*member, to);
                }
            }
        };

        template <typename T>
        using Bindings = std::vector<std::unique_ptr<Binding<T>>>;

        /// T's fields, in the order they were declared: the order of n2_component_call.fields
        template <typename T>
        inline Bindings<T> bindings;

        /// What the classes above keep to themselves
        struct Access
        {
            static void SetSelf(Component &component, const Object self) { component._self = self; }

            template <typename T>
            static Bindings<T> Take(Fields<T> &fields)
            {
                return std::move(fields._bindings);
            }

            /// The C description, which points into the binding's strings and into `prototype`
            template <typename T>
            static n2_field Describe(Binding<T> &binding, T &prototype)
            {
                Field &field = binding.field;
                field._raw.name = field._name.c_str();
                field._raw.tooltip = field._tooltip.empty() ? nullptr : field._tooltip.c_str();
                field._optionPointers.clear();
                for (const std::string &option : field._options)
                {
                    field._optionPointers.push_back(option.c_str());
                }
                field._raw.options = field._optionPointers.empty() ? nullptr : field._optionPointers.data();
                field._raw.option_count = static_cast<std::uint32_t>(field._optionPointers.size());
                binding.Default(prototype, field._raw.default_value, field._capacity);
                return field._raw;
            }
        };
    }

    /// What T::Describe adds the fields to
    template <typename T>
    class Fields
    {
    public:
        /// `name` is the key in saved data, and what the inspector shows ("maxSpeed" as "Max Speed"). The member may be
        /// one of a base class of T.
        template <typename Member, typename Owner>
            requires std::derived_from<T, Owner>
        Field &Add(std::string name, Member Owner::*member)
        {
            static_assert(FieldType<Member>,
                          "a field is a bool, an integer, a float or double, a std::string, an enum, an n2 vector, "
                          "quaternion or colour, or a type with an n2::FieldTraits");
            std::uint32_t kind = N2_FIELD_STRING;
            if constexpr (!std::same_as<Member, std::string>)
            {
                kind = FieldTraits<Member>::Kind;
            }
            _bindings.push_back(
                std::make_unique<detail::MemberBinding<T, Member>>(Field(std::move(name), kind), member));
            return _bindings.back()->field;
        }

    private:
        friend struct detail::Access;
        detail::Bindings<T> _bindings;
    };

    namespace detail
    {
        /// One callback: the fields into the members, the class's function, the changed members back
        template <typename T, typename Body>
        int Invoke(void *instance, const n2_component_call *call, char *error, const std::uint32_t capacity,
                   const Body &body) noexcept
        {
            try
            {
                T &component = *static_cast<T *>(instance);
                const Bindings<T> &fields = bindings<T>;
                if (call->field_count != fields.size())
                {
                    return Fail(error, capacity, "the engine gave another number of fields than were declared");
                }
                host = hostOf<T>;
                world = call->world;
                Access::SetSelf(component, Object(call->self));
                for (std::size_t i = 0; i < fields.size(); ++i)
                {
                    fields[i]->Load(component, call->fields[i]);
                }
                body(component);
                for (std::size_t i = 0; i < fields.size(); ++i)
                {
                    fields[i]->Store(component, call->fields[i]);
                }
                return 0;
            }
            catch (const std::exception &e)
            {
                return Fail(error, capacity, e.what());
            }
            catch (...)
            {
                return Fail(error, capacity, "an exception that is no std::exception");
            }
        }

        inline Contact ReadContact(const n2_contact &from)
        {
            const auto vector = [](const double(&v)[3]) { return Vector3{v[0], v[1], v[2]}; };
            return {Object(from.other), from.point_count, vector(from.point), vector(from.normal),
                    vector(from.relative_velocity)};
        }

        template <typename T>
        void *Create(void *) noexcept
        {
            host = hostOf<T>;
            try
            {
                return new T();
            }
            catch (const std::exception &e)
            {
                Log(N2_LOG_ERROR, std::string(T::Name) + ": its constructor threw: " + e.what());
            }
            catch (...)
            {
                Log(N2_LOG_ERROR, std::string(T::Name) + ": its constructor threw");
            }
            return nullptr;
        }

        template <typename T>
        void Free(void *instance, void *) noexcept
        {
            host = hostOf<T>;
            delete static_cast<T *>(instance);
        }

        template <typename T>
        int Save(void *instance, void *, const n2_state_write_function write, void *to, char *error,
                 const std::uint32_t capacity) noexcept
        {
            host = hostOf<T>;
            try
            {
                // Kept between saves, which run every tick of a rollback session on the one thread there is
                static StateWriter writer;
                writer.Clear();
                static_cast<const T *>(instance)->SaveState(writer);
                const std::vector<unsigned char> &bytes = writer.Bytes();
                if (!bytes.empty() && write(to, bytes.data(), bytes.size()) != 0)
                {
                    return Fail(error, capacity, "the engine refused the saved state");
                }
                return 0;
            }
            catch (const std::exception &e)
            {
                return Fail(error, capacity, e.what());
            }
            catch (...)
            {
                return Fail(error, capacity, "an exception that is no std::exception");
            }
        }

        template <typename T>
        int Load(void *instance, void *, const void *data, const std::uint64_t size, char *error,
                 const std::uint32_t capacity) noexcept
        {
            host = hostOf<T>;
            try
            {
                StateReader reader(data, size);
                static_cast<T *>(instance)->LoadState(reader);
                if (reader.Remaining() != 0)
                {
                    return Fail(error, capacity, "LoadState left bytes of the saved state unread");
                }
                return 0;
            }
            catch (const std::exception &e)
            {
                return Fail(error, capacity, e.what());
            }
            catch (...)
            {
                return Fail(error, capacity, "an exception that is no std::exception");
            }
        }

        template <typename T>
        int Hash(void *instance, void *, std::uint64_t *hash, char *error, const std::uint32_t capacity) noexcept
        {
            host = hostOf<T>;
            try
            {
                *hash = static_cast<const T *>(instance)->HashState();
                return 0;
            }
            catch (const std::exception &e)
            {
                return Fail(error, capacity, e.what());
            }
            catch (...)
            {
                return Fail(error, capacity, "an exception that is no std::exception");
            }
        }

        template <typename T>
        concept HasSave = requires(const T &component, StateWriter &writer) { component.SaveState(writer); };
        template <typename T>
        concept HasLoad = requires(T &component, StateReader &reader) { component.LoadState(reader); };
        template <typename T>
        concept HasHash = requires(const T &component) {
            { component.HashState() } -> std::convertible_to<std::uint64_t>;
        };

/* Sets `slot` to a function that calls T::Method when T has one. A Method that cannot be called this way is refused. */
#define N2_DETAIL_CALLBACK(slot, Method, Signature)                                                                    \
    if constexpr (requires(T & component) { component.Method(); })                                                     \
    {                                                                                                                  \
        description.slot = [](void *instance, const n2_component_call *call, char *error, std::uint32_t capacity) {    \
            return Invoke<T>(instance, call, error, capacity, [](T &component) { component.Method(); });               \
        };                                                                                                             \
    }                                                                                                                  \
    else                                                                                                               \
    {                                                                                                                  \
        static_assert(!requires { &T::Method; }, Signature);                                                           \
    }
#define N2_DETAIL_TIMED_CALLBACK(slot, Method, Signature)                                                              \
    if constexpr (requires(T & component, double seconds) { component.Method(seconds); })                              \
    {                                                                                                                  \
        description.slot = [](void *instance, const n2_component_call *call, char *error, std::uint32_t capacity) {    \
            return Invoke<T>(instance, call, error, capacity,                                                          \
                             [call](T &component) { component.Method(call->delta_time); });                            \
        };                                                                                                             \
    }                                                                                                                  \
    else                                                                                                               \
    {                                                                                                                  \
        static_assert(!requires { &T::Method; }, Signature);                                                           \
    }
#define N2_DETAIL_CONTACT_CALLBACK(slot, Method, Signature)                                                            \
    if constexpr (requires(T & component, const Contact &contact) { component.Method(contact); })                      \
    {                                                                                                                  \
        needed |= N2_FEATURE_EVENTS;                                                                                   \
        description.slot = [](void *instance, const n2_component_call *call, const n2_contact *contact, char *error,   \
                              std::uint32_t capacity) {                                                                \
            return Invoke<T>(instance, call, error, capacity,                                                          \
                             [contact](T &component) { component.Method(ReadContact(*contact)); });                    \
        };                                                                                                             \
    }                                                                                                                  \
    else                                                                                                               \
    {                                                                                                                  \
        static_assert(!requires { &T::Method; }, Signature);                                                           \
    }

        /// Fills in T's callbacks and adds the features they need to `needed`
        template <typename T>
        void DescribeCallbacks(n2_component &description, std::uint64_t &needed)
        {
            N2_DETAIL_CALLBACK(on_attach, OnAttach, "OnAttach takes no argument")
            N2_DETAIL_CALLBACK(on_enable, OnEnable, "OnEnable takes no argument")
            N2_DETAIL_CALLBACK(on_disable, OnDisable, "OnDisable takes no argument")
            N2_DETAIL_CALLBACK(on_destroy, OnDestroy, "OnDestroy takes no argument")
            N2_DETAIL_TIMED_CALLBACK(on_update, OnUpdate, "OnUpdate takes the seconds: OnUpdate(double)")
            N2_DETAIL_TIMED_CALLBACK(on_fixed_update, OnFixedUpdate, "OnFixedUpdate takes the seconds: OnFixedUpdate(double)")
            N2_DETAIL_TIMED_CALLBACK(on_late_update, OnLateUpdate, "OnLateUpdate takes the seconds: OnLateUpdate(double)")

            N2_DETAIL_CONTACT_CALLBACK(on_collision_enter, OnCollisionEnter, "OnCollisionEnter takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_collision_stay, OnCollisionStay, "OnCollisionStay takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_collision_exit, OnCollisionExit, "OnCollisionExit takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_trigger_enter, OnTriggerEnter, "OnTriggerEnter takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_trigger_stay, OnTriggerStay, "OnTriggerStay takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_trigger_exit, OnTriggerExit, "OnTriggerExit takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_collision_enter_2d, OnCollisionEnter2D,
                                       "OnCollisionEnter2D takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_collision_stay_2d, OnCollisionStay2D,
                                       "OnCollisionStay2D takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_collision_exit_2d, OnCollisionExit2D,
                                       "OnCollisionExit2D takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_trigger_enter_2d, OnTriggerEnter2D,
                                       "OnTriggerEnter2D takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_trigger_stay_2d, OnTriggerStay2D,
                                       "OnTriggerStay2D takes a const n2::Contact &")
            N2_DETAIL_CONTACT_CALLBACK(on_trigger_exit_2d, OnTriggerExit2D,
                                       "OnTriggerExit2D takes a const n2::Contact &")

            N2_DETAIL_CALLBACK(on_mouse_enter, OnMouseEnter, "OnMouseEnter takes no argument")
            N2_DETAIL_CALLBACK(on_mouse_exit, OnMouseExit, "OnMouseExit takes no argument")
            N2_DETAIL_CALLBACK(on_mouse_down, OnMouseDown, "OnMouseDown takes no argument")
            N2_DETAIL_CALLBACK(on_mouse_up, OnMouseUp, "OnMouseUp takes no argument")
            N2_DETAIL_CALLBACK(on_mouse_up_as_button, OnMouseUpAsButton, "OnMouseUpAsButton takes no argument")
            if (description.on_mouse_enter != nullptr || description.on_mouse_exit != nullptr ||
                description.on_mouse_down != nullptr || description.on_mouse_up != nullptr ||
                description.on_mouse_up_as_button != nullptr)
            {
                needed |= N2_FEATURE_EVENTS;
            }

            static_assert(HasSave<T> == HasLoad<T>,
                          "SaveState(n2::StateWriter &) const and LoadState(n2::StateReader &) come together");
            static_assert(HasSave<T> || !HasHash<T>, "HashState needs SaveState and LoadState");
            if constexpr (HasSave<T> && HasLoad<T>)
            {
                needed |= N2_FEATURE_COMPONENT_STATE;
                description.save_instance = &Save<T>;
                description.load_instance = &Load<T>;
                if constexpr (HasHash<T>)
                {
                    description.hash_instance = &Hash<T>;
                }
            }
        }

#undef N2_DETAIL_CALLBACK
#undef N2_DETAIL_TIMED_CALLBACK
#undef N2_DETAIL_CONTACT_CALLBACK
    }

    // ----- entities (docs/entities.html#plugins) -----

    /// An entity's handle. It can be kept: once the entity is gone it names nothing, and never another entity.
    struct Entity
    {
        std::uint32_t slot = 0;
        std::uint32_t generation = 0;
        /// Whether it names one at all; the entity may be gone all the same
        [[nodiscard]] explicit constexpr operator bool() const { return generation != 0; }
        friend constexpr bool operator==(const Entity &, const Entity &) = default;
    };

    /// An asset by its UUID, for a member of an entity component. FindAsset gives it; this one is none.
    struct AssetId
    {
        std::uint8_t bytes[16] = {};
        friend bool operator==(const AssetId &, const AssetId &) = default;
    };

    /// Members for entity components, whose numbers are floats
    struct Float2
    {
        float x = 0.0f, y = 0.0f;
    };
    struct Float3
    {
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };
    struct Float4
    {
        float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
    };

    // The engine's own components
    struct Position
    {
        static constexpr const char *Name = "Position";
        float x = 0.0f, y = 0.0f, z = 0.0f; ///< in the world, also with a Parent
    };
    struct Rotation
    {
        static constexpr const char *Name = "Rotation";
        float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
    };
    struct Scale
    {
        static constexpr const char *Name = "Scale";
        float x = 1.0f, y = 1.0f, z = 1.0f;
    };
    struct Velocity
    {
        static constexpr const char *Name = "Velocity";
        float x = 0.0f, y = 0.0f, z = 0.0f; ///< units a second; the engine moves the entity by it each fixed tick
    };
    struct Lifetime
    {
        static constexpr const char *Name = "Lifetime";
        float seconds = 1.0f; ///< the engine counts it down and destroys the entity at 0
    };
    struct Tint
    {
        static constexpr const char *Name = "Tint";
        float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f; ///< a Crowd multiplies its colour by it
    };
    /// The entity follows another: each fixed tick the engine writes its Position, Rotation and Scale from these, which are
    /// relative to the parent, and destroys it when the parent is gone
    struct Parent
    {
        static constexpr const char *Name = "Parent";
        Entity entity{}; ///< none: position, rotation and scale are in the world
        Position position{};
        Rotation rotation{};
        Scale scale{};
    };

    /// The entity is drawn as this mesh, at its Position, Rotation and Scale. No material is lit white.
    struct Look
    {
        static constexpr const char *Name = "Look";
        AssetId mesh{};
        AssetId material{}; ///< of the first submesh, and so on
        AssetId material2{};
        AssetId material3{};
        AssetId material4{};
    };

    /// The entity is drawn as a flat picture in its x, y plane, in the colour of its Tint: an image, or a plain shape without one
    struct Sprite
    {
        static constexpr const char *Name = "Sprite";
        AssetId texture{};
        Float2 size{1.0f, 1.0f};
        Float2 pivot{0.5f, 0.5f}; ///< where the entity's position is within the size
        Float2 regionOffset{};    ///< the part of the texture shown, in uv with v up: its lower left corner, and its size
        Float2 regionSize{1.0f, 1.0f};
        std::int32_t sortingOrder = 0; ///< lower draws first
        bool flipX = false;
        bool flipY = false;
        bool additive = false; ///< added to what is behind it, for glows
        bool circle = false;   ///< a circle of that size instead of a rectangle
    };
    static_assert(sizeof(Sprite) == sizeof(n2_sprite));

    /// In a session of a server and clients, the server sends the entity to the clients, which get those from it alone
    struct Networked
    {
        static constexpr const char *Name = "Networked";
        std::int32_t id = 0;   ///< the same number on every machine; the server gives it. 0 until then
        float radius = 0.0f;   ///< 0: every client has it. Else those whose observer is this near.
        float priority = 1.0f; ///< how much sooner than others it goes when not everything fits
        std::int32_t jump = 0; ///< change it when you put the entity somewhere else, and clients do not show it gliding there
    };
    static_assert(sizeof(Networked) == sizeof(n2_networked));

    /// How much room the entity takes up: a ball around its Position. Those that steer keep off it, and EntityStore's Near and
    /// Raycast go by it.
    struct Body
    {
        static constexpr const char *Name = "Body";
        float radius = 0.5f;
    };
    static_assert(sizeof(Body) == sizeof(n2_body));

    enum class BodyShapeKind : std::int32_t
    {
        Box = N2_BODY_BOX,
        Capsule = N2_BODY_CAPSULE, ///< standing along its own y axis
    };

    /// What the entity is for EntityStore's Near and Raycast instead of the ball. It turns with its Rotation; its Scale does not
    /// count. Those that steer go by Body alone.
    struct BodyShape
    {
        static constexpr const char *Name = "BodyShape";
        BodyShapeKind kind = BodyShapeKind::Box;
        Float3 halfExtents{0.5f, 0.5f, 0.5f}; ///< of a box: from its middle to its sides
        float radius = 0.5f;                  ///< of a capsule
        float height = 2.0f;                  ///< of a capsule, with its round ends
        Float3 offset{};                      ///< of its middle from the entity's Position, turned with it
    };
    static_assert(sizeof(BodyShape) == sizeof(n2_body_shape));

    enum class SteerPlane : std::int32_t
    {
        Ground = N2_STEER_GROUND,   ///< in x and z
        Picture = N2_STEER_PICTURE, ///< in x and y, for 2D games
        Space = N2_STEER_SPACE,     ///< in all three; it does not look ahead there
    };

    /// The engine sets the entity's Velocity each fixed tick: to where Seek and Flee want it, and past the others with a Body
    struct Steering
    {
        static constexpr const char *Name = "Steering";
        float speed = 3.5f;
        float acceleration = 20.0f; ///< 0: at once
        float spacing = 0.25f;      ///< how much room it likes between its Body and another
        float lookAhead = 1.0f;     ///< it goes round whom it would run into within so many seconds; 0: it does not
        float turnSpeed = 0.0f;     ///< degrees a second its Rotation turns to where it goes
        SteerPlane plane = SteerPlane::Ground;
    };
    static_assert(sizeof(Steering) == sizeof(n2_steering));

    struct Seek
    {
        static constexpr const char *Name = "Seek";
        Float3 target{};
        Entity entity{};               ///< when it is alive, the engine sets `target` to where it is
        float slowingDistance = 1.0f;  ///< it slows down from this far
        float stoppingDistance = 0.1f; ///< and stands from this far
    };
    static_assert(sizeof(Seek) == sizeof(n2_seek));

    struct Flee
    {
        static constexpr const char *Name = "Flee";
        Float3 from{};
        Entity entity{};        ///< as in Seek, for `from`
        float distance = 10.0f; ///< farther away than this it does not mind
    };
    static_assert(sizeof(Flee) == sizeof(n2_flee));

    /// What EntityStore::Near found
    struct NearEntity
    {
        Entity entity{};
        float distance = 0.0f; ///< to its edge; below 0 for a point inside it
    };
    /// What EntityStore::Raycast met
    struct EntityRayHit
    {
        Entity entity{};
        double distance = 0.0;
        Vector3 point{};
    };

    /// The kind of an entity component's member. Specialise it for a type of your own of the same layout (floats).
    template <typename T>
    struct EntityFieldTraits;
    template <>
    struct EntityFieldTraits<bool>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_BOOL;
    };
    template <>
    struct EntityFieldTraits<std::int32_t>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_INT;
    };
    template <>
    struct EntityFieldTraits<float>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_FLOAT;
    };
    template <>
    struct EntityFieldTraits<Float2>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_VECTOR2;
    };
    template <>
    struct EntityFieldTraits<Float3>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_VECTOR3;
    };
    template <>
    struct EntityFieldTraits<Float4>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_VECTOR4;
    };
    template <>
    struct EntityFieldTraits<Entity>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_ENTITY;
    };
    template <>
    struct EntityFieldTraits<AssetId>
    {
        static constexpr std::uint32_t Kind = N2_FIELD_ASSET_ID;
    };

    /**
     * What an entity component's Describe fills in. Such a component is a plain struct, copied as bytes:
     *
     *   struct Heat
     *   {
     *       static constexpr const char *Name = "Heat";    // the type "<plugin>.Heat"
     *       float degrees = 20.0f;
     *       static void Describe(n2::EntityFields<Heat> &fields) { fields.Add("degrees", &Heat::degrees); }
     *   };
     *
     * Describe every member: one that is no field starts as zero, whatever the struct says.
     */
    template <typename T>
    class EntityFields
    {
    public:
        /// `name` is kept until the type is registered: a literal
        template <typename Member>
        void Add(const char *name, Member T::*member)
        {
            Add(name, member, EntityFieldTraits<Member>::Kind);
        }
        /// As another kind of the same size: a Float4 as N2_FIELD_COLOR or N2_FIELD_QUATERNION
        template <typename Member>
        void Add(const char *name, Member T::*member, const std::uint32_t kind)
        {
            const auto *start = reinterpret_cast<const unsigned char *>(std::addressof(_prototype));
            const auto *at = reinterpret_cast<const unsigned char *>(std::addressof(_prototype.*member));
            _fields.push_back({name, kind, static_cast<std::uint32_t>(at - start)});
        }

    private:
        friend class Plugin;
        T _prototype{};
        std::vector<n2_entity_field> _fields;
    };

    namespace detail
    {
        template <typename T>
        concept EntityData = std::is_trivially_copyable_v<T> && std::is_standard_layout_v<T> &&
                             std::is_default_constructible_v<T> && requires {
                                 { T::Name } -> std::convertible_to<const char *>;
                             };

        /// The engine's number for T, written when the plugin has loaded (the engine's own types: when it starts)
        template <typename T>
        inline n2_entity_type entityType = N2_NO_ENTITY_TYPE;

        template <EntityData T>
        n2_entity_type TypeOf()
        {
            if (entityType<T> == N2_NO_ENTITY_TYPE)
            {
                throw Error(N2_BAD_VALUE, std::string("the entity component ") + T::Name +
                                              " is not registered: AddEntityComponent does it, and it counts once the plugin "
                                              "has loaded");
            }
            return entityType<T>;
        }

        template <EntityData T>
        n2_entity_value ValueOf(const T &value)
        {
            return {TypeOf<T>(), 0, &value};
        }

        template <typename... T>
        struct TypeList
        {
            template <typename One>
            static constexpr bool Has = (std::same_as<One, T> || ...);
            static bool HasName(const std::string_view name) { return ((name == T::Name) || ...); }
            /// Asks for the numbers of them all
            static void Find(const n2_host &from) { ((entityType<T> = from.find_entity_type(from.context, T::Name)), ...); }
        };

        /// Every struct above: the engine's own components. One that is not here has no number, so nothing can use it.
        using EngineTypes = TypeList<Position, Rotation, Scale, Velocity, Lifetime, Tint, Parent, Look, Sprite, Networked, Body, BodyShape, Steering,
                                     Seek, Flee>;
    }

    /**
     * What a system gets with its arrays: some of the entities that have what it named. Valid during the call. Its changes
     * are made once the system has finished with every chunk, in an order that does not depend on the threads.
     */
    class Chunk
    {
    public:
        explicit Chunk(const n2_chunk &chunk) : _chunk(chunk) {}

        [[nodiscard]] std::size_t Count() const { return _chunk.count; }
        /// The handles, in the order of the arrays
        [[nodiscard]] std::span<const Entity> Entities() const
        {
            static_assert(sizeof(Entity) == sizeof(n2_entity) && alignof(Entity) == alignof(n2_entity));
            return {reinterpret_cast<const Entity *>(_chunk.entities), _chunk.count};
        }
        [[nodiscard]] float DeltaTime() const { return static_cast<float>(_chunk.delta_time); }
        /// Which thread runs it, for scratch memory. It differs from run to run: no result may depend on it.
        [[nodiscard]] std::uint32_t Worker() const { return _chunk.worker; }

        /// Makes an entity with these components
        template <detail::EntityData... T>
        void Create(const T &...components) const
        {
            CreateMany(1, components...);
        }
        template <detail::EntityData... T>
        void CreateMany(const std::uint32_t count, const T &...components) const
        {
            const n2_entity_value values[sizeof...(T) + 1] = {detail::ValueOf(components)..., n2_entity_value{}};
            detail::Check(_chunk.commands->create(_chunk.commands_context, values,
                                                  static_cast<std::uint32_t>(sizeof...(T)), count), "Create");
        }
        void Destroy(const Entity entity) const
        {
            detail::Check(_chunk.commands->destroy(_chunk.commands_context, {entity.slot, entity.generation}), "Destroy");
        }
        /// Adds the component, or sets the one there is
        template <detail::EntityData T>
        void Set(const Entity entity, const T &value) const
        {
            detail::Check(_chunk.commands->set(_chunk.commands_context, {entity.slot, entity.generation},
                                               detail::TypeOf<T>(), &value), "Set");
        }
        template <detail::EntityData T>
        void Remove(const Entity entity) const
        {
            detail::Check(_chunk.commands->remove(_chunk.commands_context, {entity.slot, entity.generation},
                                                  detail::TypeOf<T>()), "Remove");
        }

    private:
        const n2_chunk &_chunk;
    };

    enum class Stage : std::uint32_t
    {
        Fixed = N2_STAGE_FIXED, ///< every fixed tick, after OnFixedUpdate and before the physics step
        Frame = N2_STAGE_FRAME, ///< every frame, after OnLateUpdate and before drawing: for what is only seen
    };

    struct SystemOptions
    {
        Stage stage = Stage::Fixed;
        std::int32_t order = 0;            ///< lowest first within a stage; the engine's own have 1000
        std::vector<const char *> without{}; ///< the names of components whose entities are left out
        bool serial = false;               ///< one chunk after another, on the main thread
    };

    namespace detail
    {
        template <typename Signature>
        struct SystemOf;

        /// The arrays a system's function takes: std::span<T> is written, std::span<const T> read
        template <typename... Data>
        struct SystemOf<void (*)(Chunk &, std::span<Data>...)>
        {
            static_assert(sizeof...(Data) > 0, "a system takes at least one std::span of an entity component");
            static_assert((EntityData<std::remove_const_t<Data>> && ...),
                          "a system's spans are of entity components: plain structs with a Name");

            static constexpr std::size_t kCount = sizeof...(Data);
            static constexpr bool kReads[] = {std::is_const_v<Data>...};

            /// Where the engine puts each array: the written ones first, then the read ones, each in the order of the function
            static constexpr std::size_t Column(const std::size_t index)
            {
                std::size_t column = 0;
                for (std::size_t i = 0; i < kCount; ++i)
                {
                    const bool before = kReads[i] == kReads[index] ? i < index : !kReads[i];
                    column += before ? 1u : 0u;
                }
                return column;
            }

            static void Names(std::vector<const char *> &writes, std::vector<const char *> &reads)
            {
                ((std::is_const_v<Data> ? reads : writes).push_back(std::remove_const_t<Data>::Name), ...);
            }

            template <typename Function>
            static int Run(void *, const n2_chunk *from, char *error, const std::uint32_t capacity) noexcept
            {
                try
                {
                    Chunk chunk(*from);
                    [&]<std::size_t... I>(std::index_sequence<I...>)
                    {
                        Function{}(chunk, std::span<Data>(static_cast<Data *>(from->columns[Column(I)]), from->count)...);
                    }(std::index_sequence_for<Data...>{});
                    return 0;
                }
                catch (const std::exception &e)
                {
                    return Fail(error, capacity, e.what());
                }
                catch (...)
                {
                    return Fail(error, capacity, "an exception that is no std::exception");
                }
            }
        };
    }

    /**
     * The entities of an object's scene, for a component's callbacks: n2::EntityStore(Self()). Changes are made at once. A
     * system uses its Chunk instead.
     */
    class EntityStore
    {
    public:
        explicit EntityStore(const Object &inSceneOf) : _object(inSceneOf.Handle()) {}

        template <detail::EntityData... T>
        Entity Create(const T &...components) const
        {
            return CreateMany(1, components...).front();
        }
        /// `count` alike
        template <detail::EntityData... T>
        std::vector<Entity> CreateMany(const std::uint32_t count, const T &...components) const
        {
            const n2_world &world = detail::EntityWorld("Create");
            const n2_entity_value values[sizeof...(T) + 1] = {detail::ValueOf(components)..., n2_entity_value{}};
            std::vector<n2_entity> created(count);
            detail::Check(world.create_entities(world.context, _object, values, static_cast<std::uint32_t>(sizeof...(T)),
                                                count, created.data()), "Create");
            return Of(created);
        }
        /// The objects of a prefab, a res:// path or a UUID, as entities; gives the root's. `components` replace the root's.
        template <detail::EntityData... T>
        Entity Spawn(const std::string &prefab, const T &...components) const
        {
            return SpawnMany(1, prefab, components...).front();
        }
        template <detail::EntityData... T>
        std::vector<Entity> SpawnMany(const std::uint32_t count, const std::string &prefab, const T &...components) const
        {
            const n2_world &world = detail::EntityWorld("Spawn");
            const n2_entity_value values[sizeof...(T) + 1] = {detail::ValueOf(components)..., n2_entity_value{}};
            std::vector<n2_entity> created(count);
            detail::Check(world.spawn_entities(world.context, _object, prefab.c_str(), values,
                                               static_cast<std::uint32_t>(sizeof...(T)), count, created.data()), "Spawn");
            return Of(created);
        }
        /// False when it was gone already
        bool Destroy(const Entity entity) const
        {
            const n2_world &world = detail::EntityWorld("Destroy");
            return Found(world.destroy_entity(world.context, _object, Raw(entity)), "Destroy");
        }
        /// Its component, or nothing when it has none or is gone
        template <detail::EntityData T>
        [[nodiscard]] std::optional<T> Get(const Entity entity) const
        {
            const n2_world &world = detail::EntityWorld("Get");
            T value{};
            const int code = world.get_entity_value(world.context, _object, Raw(entity), detail::TypeOf<T>(), &value);
            return Found(code, "Get") ? std::optional<T>(value) : std::nullopt;
        }
        /// Adds the component, or sets the one there is; false when the entity is gone
        template <detail::EntityData T>
        bool Set(const Entity entity, const T &value) const
        {
            const n2_world &world = detail::EntityWorld("Set");
            return Found(world.set_entity_value(world.context, _object, Raw(entity), detail::TypeOf<T>(), &value), "Set");
        }
        /// False when it had none, or is gone
        template <detail::EntityData T>
        bool Remove(const Entity entity) const
        {
            const n2_world &world = detail::EntityWorld("Remove");
            return Found(world.remove_entity_value(world.context, _object, Raw(entity), detail::TypeOf<T>()), "Remove");
        }
        /// How many entities have all of these; Count<>() is how many there are
        template <detail::EntityData... T>
        [[nodiscard]] std::uint64_t Count() const
        {
            const n2_world &world = detail::EntityWorld("Count");
            const n2_entity_type types[sizeof...(T) + 1] = {detail::TypeOf<T>()..., N2_NO_ENTITY_TYPE};
            std::uint64_t count = 0;
            detail::Check(world.count_entities(world.context, _object, types, static_cast<std::uint32_t>(sizeof...(T)),
                                               &count), "Count");
            return count;
        }

        /// The entities that have all of these
        template <detail::EntityData First, detail::EntityData... More>
        [[nodiscard]] std::vector<Entity> All() const
        {
            const n2_world &world = detail::EntityWorld("All");
            const n2_entity_type types[] = {detail::TypeOf<First>(), detail::TypeOf<More>()...};
            constexpr auto typeCount = static_cast<std::uint32_t>(1 + sizeof...(More));
            std::uint64_t count = 0;
            detail::Check(world.find_entities(world.context, _object, types, typeCount, nullptr, 0, &count), "All");
            std::vector<n2_entity> found(static_cast<std::size_t>(count));
            detail::Check(world.find_entities(world.context, _object, types, typeCount, found.data(), count, &count), "All");
            return Of(found);
        }
        /// The first of them, or nothing: for the one player, the one boss
        template <detail::EntityData First, detail::EntityData... More>
        [[nodiscard]] std::optional<Entity> FindFirst() const
        {
            const n2_world &world = detail::EntityWorld("FindFirst");
            const n2_entity_type types[] = {detail::TypeOf<First>(), detail::TypeOf<More>()...};
            n2_entity found{};
            std::uint64_t count = 0;
            detail::Check(world.find_entities(world.context, _object, types, static_cast<std::uint32_t>(1 + sizeof...(More)), &found,
                                              1, &count), "FindFirst");
            return count > 0 ? std::optional<Entity>({found.slot, found.generation}) : std::nullopt;
        }

        /// The entities within `radius` of a point that have all of these, the nearest first: by its edge for one with a Body,
        /// else by its Position. At most `most`.
        template <detail::EntityData... With>
        [[nodiscard]] std::vector<NearEntity> Near(const Vector3 &point, const double radius,
                                                   const std::uint64_t most = static_cast<std::uint64_t>(-1)) const
        {
            const n2_world &world = detail::EntityWorld("Near");
            // (one more, as an array of nothing is not allowed)
            const n2_entity_type types[] = {detail::TypeOf<With>()..., N2_NO_ENTITY_TYPE};
            const double at[3] = {point.x, point.y, point.z};
            std::vector<n2_near_entity> raw(static_cast<std::size_t>(most < 32 ? most : 32));
            std::uint64_t count = 0;
            const auto find = [&]
            {
                detail::Check(world.find_entities_near(world.context, _object, at, radius, types, sizeof...(With), raw.data(),
                                                       raw.size(), &count), "Near");
            };
            find();
            if (const std::uint64_t wanted = count < most ? count : most; wanted > raw.size())
            {
                raw.resize(static_cast<std::size_t>(wanted));
                find();
            }
            std::vector<NearEntity> found;
            for (std::size_t i = 0; i < raw.size() && i < count; ++i)
            {
                found.push_back({{raw[i].entity.slot, raw[i].entity.generation}, raw[i].distance});
            }
            return found;
        }
        /// The first entity with a Body that a ray meets. One that the ray starts in is not met.
        template <detail::EntityData... With>
        [[nodiscard]] std::optional<EntityRayHit> Raycast(const Vector3 &from, const Vector3 &direction, const double distance) const
        {
            const n2_world &world = detail::EntityWorld("Raycast");
            const n2_entity_type types[] = {detail::TypeOf<With>()..., N2_NO_ENTITY_TYPE};
            const double start[3] = {from.x, from.y, from.z};
            const double way[3] = {direction.x, direction.y, direction.z};
            n2_entity entity{};
            double away = 0.0;
            double point[3]{};
            detail::Check(world.raycast_entities(world.context, _object, start, way, distance, types, sizeof...(With), &entity, &away,
                                                 point), "Raycast");
            return entity.generation == 0 ? std::nullopt
                                          : std::optional(EntityRayHit{{entity.slot, entity.generation}, away, {point[0], point[1], point[2]}});
        }

    private:
        static n2_entity Raw(const Entity entity) { return {entity.slot, entity.generation}; }
        static std::vector<Entity> Of(const std::vector<n2_entity> &raw)
        {
            std::vector<Entity> entities;
            entities.reserve(raw.size());
            for (const n2_entity &entity : raw)
            {
                entities.push_back({entity.slot, entity.generation});
            }
            return entities;
        }
        static bool Found(const int code, const char *what)
        {
            if (code == N2_GONE || code == N2_NO_FIELD)
            {
                return false;
            }
            detail::Check(code, what);
            return true;
        }

        n2_object _object;
    };

    /// The asset of that res:// path, or built-in mesh of that name ("Cube", "Sphere", "Quad"), which is loaded; nothing when
    /// there is none. In a component's callbacks.
    [[nodiscard]] inline std::optional<AssetId> FindAsset(const std::string &text)
    {
        const n2_world &world = detail::EntityWorld("FindAsset");
        n2_asset_id found{};
        const int code = world.find_asset(world.context, text.c_str(), &found);
        if (code == N2_GONE)
        {
            return std::nullopt;
        }
        detail::Check(code, "FindAsset");
        AssetId asset;
        std::memcpy(asset.bytes, found.bytes, sizeof(asset.bytes));
        return asset;
    }

    /// A Crowd component, which draws the entities it makes: n2::Crowd(Self().FindComponent("Crowd"))
    class Crowd
    {
    public:
        explicit Crowd(const ComponentRef &component) : _component(component) {}

        /// Makes `count`, or fewer when the crowd is full, around its object or `at`; how many it made
        std::uint32_t Spawn(const std::uint32_t count, const std::optional<Vector3> &at = {}) const
        {
            const n2_world &world = detail::EntityWorld("Spawn");
            const double position[3] = {at ? at->x : 0.0, at ? at->y : 0.0, at ? at->z : 0.0};
            std::uint32_t spawned = 0;
            detail::Check(world.crowd_spawn(world.context, _component.Handle(), count, at ? position : nullptr, &spawned),
                          "Spawn");
            return spawned;
        }
        /// Destroys its entities
        void Clear() const
        {
            const n2_world &world = detail::EntityWorld("Clear");
            detail::Check(world.crowd_clear(world.context, _component.Handle()), "Clear");
        }
        [[nodiscard]] std::uint64_t Count() const
        {
            const n2_world &world = detail::EntityWorld("Count");
            std::uint64_t count = 0;
            detail::Check(world.crowd_count(world.context, _component.Handle(), &count), "Count");
            return count;
        }
        /// What those it makes from now on start with; not Position, Velocity or Lifetime, which its fields decide
        template <detail::EntityData T>
        void SetValue(const T &value) const
        {
            const n2_world &world = detail::EntityWorld("SetValue");
            detail::Check(world.crowd_set_value(world.context, _component.Handle(), detail::TypeOf<T>(), &value), "SetValue");
        }

    private:
        ComponentRef _component;
    };

    // ----- the plugin -----

    /// What RegisterPlugin hands to its function
    class Plugin
    {
    public:
        explicit Plugin(const n2_host &host) : _host(host) {}
        Plugin(const Plugin &) = delete;
        Plugin &operator=(const Plugin &) = delete;

        /// The C table, for what this header does not cover: register_function (functions Lua calls), register_state
        [[nodiscard]] const n2_host &Host() const { return _host; }

        /// For the plugin's other threads: events for scripts, and the log
        [[nodiscard]] AnyThread ForAnyThread() const noexcept { return AnyThread(_host); }

        /// Whether the engine offers all of these N2_FEATURE_* bits
        [[nodiscard]] bool Offers(const std::uint64_t features) const
        {
            return (_host.engine_features & features) == features;
        }

        /**
         * Registers the component type "<plugin>.<T::Name>". T is an n2::Component with a public default constructor, a
         * `static constexpr const char *Name`, and as it needs them `static void Describe(n2::Fields<T> &)`,
         * `static constexpr bool Singleton = true` (at most one on an object) and the callbacks. Throws when the engine
         * refuses it (it logs the reason) or lacks a feature the callbacks need: the plugin then does not load.
         */
        template <typename T>
        void Add()
        {
            static_assert(std::derived_from<T, Component>, "a component class derives from n2::Component");
            static_assert(std::is_default_constructible_v<T>, "a component class needs a public default constructor");

            n2_component description;
            std::memset(&description, 0, sizeof(description));
            description.struct_size = static_cast<std::uint32_t>(sizeof(description));
            description.field_size = static_cast<std::uint32_t>(sizeof(n2_field));
            description.name = T::Name;
            if constexpr (requires { T::Singleton; })
            {
                description.flags = T::Singleton ? N2_COMPONENT_SINGLETON : 0u;
            }

            std::uint64_t needed = N2_FEATURE_WORLD;
            detail::DescribeCallbacks<T>(description, needed);
            if (!Offers(needed))
            {
                throw Error(-1, std::string("the engine is older than what component ") + T::Name + " needs");
            }

            Fields<T> fields;
            if constexpr (requires { T::Describe(fields); })
            {
                T::Describe(fields);
            }
            else
            {
                static_assert(!requires { &T::Describe; }, "Describe is: static void Describe(n2::Fields<T> &)");
            }
            // The defaults are those of a new T; strings point into it until the engine has copied the description
            T prototype;
            detail::Bindings<T> bindings = detail::Access::Take(fields);
            std::vector<n2_field> described;
            described.reserve(bindings.size());
            for (const auto &binding : bindings)
            {
                described.push_back(detail::Access::Describe<T>(*binding, prototype));
            }
            description.fields = described.empty() ? nullptr : described.data();
            description.field_count = static_cast<std::uint32_t>(described.size());
            description.create_instance = &detail::Create<T>;
            description.free_instance = &detail::Free<T>;
            if (_host.register_component(_host.context, &description) != 0)
            {
                throw Error(-1, std::string("component ") + T::Name + " was refused");
            }
            detail::bindings<T> = std::move(bindings);
            detail::hostOf<T> = &_host;
        }

        /**
         * Registers the entity component "<plugin>.<T::Name>" (see EntityFields). T is trivially copyable, at most 1024
         * bytes. Throws when the engine refuses it or has no entities (N2_FEATURE_ENTITIES).
         */
        template <typename T>
        void AddEntityComponent()
        {
            static_assert(detail::EntityData<T>, "an entity component is a plain struct (trivially copyable, standard layout) "
                                                 "with a static constexpr const char *Name");
            static_assert(!detail::EngineTypes::Has<T>, "the engine has this component already");
            NeedEntities(T::Name);
            if (detail::EngineTypes::HasName(T::Name))
            {
                throw Error(-1, std::string("entity component ") + T::Name + " has the name of one of the engine's");
            }
            EntityFields<T> fields;
            if constexpr (requires { T::Describe(fields); })
            {
                T::Describe(fields);
            }
            else
            {
                static_assert(!requires { &T::Describe; }, "Describe is: static void Describe(n2::EntityFields<T> &)");
            }
            n2_entity_component description;
            std::memset(&description, 0, sizeof(description));
            description.struct_size = static_cast<std::uint32_t>(sizeof(description));
            description.field_size = static_cast<std::uint32_t>(sizeof(n2_entity_field));
            description.name = T::Name;
            description.size = static_cast<std::uint32_t>(sizeof(T));
            description.alignment = static_cast<std::uint32_t>(alignof(T));
            description.fields = fields._fields.empty() ? nullptr : fields._fields.data();
            description.field_count = static_cast<std::uint32_t>(fields._fields.size());
            description.defaults = &fields._prototype;
            description.type = &detail::entityType<T>;
            if (_host.register_entity_component(_host.context, &description) != 0)
            {
                throw Error(-1, std::string("entity component ") + T::Name + " was refused");
            }
        }

        /**
         * Registers the system "<plugin>.<name>": a function called with a part of the entities that have what it takes,
         * SEVERAL CALLS AT ONCE ON DIFFERENT THREADS.
         *
         *   plugin.AddSystem("Cool", [](n2::Chunk &chunk, std::span<Heat> heat, std::span<const n2::Velocity> velocity)
         *   {
         *       for (std::size_t i = 0; i < chunk.Count(); ++i) { heat[i].degrees -= chunk.DeltaTime(); }
         *   });
         *
         * A std::span<T> is what it writes and a std::span<const T> what it reads, at the same index for the same entity. It
         * is a lambda that captures nothing. It may touch those arrays, its Chunk, and data nobody writes meanwhile; no other
         * function of this header but Error's. An exception is the system's failure: the engine logs it and drops what the
         * system asked of the Chunk. SystemOptions::serial asks for one call at a time.
         */
        template <typename Function>
        void AddSystem(const char *name, const Function &function, const SystemOptions &options = {})
        {
            static_assert(std::is_empty_v<Function> && std::is_default_constructible_v<Function>,
                          "a system is a lambda that captures nothing");
            using System = detail::SystemOf<decltype(+function)>;
            NeedEntities(name);
            std::vector<const char *> writes;
            std::vector<const char *> reads;
            System::Names(writes, reads);
            n2_system description;
            std::memset(&description, 0, sizeof(description));
            description.struct_size = static_cast<std::uint32_t>(sizeof(description));
            description.flags = options.serial ? N2_SYSTEM_SERIAL : 0u;
            description.name = name;
            description.stage = static_cast<std::uint32_t>(options.stage);
            description.order = options.order;
            description.writes = writes.data();
            description.reads = reads.data();
            description.without = options.without.data();
            description.write_count = static_cast<std::uint32_t>(writes.size());
            description.read_count = static_cast<std::uint32_t>(reads.size());
            description.without_count = static_cast<std::uint32_t>(options.without.size());
            description.update = &System::template Run<Function>;
            if (_host.register_system(_host.context, &description) != 0)
            {
                throw Error(-1, std::string("system ") + name + " was refused");
            }
        }

    private:
        void NeedEntities(const char *what) const
        {
            if (!Offers(N2_FEATURE_ENTITIES))
            {
                throw Error(-1, std::string("the engine has no entities, which ") + what + " needs");
            }
        }

        const n2_host &_host;
    };

    /**
     * The body of N2_PLUGIN_ENTRY: checks the engine, names the plugin (see n2_plugin_info: both are string literals, and
     * `version` may be null) and runs `add(n2::Plugin &)`. An exception out of it refuses to load, with its message.
     */
    template <typename AddComponents>
    int RegisterPlugin(const n2_host *host, n2_plugin_info *info, char *error, const std::uint32_t errorCapacity,
                       const char *name, const char *version, const AddComponents &add) noexcept
    {
        if (host->abi < N2_PLUGIN_ABI ||
            host->struct_size < offsetof(n2_host, engine_features) + sizeof(host->engine_features))
        {
            return detail::Fail(error, errorCapacity, "the engine is older than this plugin");
        }
        info->abi = N2_PLUGIN_ABI;
        info->name = name;
        info->version = version;
        detail::host = host;
        try
        {
            Plugin plugin(*host);
            if (plugin.Offers(N2_FEATURE_ENTITIES))
            {
                detail::EngineTypes::Find(*host);
            }
            add(plugin);
            return 0;
        }
        catch (const std::exception &e)
        {
            return detail::Fail(error, errorCapacity, e.what());
        }
        catch (...)
        {
            return detail::Fail(error, errorCapacity, "an exception that is no std::exception");
        }
    }
}

#endif /* N2PLUGIN_HPP */
