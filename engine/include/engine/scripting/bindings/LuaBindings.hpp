#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <sol/sol.hpp>
#include <text/TextLayout.hpp>

#include "engine/scripting/LuaHandles.hpp"

namespace N2Engine::Text
{
    class Font;
}

namespace N2Engine::Rendering
{
    class Material;
    class Mesh;
    class Shader;
    class Texture;
}

namespace N2Engine::Scripting
{
    class LuaRuntime;
    
    namespace Bindings
    {
        /// Marks the current thread as inside a simulation callback (OnFixedUpdate). In a network simulation mode
        /// Time.time and Time.deltaTime then read the tick clock (tick * fixed step, the fixed step) instead of the frame
        /// clock, which differs per peer. Nests; the destructor restores the state, so a Lua error cannot leave it set.
        class SimCallbackScope
        {
        public:
            SimCallbackScope() noexcept;
            ~SimCallbackScope();
            SimCallbackScope(const SimCallbackScope &) = delete;
            SimCallbackScope &operator=(const SimCallbackScope &) = delete;
            [[nodiscard]] static bool Active() noexcept;
        };

        /// Forgets which Time warnings were given: a new simulation session (a simulation mode change) gets them again.
        void ResetSimTimeWarnings() noexcept;
        /// How many Time.unscaledTime warnings have been logged since the process started (tests)
        [[nodiscard]] int SimTimeWarningCount() noexcept;

        // Core systems
        void BindMath(LuaRuntime& runtime);
        void BindCore(LuaRuntime& runtime);
        void BindUtility(LuaRuntime& runtime);

        // Physics
        void BindPhysics(LuaRuntime& runtime);
        void BindPhysics2D(LuaRuntime& runtime);
        void BindNetworkInterest(LuaRuntime& runtime);

        // Audio
        void BindAudio(LuaRuntime& runtime);

        // SaveData (text files in user://saves) and Json (Encode, Decode)
        void BindSaveData(LuaRuntime& runtime);
        // PlayerConfig: the player's start-up settings (player.json: renderer, window mode, vsync)
        void BindPlayerConfig(LuaRuntime& runtime);
        /// The longest save name SaveData accepts
        inline constexpr std::size_t SaveDataMaxNameLength = 64;
        /// The largest save file SaveData writes or reads (1 MiB)
        inline constexpr std::size_t SaveDataMaxBytes = 1024 * 1024;
        /// The deepest nesting Json.Decode turns into tables
        inline constexpr int JsonMaxDepth = 100;

        // Input & Events
        void BindInput(LuaRuntime& runtime);
        void BindEvents(LuaRuntime& runtime);

        // Engine services
        void BindTime(LuaRuntime& runtime);
        // Network.DeclareInputLayout and Network.GetInput (netcode stage B4)
        void BindNetwork(LuaRuntime& runtime);
        void BindDebug(LuaRuntime& runtime);
        // Profiler.Begin, End, Measure and Counter (docs/profiler.html#lua)
        void BindProfiler(LuaRuntime& runtime);
        void BindApplication(LuaRuntime& runtime);
        void BindWindow(LuaRuntime& runtime);
        // Screen.SetTint, Screen.ClearTint and Screen.GetTint: the screen tint of the scene pass (Application::SetScreenTint)
        void BindScreen(LuaRuntime& runtime);
        void BindCamera(LuaRuntime& runtime);

        // Buffer (flat numeric arrays) and Plugins (the functions of the loaded native plugins), docs/scripting-lua.html#native-plugins
        void BindPlugins(LuaRuntime& runtime);
        // Components that scripts can add to GameObjects by name (renderers, physics, audio, LuaComponent)
        void BindComponents(LuaRuntime& runtime);
        // Screen-space UI: RectTransform, Canvas, Image, UIText, Rect and the UI table
        void BindUI(LuaRuntime& runtime);
        // LineRenderer, TrailRenderer, MeshRenderer2D, the Mesh table and ProceduralMesh (docs/meshes.html#lines)
        void BindGeometry2D(LuaRuntime& runtime);
        // Crowd (docs/entities.html#crowd)
        void BindEntities(LuaRuntime& runtime);
        // The NavMesh table, NavMeshSurface and NavAgent (docs/navigation.html)
        void BindNavigation(LuaRuntime& runtime);
        // Animator (docs/animation.html#lua)
        void BindAnimation(LuaRuntime& runtime);
        // The Tween table and SpriteAnimation (docs/tweens.html)
        void BindTweens(LuaRuntime& runtime);
        /// A mesh argument from a script: a ProceduralMesh (Mesh.Create), a built-in name or a mesh asset's path (LoadMeshOrThrow), or
        /// nil (null); anything else is a Lua error naming `caller`
        std::shared_ptr<Rendering::Mesh> MeshArgumentOrThrow(const sol::object& mesh, std::string_view caller);

        /// Text alignments by their scene-file names ("Left", "Center", "Right"; "Top", "Middle", "Bottom",
        /// "Baseline"), for TextRenderer and UIText. Parse* throw (a Lua error at the call site) for any other.
        Text::HorizontalAlign ParseHorizontalAlign(const std::string& name);
        Text::VerticalAlign ParseVerticalAlign(const std::string& name);
        std::string AlignName(Text::HorizontalAlign align);
        std::string AlignName(Text::VerticalAlign align);
        /// A font file through Resources, e.g. "res://fonts/Title.ttf"; throws "<caller>: can't load font ..."
        /// if it doesn't load
        std::shared_ptr<Text::Font> LoadFontOrThrow(const std::string& path, std::string_view caller);
        /// An image file through Resources, e.g. "res://ui/icon.png"; throws "<caller>: can't load texture ..."
        /// if it doesn't load
        std::shared_ptr<Rendering::Texture> LoadTextureOrThrow(const std::string& path, std::string_view caller);
        /// An array of Vector2 from a script; anything else in it is a Lua error naming `caller`
        std::vector<Math::Vector2> ReadVector2Array(const sol::table& points, std::string_view caller);
        /// What scripts see as a texture's path: its res:// (or user://) path for a project asset, else the file
        /// it was loaded from, else "" (a texture made at runtime)
        std::string TexturePathForLua(const Rendering::Texture& texture);
        /// A .mat file through Resources, e.g. "res://materials/crate.mat"; throws "<caller>: can't load material
        /// ..." if it doesn't load
        std::shared_ptr<Rendering::Material> LoadMaterialOrThrow(const std::string& path, std::string_view caller);
        /// A .n2shader file through Resources, e.g. "res://shaders/dissolve.n2shader"; throws "<caller>: can't load shader ..." if it
        /// doesn't load
        std::shared_ptr<Rendering::Shader> LoadShaderOrThrow(const std::string& path, std::string_view caller);
        /// What scripts see as a shader: its res:// path, else the file it was loaded from, else ""
        std::string ShaderPathForLua(const Rendering::Shader& shader);
        /// A MaterialInstance handle on a component's PRIVATE material (Sprite2D, Image or ParticleSystem with a shader): its writes go
        /// straight to it. nil for null (the component has no shader). See MaterialInstance in engine-api.lua
        sol::object PrivateMaterialInstance(sol::this_state state, std::shared_ptr<Rendering::Material> material);
        /// A built-in mesh by name ("Cube", "Sphere", "Quad"), else a mesh asset through Resources by path; throws
        /// "<caller>: can't load mesh ..." if neither
        std::shared_ptr<Rendering::Mesh> LoadMeshOrThrow(const std::string& nameOrPath, std::string_view caller);
        /// What scripts see as a mesh: a built-in's name, else its res:// path, else "" (made at runtime)
        std::string MeshNameForLua(const Rendering::Mesh& mesh);

        /// GameObject:AddComponent("BoxCollider"): the component as its Lua type; raises a Lua error for unknown names
        sol::object AddComponentByName(GameObject& gameObject, const std::string& typeName, sol::this_state state);
        /// GameObject:GetComponent("BoxCollider"): the component, or nil if the object doesn't have one
        sol::object GetComponentByName(const GameObject& gameObject, const std::string& typeName, sol::this_state state);
        /// GameObject:GetComponents("LuaComponent"): every component of that type, in order, as a plain array (maybe empty)
        sol::object GetComponentsByName(const GameObject& gameObject, const std::string& typeName, sol::this_state state);
        /// Names accepted by AddComponent/GetComponent
        std::vector<std::string> GetScriptableComponentNames();
        /// A component as its concrete Lua type when it's one of those, else as Component
        sol::object ComponentToLua(Component& component, lua_State* state);
        /// Lua __eq for components: true for two handles to the same component, whatever their Lua types
        bool SameComponent(const sol::object& a, const sol::object& b);

        /// The OnCollision*/OnTrigger* argument: a copy whose objects are handles, so a script can keep it
        sol::object CollisionToLua(const Physics::Collision& collision, lua_State* state);
        sol::object TriggerToLua(const Physics::Trigger& trigger, lua_State* state);
        /// The OnCollision*2D and OnTrigger*2D arguments, the same way
        sol::object Collision2DToLua(const Physics2D::Collision2D& collision, lua_State* state);
        sol::object Trigger2DToLua(const Physics2D::Trigger2D& trigger, lua_State* state);

        /// Registers a component's Lua type, on ComponentRef<T>: the given members plus Component's own
        template <typename T, typename... Members>
        void BindComponentType(sol::state& lua, const char* name, Members&&... members)
        {
            using Ref = ComponentRef<T>;
            Ref::s_luaName = name;
            lua.new_usertype<Ref>(
                name,
                sol::no_constructor,
                sol::meta_function::equal_to, &SameComponent,

                "IsValid", [](const Ref& ref) { return ref.IsValid(); },
                // Unlike the other methods, fine to call on a destroyed component
                "IsDestroyed", [](const Ref& ref) { return !ref.IsValid(); },
                "IsActive", Forward<Ref, &Component::IsActive>(),
                "SetActive", Forward<Ref, &Component::SetActive>(),
                "GetGameObject", [](const Ref& ref) { return GameObjectRef(ref.Pin()->GetGameObject()); },

                std::forward<Members>(members)...
            );
        }
    }
}
