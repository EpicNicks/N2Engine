---@meta

-- ===== MATH CONSTANTS =====

---@class Math
---@field PI number
---@field TWO_PI number
---@field HALF_PI number
---@field DEG_TO_RAD number
---@field RAD_TO_DEG number
---@field EPSILON number
Math = {}

Math.PI = 3.14159265359
Math.TWO_PI = 6.28318530718
Math.HALF_PI = 1.57079632679
Math.DEG_TO_RAD = 0.01745329251
Math.RAD_TO_DEG = 57.2957795131
Math.EPSILON = 0.00001

-- ===== RANDOM =====

---@class Random
Random = {}

---Generate a random float between 0 and 1
---@return number
function Random.Float() end

---Generate a random number in range [min, max]
---@param min number
---@param max number
---@return number
function Random.Range(min, max) end

---Generate a random integer in range [min, max]
---@param min integer
---@param max integer
---@return integer
function Random.Int(min, max) end

---Generate a random point inside the unit circle
---@return Vector2
function Random.InUnitCircle() end

---Generate a random point on the unit circle
---@return Vector2
function Random.OnUnitCircle() end

---Switch Random.* to the deterministic generator and restart it from `seed` (taken modulo 2^32): the same seed gives
---the same sequence on every platform. One global stream, shared by every script.
---@param seed integer
function Random.Seed(seed) end

---A random stream of its own, independent of Random.* and of every other stream (same as RandomStream(seed))
---@param seed integer Any integer, taken modulo 2^32
---@return RandomStream
function Random.NewStream(seed) end

-- ===== RANDOMSTREAM =====

---An independent, seeded random stream: the algorithm of the seeded global Random, so RandomStream(n) draws what
---Random.* draws after Random.Seed(n), on every platform. Its whole state is one integer (GetState/SetState).
---@class RandomStream
RandomStream = {}

---Create a stream (RandomStream(seed) works too)
---@param seed integer Any integer, taken modulo 2^32
---@return RandomStream
function RandomStream.new(seed) end

---A float in [0, 1)
---@return number
function RandomStream:Float() end

---min + Float() * (max - min), in float (as Random.Range)
---@param min number
---@param max number
---@return number
function RandomStream:Range(min, max) end

---An integer in [min, max], both ends included, without modulo bias; min when max <= min. Both must fit 32 bits.
---@param min integer
---@param max integer
---@return integer
function RandomStream:Int(min, max) end

---A point uniform over the unit disc
---@return Vector2
function RandomStream:InUnitCircle() end

---A point uniform on the unit circle
---@return Vector2
function RandomStream:OnUnitCircle() end

---Restart the stream from `seed` (taken modulo 2^32), as RandomStream(seed) starts
---@param seed integer
function RandomStream:Seed(seed) end

---The whole state: an integer in [0, 2^32). SetState(GetState()) later puts the stream back to this point.
---@return integer
function RandomStream:GetState() end

---Put the stream at a state GetState returned (any integer, taken modulo 2^32)
---@param state integer
function RandomStream:SetState(state) end

---A second, independent stream at the same point
---@return RandomStream
function RandomStream:Clone() end

-- ===== VECTOR2 =====

---@class Vector2
---@field x number
---@field y number
---@field Zero Vector2 Static constant (0, 0)
---@field One Vector2 Static constant (1, 1)
---@field Up Vector2 Static constant (0, 1)
---@field Down Vector2 Static constant (0, -1)
---@field Left Vector2 Static constant (-1, 0)
---@field Right Vector2 Static constant (1, 0)
Vector2 = {}

---Create a new Vector2
---@param x number
---@param y number
---@return Vector2
function Vector2.new(x, y) end

---Dot product
---@param other Vector2
---@return number
function Vector2:Dot(other) end

---Cross product (returns scalar for 2D)
---@param other Vector2
---@return number
function Vector2:Cross(other) end

---Get the length of the vector
---@return number
function Vector2:Length() end

---Get the squared length of the vector
---@return number
function Vector2:LengthSquared() end

---Get a normalized copy of the vector
---@return Vector2
function Vector2:Normalized() end

---Normalize this vector in place
---@return Vector2
function Vector2:Normalize() end

---Distance to another vector
---@param other Vector2
---@return number
function Vector2:Distance(other) end

---Squared distance to another vector
---@param other Vector2
---@return number
function Vector2:DistanceSquared(other) end

---Get the angle of this vector in radians
---@return number
function Vector2:Angle() end

---Get the angle to another vector in radians
---@param other Vector2
---@return number
function Vector2:AngleTo(other) end

---Get a perpendicular vector (counter-clockwise)
---@return Vector2
function Vector2:Perpendicular() end

---Get a perpendicular vector (clockwise)
---@return Vector2
function Vector2:PerpendicularCW() end

---Rotate this vector by angle (radians)
---@param radians number
---@return Vector2
function Vector2:Rotated(radians) end

---Rotate this vector in place
---@param radians number
---@return Vector2
function Vector2:Rotate(radians) end

---Project this vector onto another
---@param onto Vector2
---@return Vector2
function Vector2:Project(onto) end

---Reject this vector from another
---@param onto Vector2
---@return Vector2
function Vector2:Reject(onto) end

---Reflect this vector across a normal
---@param normal Vector2
---@return Vector2
function Vector2:Reflect(normal) end

---Component-wise multiplication
---@param other Vector2
---@return Vector2
function Vector2:Scale(other) end

---Linear interpolation
---@param other Vector2
---@param t number
---@return Vector2
function Vector2:Lerp(other, t) end

---Spherical interpolation
---@param other Vector2
---@param t number
---@return Vector2
function Vector2:Slerp(other, t) end

---Move towards a target
---@param target Vector2
---@param maxDelta number
---@return Vector2
function Vector2:MoveTowards(target, maxDelta) end

---Clamp magnitude to maxLength
---@param maxLength number
---@return Vector2
function Vector2:ClampMagnitude(maxLength) end

---Component-wise min
---@param other Vector2
---@return Vector2
function Vector2:Min(other) end

---Component-wise max
---@param other Vector2
---@return Vector2
function Vector2:Max(other) end

---Clamp components between min and max
---@param min Vector2
---@param max Vector2
---@return Vector2
function Vector2:Clamp(min, max) end

---Floor all components
---@return Vector2
function Vector2:Floor() end

---Ceil all components
---@return Vector2
function Vector2:Ceil() end

---Round all components
---@return Vector2
function Vector2:Round() end

---Absolute value of all components
---@return Vector2
function Vector2:Abs() end

---Sign of all components
---@return Vector2
function Vector2:Sign() end

---Check if vector is zero
---@param tolerance number|nil
---@return boolean
function Vector2:IsZero(tolerance) end

---Check if vector is normalized
---@param tolerance number|nil
---@return boolean
function Vector2:IsNormalized(tolerance) end

---Check if parallel to another vector
---@param other Vector2
---@param tolerance number|nil
---@return boolean
function Vector2:IsParallel(other, tolerance) end

---Check if perpendicular to another vector
---@param other Vector2
---@param tolerance number|nil
---@return boolean
function Vector2:IsPerpendicular(other, tolerance) end

---Create a vector from an angle
---@param radians number
---@return Vector2
function Vector2.FromAngle(radians) end

-- ===== VECTOR3 =====

---@class Vector3
---@field x number
---@field y number
---@field z number
---@field Zero Vector3 Static constant (0, 0, 0)
---@field One Vector3 Static constant (1, 1, 1)
---@field Up Vector3 Static constant (0, 1, 0)
---@field Down Vector3 Static constant (0, -1, 0)
---@field Left Vector3 Static constant (-1, 0, 0)
---@field Right Vector3 Static constant (1, 0, 0)
---@field Forward Vector3 Static constant (0, 0, 1)
---@field Back Vector3 Static constant (0, 0, -1)
Vector3 = {}

---Create a new Vector3
---@param x number
---@param y number
---@param z number
---@return Vector3
function Vector3.new(x, y, z) end

---Dot product
---@param other Vector3
---@return number
function Vector3:Dot(other) end

---Cross product
---@param other Vector3
---@return Vector3
function Vector3:Cross(other) end

---Get the length of the vector
---@return number
function Vector3:Length() end

---Get the squared length of the vector
---@return number
function Vector3:LengthSquared() end

---Get a normalized copy of the vector
---@return Vector3
function Vector3:Normalized() end

---Normalize this vector in place
---@return Vector3
function Vector3:Normalize() end

---Distance to another vector
---@param other Vector3
---@return number
function Vector3:Distance(other) end

---Squared distance to another vector
---@param other Vector3
---@return number
function Vector3:DistanceSquared(other) end

---Get the angle to another vector in radians
---@param other Vector3
---@return number
function Vector3:AngleTo(other) end

---Project this vector onto another
---@param onto Vector3
---@return Vector3
function Vector3:Project(onto) end

---Project this vector onto a plane
---@param planeNormal Vector3
---@return Vector3
function Vector3:ProjectOnPlane(planeNormal) end

---Reject this vector from another
---@param onto Vector3
---@return Vector3
function Vector3:Reject(onto) end

---Reflect this vector across a normal
---@param normal Vector3
---@return Vector3
function Vector3:Reflect(normal) end

---Component-wise multiplication
---@param other Vector3
---@return Vector3
function Vector3:Scale(other) end

---Linear interpolation
---@param other Vector3
---@param t number
---@return Vector3
function Vector3:Lerp(other, t) end

---Spherical interpolation
---@param other Vector3
---@param t number
---@return Vector3
function Vector3:Slerp(other, t) end

---Move towards a target
---@param target Vector3
---@param maxDelta number
---@return Vector3
function Vector3:MoveTowards(target, maxDelta) end

---Clamp magnitude to maxLength
---@param maxLength number
---@return Vector3
function Vector3:ClampMagnitude(maxLength) end

---Get an orthogonal vector
---@return Vector3
function Vector3:GetOrthogonal() end

---Component-wise min
---@param other Vector3
---@return Vector3
function Vector3:Min(other) end

---Component-wise max
---@param other Vector3
---@return Vector3
function Vector3:Max(other) end

---Clamp components between min and max
---@param min Vector3
---@param max Vector3
---@return Vector3
function Vector3:Clamp(min, max) end

---Floor all components
---@return Vector3
function Vector3:Floor() end

---Ceil all components
---@return Vector3
function Vector3:Ceil() end

---Round all components
---@return Vector3
function Vector3:Round() end

---Absolute value of all components
---@return Vector3
function Vector3:Abs() end

---Sign of all components
---@return Vector3
function Vector3:Sign() end

---Check if vector is zero
---@param tolerance number|nil
---@return boolean
function Vector3:IsZero(tolerance) end

---Check if vector is normalized
---@param tolerance number|nil
---@return boolean
function Vector3:IsNormalized(tolerance) end

---Check if parallel to another vector
---@param other Vector3
---@param tolerance number|nil
---@return boolean
function Vector3:IsParallel(other, tolerance) end

---Check if perpendicular to another vector
---@param other Vector3
---@param tolerance number|nil
---@return boolean
function Vector3:IsPerpendicular(other, tolerance) end

-- ===== VECTOR4 =====

---@class Vector4
---@field w number
---@field x number
---@field y number
---@field z number
---@field Zero Vector4 Static constant (0, 0, 0, 0)
---@field One Vector4 Static constant (1, 1, 1, 1)
Vector4 = {}

---Create a new Vector4
---@param w number
---@param x number
---@param y number
---@param z number
---@return Vector4
function Vector4.new(w, x, y, z) end

---Dot product
---@param other Vector4
---@return number
function Vector4:Dot(other) end

---Get the length of the vector
---@return number
function Vector4:Length() end

---Get the squared length of the vector
---@return number
function Vector4:LengthSquared() end

---Get a normalized copy of the vector
---@return Vector4
function Vector4:Normalized() end

---Normalize this vector in place
---@return Vector4
function Vector4:Normalize() end

---Distance to another vector
---@param other Vector4
---@return number
function Vector4:Distance(other) end

---Squared distance to another vector
---@param other Vector4
---@return number
function Vector4:DistanceSquared(other) end

-- ===== QUATERNION =====

---@class Quaternion
---@field w number
---@field x number
---@field y number
---@field z number
---@field Identity Quaternion Static constant identity quaternion
Quaternion = {}

---Create a new Quaternion
---@param w number
---@param x number
---@param y number
---@param z number
---@return Quaternion
function Quaternion.new(w, x, y, z) end

---Create a quaternion from axis and angle
---@param axis Vector3
---@param angle number Angle in radians
---@return Quaternion
function Quaternion.FromAxisAngle(axis, angle) end

---Create a quaternion from Euler angles
---@param pitch number
---@param yaw number
---@param roll number
---@return Quaternion
function Quaternion.FromEulerAngles(pitch, yaw, roll) end

---Create a look rotation
---@param forward Vector3
---@param up Vector3
---@return Quaternion
function Quaternion.LookRotation(forward, up) end

---Spherical linear interpolation
---@param a Quaternion
---@param b Quaternion
---@param t number
---@return Quaternion
function Quaternion.Slerp(a, b, t) end

---Linear interpolation
---@param a Quaternion
---@param b Quaternion
---@param t number
---@return Quaternion
function Quaternion.Lerp(a, b, t) end

---Get the length of the quaternion
---@return number
function Quaternion:Length() end

---Get the squared length of the quaternion
---@return number
function Quaternion:LengthSquared() end

---Get a normalized copy of the quaternion
---@return Quaternion
function Quaternion:Normalized() end

---Normalize this quaternion in place
---@return Quaternion
function Quaternion:Normalize() end

---Get the conjugate
---@return Quaternion
function Quaternion:Conjugate() end

---Get the inverse
---@return Quaternion
function Quaternion:Inverse() end

---Dot product
---@param other Quaternion
---@return number
function Quaternion:Dot(other) end

---Get angle to another quaternion
---@param other Quaternion
---@return number
function Quaternion:Angle(other) end

---Rotate a vector
---@param vector Vector3
---@return Vector3
function Quaternion:Rotate(vector) end

---Convert to Euler angles
---@return Vector3
function Quaternion:ToEulerAngles() end

---Convert to 4x4 matrix
---@return Matrix4
function Quaternion:ToMatrix() end

---Check if normalized
---@param tolerance number|nil
---@return boolean
function Quaternion:IsNormalized(tolerance) end

---Check if identity
---@param tolerance number|nil
---@return boolean
function Quaternion:IsIdentity(tolerance) end

-- ===== MATRIX4 =====

---@class Matrix4
Matrix4 = {}

---Create an identity matrix
---@return Matrix4
function Matrix4.Identity() end

---Create a translation matrix
---@param translation Vector3
---@return Matrix4
function Matrix4.Translation(translation) end

---Create a scale matrix
---@param sx number
---@param sy number
---@param sz number
---@return Matrix4
function Matrix4.Scale(sx, sy, sz) end

---Create a rotation matrix around X axis
---@param angle number Angle in radians
---@return Matrix4
function Matrix4.RotationX(angle) end

---Create a rotation matrix around Y axis
---@param angle number Angle in radians
---@return Matrix4
function Matrix4.RotationY(angle) end

---Create a rotation matrix around Z axis
---@param angle number Angle in radians
---@return Matrix4
function Matrix4.RotationZ(angle) end

---Transform a point
---@param point Vector3
---@return Vector3
function Matrix4:TransformPoint(point) end

---Get the transpose
---@return Matrix4
function Matrix4:transpose() end

---Get the inverse
---@return Matrix4
function Matrix4:inverse() end

---Get the determinant
---@return number
function Matrix4:determinant() end

-- ===== COLOR =====

---@class Color
---@field r number Red component (0-1)
---@field g number Green component (0-1)
---@field b number Blue component (0-1)
---@field a number Alpha component (0-1)
---@field White Color Static constant
---@field Black Color Static constant
---@field Red Color Static constant
---@field Green Color Static constant
---@field Blue Color Static constant
---@field Cyan Color Static constant
---@field Yellow Color Static constant
---@field Magenta Color Static constant
---@field Transparent Color Static constant
Color = {}

---Create a new color
---@param r number
---@param g number
---@param b number
---@param a number
---@return Color
function Color.new(r, g, b, a) end

---Create a color from a hex value
---@param hexValue integer
---@return Color
function Color.FromHex(hexValue) end

---Convert color to hex value
---@return integer
function Color:ToHex() end

-- ===== CORE OBJECTS =====

-- GameObjects, components and Positionables are references a script may keep (in self, a global or a
-- closure). They keep working throughout a teardown (OnDisable/OnDestroy of a destroy, a scene switch or a
-- removed component, including references to other objects torn down at the same time). Once it's over,
-- calling a method on one raises "attempt to use a destroyed ..." instead of crashing; check IsValid() when
-- a kept reference may have outlived its object. Two references to the same object compare equal with ==.
-- A reference doesn't keep its object alive, except the one a script created it with (GameObject.Create)
-- or detached it with (RemoveChild, RemoveRootGameObject), until it's added to a parent or scene again.
-- RemoveChild only takes ownership when the detached object isn't then a root of its scene (the scene owns it).
-- Other references to the same object stay weak. Don't keep that owning reference in the object's own script
-- (use self.gameObject there): while the object is in no scene, it would keep itself alive forever.
-- Scenes, ActionMaps and InputActions are references too, valid until the engine frees them (see each).

---@class Positionable
Positionable = {}

---False once its GameObject is destroyed; the other methods then raise an error
---@return boolean
function Positionable:IsValid() end

---Get world position
---@return Vector3
function Positionable:GetPosition() end

---Set world position
---@param pos Vector3
function Positionable:SetPosition(pos) end

---Get world rotation
---@return Quaternion
function Positionable:GetRotation() end

---Set world rotation
---@param rot Quaternion
function Positionable:SetRotation(rot) end

---Get world scale
---@return Vector3
function Positionable:GetScale() end

---Set world scale
---@param scale Vector3
function Positionable:SetScale(scale) end

---Get the position relative to the parent's Positionable (the world position for a root object)
---@return Vector3
function Positionable:GetLocalPosition() end

---Set the position relative to the parent's Positionable
---@param pos Vector3
function Positionable:SetLocalPosition(pos) end

---Get the rotation relative to the parent's Positionable
---@return Quaternion
function Positionable:GetLocalRotation() end

---Set the rotation relative to the parent's Positionable
---@param rot Quaternion
function Positionable:SetLocalRotation(rot) end

---Get the scale relative to the parent's Positionable
---@return Vector3
function Positionable:GetLocalScale() end

---Set the scale relative to the parent's Positionable
---@param scale Vector3
function Positionable:SetLocalScale(scale) end

---Get forward direction
---@return Vector3
function Positionable:GetForward() end

---Get right direction
---@return Vector3
function Positionable:GetRight() end

---Get up direction
---@return Vector3
function Positionable:GetUp() end

---@class GameObject
---@overload fun(name?: string): GameObject
GameObject = {}

---Create a new GameObject (same as calling GameObject(name)). Add it to a scene with Scene:AddRootGameObject.
---@param name? string Defaults to "GameObject"
---@return GameObject
function GameObject.Create(name) end

---False once this GameObject is destroyed (after the end-of-frame teardown following Destroy); the other
---methods then raise an error
---@return boolean
function GameObject:IsValid() end

---Get the name of this GameObject
---@return string
function GameObject:GetName() end

---The object's UUID as text (what a .prefab's {"ref": uuid} fields name; a prefab instance's ids are renumbered)
---@return string
function GameObject:GetUUID() end

---Set the name of this GameObject
---@param name string
function GameObject:SetName(name) end

---The tag of this GameObject ("Untagged" unless set)
---@return string
function GameObject:GetTag() end

---Set the tag of this GameObject (any string; saved with the scene)
---@param tag string
function GameObject:SetTag(tag) end

---Whether this GameObject's tag is exactly tag (case-sensitive)
---@param tag string
---@return boolean
function GameObject:CompareTag(tag) end

---The layer of this GameObject, 0..31 (0, Default, unless set; see Layers)
---@return integer
function GameObject:GetLayer() end

---Move this GameObject to a layer (saved with the scene). Its colliders change layer straight away;
---children keep their own layer. Values outside 0..31 are clamped, with a warning.
---@param layer integer
function GameObject:SetLayer(layer) end

---Set the layer of this GameObject and all its descendants
---@param layer integer
function GameObject:SetLayerRecursive(layer) end

---Check if this GameObject is active
---@return boolean
function GameObject:IsActive() end

---Set whether this GameObject is active
---@param active boolean
function GameObject:SetActive(active) end

---Get the positionable component
---@return Positionable|nil
function GameObject:GetPositionable() end

---Check if this GameObject has a positionable
---@return boolean
function GameObject:HasPositionable() end

---Give the object a positionable (a position, rotation and scale) if it has none. GameObject.Create makes an object
---without one. The renderers, colliders, rigidbodies, CharacterController and SoftBody add it as AddComponent makes
---them; AudioSource and Light add it only later, when they first need it
function GameObject:CreatePositionable() end

---Add a child GameObject
---@param child GameObject
function GameObject:AddChild(child) end

---Remove a child GameObject
---@param child GameObject
function GameObject:RemoveChild(child) end

---Get the parent GameObject
---@return GameObject|nil
function GameObject:GetParent() end

---The prefab this object is an instance of (set by Prefab.Instantiate and by the editor's Instantiate), nil for none
---@return Prefab|nil
function GameObject:GetPrefab() end

---Find a child by name
---@param name string
---@return GameObject|nil
function GameObject:FindChild(name) end

---Find a child recursively by name
---@param name string
---@return GameObject|nil
function GameObject:FindChildRecursive(name) end

---The number of direct children
---@return integer
function GameObject:GetChildCount() end

---The direct child at a 1-based sibling index, nil out of range
---@param index integer
---@return GameObject|nil
function GameObject:GetChild(index) end

---The direct children in sibling order, as a plain array (a snapshot, not a live view)
---@return GameObject[]
function GameObject:GetChildren() end

---Destroy this GameObject (does nothing if it's already destroyed)
function GameObject:Destroy() end

---Add a component by type name and return it.
---Types: "Rigidbody", "BoxCollider", "SphereCollider", "CapsuleCollider", "CharacterController", "Joint", "Rigidbody2D", "BoxCollider2D",
---"CircleCollider2D", "PolygonCollider2D", "Joint2D", "CubeRenderer",
---"SphereRenderer", "QuadRenderer", "Sprite2D", "MeshRenderer", "TextRenderer", "ParticleSystem", "LineRenderer", "TrailRenderer", "MeshRenderer2D",
---"SpriteAnimation", "Crowd", "NavMeshSurface", "NavAgent", "Animator", "SoftBody", "Light", "AudioSource", "AudioListener",
---"LuaComponent", "RectTransform", "Canvas", "Image", "UIText", "Button", "RectMask", "ScrollView", "Slider", "HorizontalLayoutGroup", "VerticalLayoutGroup", "GridLayoutGroup",
---"LayoutElement", "ContentSizeFitter". Unknown names raise an error.
---@param typeName string
---@return Component
function GameObject:AddComponent(typeName) end

---Get a component by type name (same names as AddComponent), or a native plugin's by "<plugin>.<component>" as a
---PluginComponent (nil when its plugin is not loaded)
---@param typeName string
---@return Component|nil nil when the object has no component of that type
function GameObject:GetComponent(typeName) end

---Every component of a type, in the object's order (GetComponent's is the first), as a plain array, empty for none
---(same names as AddComponent, or a native plugin's "<plugin>.<component>")
---@param typeName string
---@return Component[]
function GameObject:GetComponents(typeName) end

---The instance table (self) of the first LuaComponent here whose script runs, or of the first running `path`.
---How one script calls another: obj:GetScript("res://scripts/Enemy.lua"):Damage(1)
---@param path string|nil e.g. "res://scripts/Enemy.lua"
---@return table|nil
function GameObject:GetScript(path) end

---A 1 x 1 x 1 cube (the built-in "Cube" mesh), unlit in its colour unless it has a material.
---Opaque: a translucent colour doesn't blend; give it a material with alphaMode "blend" for that.
---@class CubeRenderer : Component
CubeRenderer = {}

---@param color Color
function CubeRenderer:SetColor(color) end

---@return Color
function CubeRenderer:GetColor() end

---@param size Vector3
function CubeRenderer:SetSize(size) end

---@return Vector3
function CubeRenderer:GetSize() end

---A .mat file the cube draws with, tinted by its colour; nil goes back to unlit in the colour.
---Raises an error (keeping the current material) if it doesn't load.
---@param path string|nil e.g. "res://materials/crate.mat"
function CubeRenderer:SetMaterial(path) end

---@return string|nil path nil without a material
function CubeRenderer:GetMaterial() end

---The material as a copy-on-write runtime handle (see MeshRenderer:GetMaterialInstance); SphereRenderer and QuadRenderer have it too
---@return MaterialInstance|nil instance nil without a material
function CubeRenderer:GetMaterialInstance() end

---A sphere of diameter 1 (the built-in "Sphere" mesh at the default subdivision), unlit in its colour unless it
---has a material
---@class SphereRenderer : Component
SphereRenderer = {}

---@param color Color
function SphereRenderer:SetColor(color) end

---@return Color
function SphereRenderer:GetColor() end

---@param radius number
function SphereRenderer:SetRadius(radius) end

---@return number
function SphereRenderer:GetRadius() end

---Mesh quality (16 x 32 by default); takes effect on the next draw
---@param latitude integer
---@param longitude integer
function SphereRenderer:SetSubdivision(latitude, longitude) end

---@param path string|nil a .mat file, or nil for unlit in the colour
function SphereRenderer:SetMaterial(path) end

---@return string|nil
function SphereRenderer:GetMaterial() end

---A 1 x 1 quad on the object's x/y plane, facing +Z (the built-in "Quad" mesh), unlit in its colour unless it
---has a material
---@class QuadRenderer : Component
QuadRenderer = {}

---@param color Color
function QuadRenderer:SetColor(color) end

---@return Color
function QuadRenderer:GetColor() end

---@param size Vector3
function QuadRenderer:SetSize(size) end

---@return Vector3
function QuadRenderer:GetSize() end

---@param path string|nil a .mat file, or nil for unlit in the colour
function QuadRenderer:SetMaterial(path) end

---@return string|nil
function QuadRenderer:GetMaterial() end

---Draws a mesh with one material per submesh. An empty slot draws lit white. Blend materials draw in the
---Transparent queue, the rest in the Opaque queue.
---@class MeshRenderer : Component
MeshRenderer = {}

---A built-in mesh by name, a mesh asset's path (a model's mesh is "<model path>#<key>") or a ProceduralMesh (Mesh.Create);
---nil clears it. Raises an error (keeping the current mesh) if it doesn't load.
---@param nameOrPath string|ProceduralMesh|nil "Cube", "Sphere", "Quad", or e.g. "res://models/robot.glb#mesh/Body"
function MeshRenderer:SetMesh(nameOrPath) end

---@return string|nil nameOrPath the built-in's name or the asset's path ("res://models/robot.glb#mesh/Body" for a
---model's mesh, "" for a mesh made at runtime); nil without a mesh
function MeshRenderer:GetMesh() end

---The number of material slots that draw: the mesh's submesh count (0 without a mesh)
---@return integer
function MeshRenderer:GetMaterialCount() end

---Sets material slot `index` (1-based) to a .mat file or a model's material ("res://models/robot.glb#material/Paint"),
---or empties it with nil. Raises an error (keeping the slot) if it doesn't load.
---@param index integer
---@param path string|nil
function MeshRenderer:SetMaterial(index, path) end

---@param index integer 1-based
---@return string|nil path nil for an empty slot
function MeshRenderer:GetMaterial(index) end

---Slot `index`'s material as a handle you can change at runtime (a user shader's parameters). Copy-on-write: your first change
---clones the .mat's material into this slot, so no other object that uses the same .mat changes. Runtime only: nothing you set is
---saved, replicated, or part of any state hash.
---@param index integer 1-based
---@return MaterialInstance|nil instance nil for an empty slot
function MeshRenderer:GetMaterialInstance(index) end

---The mesh's bounds in its own space (before the object's transform)
---@return BoundingBox|nil nil without a mesh
function MeshRenderer:GetBounds() end

---A light the lit shaders use. Every active Light in the scene is collected each frame; a scene with none is lit by
---a default directional light from the upper left and slightly behind (direction (0.5, -1, 0.3)).
---@class Light : Component
Light = {}

---@param type "Directional"|"Point"|"Spot" an unknown name raises an error and changes nothing
function Light:SetType(type) end

---@return "Directional"|"Point"|"Spot"
function Light:GetType() end

---A directional light's direction of travel in world space, e.g. Vector3(0.4, -0.6, -0.7) shines down and away
---from a camera on +Z (need not be normalized; default (0, -1, 0))
---@param direction Vector3
function Light:SetDirection(direction) end

---@return Vector3
function Light:GetDirection() end

---@param color Color r, g and b are used; alpha is ignored
function Light:SetColor(color) end

---@return Color alpha 1
function Light:GetColor() end

---@param intensity number default 1
function Light:SetIntensity(intensity) end

---@return number
function Light:GetIntensity() end

---@param range number point and spot lights: how far the light reaches, in world units (default 10)
function Light:SetRange(range) end

---@return number
function Light:GetRange() end

---Emits and draws particles: small camera-facing quads that start at the object, fly under gravity and fade away
---(see docs/particles.html). Particles exist only while the scene plays, are never saved, and freeze while the time
---scale is 0. Settings apply at once, except Backend, MaxParticles and Seed, which are read when the system starts.
---@class ParticleSystem : Component
ParticleSystem = {}

---Starts emitting: the emission rate, and the burst once
function ParticleSystem:Play() end

---Draw with a user shader (a .n2shader asset) instead of the built-in one; nil goes back and forgets the parameter values. All the particles are one mesh, so one material serves them all: each particle's colour reaches the shader as n2_Color. Runtime only: not saved in the scene, a prefab, a snapshot or any state hash.
---@param path string|nil a res:// path to a .n2shader
function ParticleSystem:SetShader(path) end
---@return string|nil path the shader's path, nil for the built-in one
function ParticleSystem:GetShader() end
---The shader's parameters, as a MaterialInstance on this component's own material (nothing else shares it). nil when there is no shader.
---@return MaterialInstance|nil instance
function ParticleSystem:GetMaterialInstance() end

---Stops emitting; the particles already flying finish their lives
function ParticleSystem:Stop() end

---Removes every particle
function ParticleSystem:Clear() end

---Starts `count` particles now, playing or not. Particles beyond maxParticles are dropped (one warning in the log).
---They start at the object's pose at the call: a burst right after the object moved, in the same frame, starts at the new position.
---@param count integer
function ParticleSystem:EmitBurst(count) end

---Removes the living particles inside a circle in the XY plane, at any depth (the 2D case). Emission is unaffected.
---@param center Vector2|Vector3 a Vector3's z is ignored
---@param radius number
---@return integer killed how many it removed (0 before the system has started)
function ParticleSystem:KillInCircle(center, radius) end

---Removes the living particles inside a sphere
---@param center Vector3
---@param radius number
---@return integer killed
function ParticleSystem:KillInSphere(center, radius) end

---Removes the living particles inside the box between two corners, along the world axes (corners in any order)
---@param cornerA Vector3
---@param cornerB Vector3
---@return integer killed
function ParticleSystem:KillInBox(cornerA, cornerB) end

---@class ParticleInfo
---@field position Vector3 world position
---@field velocity Vector3 world units per second (estimated on the WebGPU backend)
---@field age number the age as a fraction of the lifetime, 0 to 1
---@field rotation number degrees

---A copy of the living particles, at most `max` of them and at most 1024 a call
---@param max integer|nil default 1024
---@return ParticleInfo[]
function ParticleSystem:GetParticles(max) end

---@return boolean
function ParticleSystem:IsPlaying() end

---@return integer living particles
function ParticleSystem:GetAliveCount() end

---The backend that simulates this system: "CPU", "PhysX" (the PhysX GPU particle backend) or "WebGPU" (the WebGPU compute backend, on the WebGPU renderer as in the browser)
---@return "CPU"|"PhysX"|"WebGPU"|nil nil until the system has started (the scene is playing)
function ParticleSystem:GetActiveBackend() end

---@param backend "Auto"|"PhysX"|"CPU"|"WebGPU" Auto: PhysX when the GPU physics scene is up, else WebGPU when the renderer is WebGPU (the browser) and physics.gpu is auto or on (and physics.deterministic off), else CPU. PhysX and WebGPU fall back to CPU, with one warning, where that backend is not there. Read when the system starts. An unknown name raises an error.
function ParticleSystem:SetBackend(backend) end

---@return "Auto"|"PhysX"|"CPU"|"WebGPU" what was asked for (GetActiveBackend says what is used)
function ParticleSystem:GetBackend() end

---@param material "Water"|"Sand"|"Smoke" what the particles are made of on the PhysX and WebGPU backends (a PBD material preset: Water flows and pools, Sand piles up, Smoke drifts); the CPU backend ignores it. Read when the system starts. An unknown name raises an error.
function ParticleSystem:SetPbdMaterial(material) end

---@return "Water"|"Sand"|"Smoke"
function ParticleSystem:GetPbdMaterial() end

---@param playOnAwake boolean emit as soon as the system starts (default true)
function ParticleSystem:SetPlayOnAwake(playOnAwake) end

---@return boolean
function ParticleSystem:GetPlayOnAwake() end

---@param maxParticles integer the most particles alive at once (default 1000, at most 100000); more are dropped
function ParticleSystem:SetMaxParticles(maxParticles) end

---@return integer
function ParticleSystem:GetMaxParticles() end

---@param seed integer the same seed gives the same particles (default 1)
function ParticleSystem:SetSeed(seed) end

---@return integer
function ParticleSystem:GetSeed() end

---@param rate number particles per second while playing (default 20)
function ParticleSystem:SetEmissionRate(rate) end

---@return number
function ParticleSystem:GetEmissionRate() end

---@param count integer particles started at once by every Play (default 0)
function ParticleSystem:SetBurstCount(count) end

---@return integer
function ParticleSystem:GetBurstCount() end

---@param shape "Cone"|"Sphere"|"Circle"|"Edge"|"Box" a cone along the object's +Y axis, a sphere, a disc in the XY plane moving outwards in it (2D), a line along X of length 2 * radius moving along +Y within the cone angle in the XY plane (2D), or a box of BoxSize moving within the cone (default Cone). An unknown name raises an error.
function ParticleSystem:SetShape(shape) end

---@return "Cone"|"Sphere"|"Circle"|"Edge"|"Box"
function ParticleSystem:GetShape() end

---@param fromEdge boolean start on the shape's outline (the cone's rim, the sphere's surface, the circle's rim, the box's faces) instead of inside it (default false)
function ParticleSystem:SetEmitFromEdge(fromEdge) end

---@return boolean
function ParticleSystem:GetEmitFromEdge() end

---@param size Vector3 the Box shape's full size along the object's local axes (default 1, 1, 1)
function ParticleSystem:SetBoxSize(size) end

---@return Vector3
function ParticleSystem:GetBoxSize() end

---Each particle's start rotation is picked from this range; it turns the quad (not a Stretched one)
---@param min number degrees (default 0)
---@param max number degrees (default 0)
function ParticleSystem:SetStartRotation(min, max) end

---@return number min
---@return number max
function ParticleSystem:GetStartRotation() end

---Each particle's angular velocity is picked from this range
---@param min number degrees per second (default 0)
---@param max number degrees per second (default 0)
function ParticleSystem:SetAngularVelocity(min, max) end

---@return number min
---@return number max
function ParticleSystem:GetAngularVelocity() end

---@param radius number the cone's base disc, or the sphere, in world units (default 0)
function ParticleSystem:SetShapeRadius(radius) end

---@return number
function ParticleSystem:GetShapeRadius() end

---@param angle number the cone's half angle in degrees (default 25)
function ParticleSystem:SetConeAngle(angle) end

---@return number
function ParticleSystem:GetConeAngle() end

---Each particle's lifetime is picked from this range when it starts
---@param min number seconds (default 1)
---@param max number seconds (default 2)
function ParticleSystem:SetLifetime(min, max) end

---@return number min
---@return number max
function ParticleSystem:GetLifetime() end

---Each particle's start speed is picked from this range
---@param min number world units per second (default 2)
---@param max number world units per second (default 4)
function ParticleSystem:SetSpeed(min, max) end

---@return number min
---@return number max
function ParticleSystem:GetSpeed() end

---A particle's quad edge goes from `start` to `end` over its life
---@param start number world units (default 0.2)
---@param end_ number world units (default 0.05)
function ParticleSystem:SetSize(start, end_) end

---@return number start
---@return number end
function ParticleSystem:GetSize() end

---@param color Color the colour at birth (default white)
function ParticleSystem:SetStartColor(color) end

---@return Color
function ParticleSystem:GetStartColor() end

---@param color Color the colour at death; alpha 0 fades the particle out (default white, alpha 0)
function ParticleSystem:SetEndColor(color) end

---@return Color
function ParticleSystem:GetEndColor() end

---@param scale number multiplies the world gravity (default 1; 0 floats)
function ParticleSystem:SetGravityScale(scale) end

---@return number
function ParticleSystem:GetGravityScale() end

---@param drag number the share of the velocity lost per second (default 0)
function ParticleSystem:SetDrag(drag) end

---@return number
function ParticleSystem:GetDrag() end

---Particles bounce off the plane y = height (world space), the only collision the CPU backend does
---@param enabled boolean default false
---@param height number default 0
---@param bounce number the share of its speed a particle keeps, 0 to 1 (default 0.3)
function ParticleSystem:SetGround(enabled, height, bounce) end

---Each particle collides with the scene's colliders (CPU backend; a ray cast per particle per fixed step). Set it
---before the system starts, so that it runs on the CPU backend
---@param with2D boolean 2D colliders, in the XY plane
---@param with3D boolean 3D colliders
function ParticleSystem:SetColliderCollision(with2D, with3D) end
---@return boolean with2D
---@return boolean with3D
function ParticleSystem:GetColliderCollision() end
---@param radius number a particle's radius in world units (default 0)
---@param bounce number share of the speed into a surface turned back, 0 to 1 (default 0.3, shared with the ground)
---@param dampen number share of the speed along a surface lost at a hit, 0 to 1 (default 0)
---@param lifetimeLoss number share of its lifetime a particle loses at a hit; 1 removes it (default 0)
function ParticleSystem:SetCollisionResponse(radius, bounce, dampen, lifetimeLoss) end
---@return number radius
---@return number bounce
---@return number dampen
---@return number lifetimeLoss
function ParticleSystem:GetCollisionResponse() end
---@param mask integer the layers particles collide with (default: all but IgnoreRaycast)
function ParticleSystem:SetCollisionLayers(mask) end
---@return integer
function ParticleSystem:GetCollisionLayers() end
---@return integer how many collisions the last fixed step had
function ParticleSystem:GetCollisionCount() end
---The last fixed step's collisions, at most 64
---@return {position: Vector3, normal: Vector3, gameObject: GameObject?}[]
function ParticleSystem:GetCollisions() end

---@return boolean enabled
---@return number height
---@return number bounce
function ParticleSystem:GetGround() end

---@param mode "Alpha"|"Additive" Additive adds the particles to the picture (drawn as Alpha by the software renderer, which can't blend)
function ParticleSystem:SetBlendMode(mode) end

---@return "Alpha"|"Additive"
function ParticleSystem:GetBlendMode() end

---@param mode "Billboard"|"Stretched"|"HorizontalBillboard"|"VerticalBillboard" Billboard faces the camera (default); Stretched stretches along the velocity; HorizontalBillboard lies flat facing up; VerticalBillboard stands upright and turns about Y to the camera. An unknown name raises an error.
function ParticleSystem:SetRenderMode(mode) end

---@return "Billboard"|"Stretched"|"HorizontalBillboard"|"VerticalBillboard"
function ParticleSystem:GetRenderMode() end

---Stretched: the quad's length is size * lengthScale + speed * speedScale (its width is the size)
---@param lengthScale number default 2
---@param speedScale number default 0
function ParticleSystem:SetStretch(lengthScale, speedScale) end

---@return number lengthScale
---@return number speedScale
function ParticleSystem:GetStretch() end

---@param path string|nil an image file, e.g. "res://particles/spark.png"; nil draws plain colours. A path that doesn't load raises an error and keeps the current texture.
function ParticleSystem:SetTexture(path) end

---@return string|nil the texture's path, nil without one
function ParticleSystem:GetTexture() end

---Makes the MeshRenderer on the same object a soft body that squashes and wobbles under gravity (see
---docs/soft-bodies.html). Needs a MeshRenderer with a mesh and no Rigidbody on the object. The body exists only while
---the scene plays, is never saved, and freezes while the time scale is 0. Settings apply at once, except Backend and
---Resolution, which are read when the body starts; Reset restarts it.
---@class SoftBody : Component
SoftBody = {}

---Adds a velocity to the whole body; does nothing before it started
---@param velocity Vector3 world units per second
function SoftBody:AddVelocity(velocity) end

---Puts the body back to its rest shape at the object's current pose, at rest (it restarts, so the backend is chosen again)
function SoftBody:Reset() end

---@return string name "CPU", "PhysX" or "WebGPU": the backend simulating the body; "" when it is inert (no MeshRenderer, a Rigidbody, a mesh that can't be tetrahedralised) or hasn't started
function SoftBody:GetActiveBackendName() end

---@param backend "Auto"|"PhysX"|"CPU"|"WebGPU" Auto: the PhysX GPU backend when there is one, else WebGPU when the renderer is WebGPU (the browser) and physics.gpu is auto or on (and physics.deterministic off), else CPU. PhysX and WebGPU fall back to CPU, with one warning, where that backend is not there. Read when the body starts. An unknown name raises an error.
function SoftBody:SetBackend(backend) end

---@return "Auto"|"PhysX"|"CPU"|"WebGPU"
function SoftBody:GetBackend() end

---@param resolution integer voxels along the longest axis of the mesh, 2 to 32 (default 10). Read when the body starts.
function SoftBody:SetResolution(resolution) end

---@return integer
function SoftBody:GetResolution() end

---@param density number mass per unit volume in kg/m^3 (default 1000)
function SoftBody:SetDensity(density) end

---@return number
function SoftBody:GetDensity() end

---@param stiffness number Young's modulus in pascals (default 100000; rubber is about 1e6)
function SoftBody:SetStiffness(stiffness) end

---@return number
function SoftBody:GetStiffness() end

---@param poisson number Poisson's ratio, 0 to 0.49: how much the body keeps its volume (default 0.3)
function SoftBody:SetPoisson(poisson) end

---@return number
function SoftBody:GetPoisson() end

---@param damping number velocity decay in 1/s (default 0.1)
function SoftBody:SetDamping(damping) end

---@return number
function SoftBody:GetDamping() end

---@param friction number friction against the ground, 0 to 1 (default 0.5)
function SoftBody:SetFriction(friction) end

---@return number
function SoftBody:GetFriction() end

---@param iterations integer solver iterations in each of the CPU backend's 4 sub-steps (default 2)
function SoftBody:SetSolverIterations(iterations) end

---@return integer
function SoftBody:GetSolverIterations() end

---The body rests on the plane y = height (world space), the only collision the CPU backend does
---@param enabled boolean default false
---@param height number default 0
function SoftBody:SetGround(enabled, height) end

---@return boolean enabled
---@return number height
function SoftBody:GetGround() end

---Used only by the PhysX backend (a later stage); the CPU backend ignores it
---@param model "CoRotational"|"NeoHookean"
function SoftBody:SetMaterialModel(model) end

---@return "CoRotational"|"NeoHookean"
function SoftBody:GetMaterialModel() end

---Used only by the PhysX backend (a later stage); the CPU backend ignores it
---@param enabled boolean
function SoftBody:SetSelfCollision(enabled) end

---@return boolean
function SoftBody:GetSelfCollision() end

---A material's values at runtime. `Material.Load(path)` is the shared asset: a change through it shows on every object that uses the .mat. For one
---object's own values use `renderer:GetMaterialInstance(slot)`, which copies on the first change. The names are the parameters the .mat's
---`.n2shader` declares; a name or setter that doesn't fit logs one warning and returns false. Changes are runtime only.
---@class MaterialInstance
MaterialInstance = {}

---@param name string
---@param value number
---@return boolean ok
function MaterialInstance:SetFloat(name, value) end

---@param name string
---@param value integer an int parameter, or a bool one (nonzero is true)
---@return boolean ok
function MaterialInstance:SetInt(name, value) end

---@return boolean ok
function MaterialInstance:SetVec2(name, x, y) end

---@return boolean ok
function MaterialInstance:SetVec3(name, x, y, z) end

---@return boolean ok
function MaterialInstance:SetVec4(name, x, y, z, w) end

---A mat3 parameter from nine numbers, row by row (row 0 first). The parameter starts as the identity matrix.
---@param name string
---@param rows number[] 9 numbers
---@return boolean ok
function MaterialInstance:SetMat3(name, rows) end

---A mat4 parameter from sixteen numbers, row by row (row 0 first). The parameter starts as the identity matrix.
---@param name string
---@param rows number[] 16 numbers
---@return boolean ok
function MaterialInstance:SetMat4(name, rows) end

---@param name string
---@param color Color
---@return boolean ok
function MaterialInstance:SetColor(name, color) end

---A texture parameter; nil clears it (the shader's default). Raises an error if the texture doesn't load.
---@param name string
---@param path string|nil e.g. "res://textures/noise.png"
---@return boolean ok
function MaterialInstance:SetTexture(name, path) end

---@param name string
---@return number|nil value nil for a name the shader doesn't declare or a texture parameter
function MaterialInstance:GetFloat(name) end

---@return string|nil path the .mat's path
function MaterialInstance:GetPath() end

---@class MaterialStatic
Material = {}

---The shared material of a .mat file (a model's "res://models/robot.glb#material/Paint" works too). Raises an error if it doesn't load.
---@param path string
---@return MaterialInstance
function Material.Load(path) end

---3D model files (.glb, .gltf; .fbx and .obj when the engine is built with N2ENGINE_MODEL_UFBX): see docs/meshes.html#models
Model = {}

---A new instance of a model's hierarchy: a root object (named after the file) with one child object per node,
---each with its node's name and local transform, and a MeshRenderer for each node with a mesh. Under `parent` when
---given (at its origin); otherwise in no scene yet, owned by the script until a scene or parent holds it.
---Raises an error if the model doesn't load.
---@param path string e.g. "res://models/robot.glb"
---@param parent GameObject|nil
---@return GameObject root
function Model.Instantiate(path, parent) end

---A prefab asset (.prefab): what a `{ type = "Prefab" }` field of SerializableFields holds (nil until one is chosen; it
---has no default). It holds the asset's UUID only and loads nothing until Instantiate. Equal handles name the same
---UUID. See docs/scripting-lua.html#prefabs
---@class Prefab
---@field valid boolean The asset is indexed and is a prefab
---@field uuid string The asset's UUID (stable: a moved prefab keeps it)
---@field path string Its res:// path, "" when no indexed asset has the UUID
---@field name string The file name without .prefab, "" when no indexed asset has the UUID
Prefab = {}

---A new instance of the prefab, with fresh UUIDs. Under `parent` when given (keeping the prefab root's local
---transform), otherwise a root object of the current scene: the parent or the scene owns it (unlike
---Model.Instantiate, nothing is lost when the returned handle goes out of scope). `position` and `rotation` are WORLD
---values applied after it is placed; nil skips one. Its components attach at the scene's next attach pass (their
---OnAttach runs then, not inside this call), so the returned object can be set up first. References to objects outside
---the prefab come back nil (one warning per prefab). Raises an error for a missing asset, one that is not a prefab, a
---malformed prefab or one over the limits (10000 objects, 512 levels), and for a prefab with a NetworkObject while a
---network session runs (a script spawn is local: use Network.Spawn, not available yet). Not available to editor
---extensions.
---Called on a handle (`self.enemy:Instantiate(parent, position, rotation)`) or with a res:// path or UUID string
---(`Prefab.Instantiate("res://prefabs/enemy.prefab", ...)`). Prefer a Prefab field to a path in code: a future
---exporter that prunes unused assets can see a field.
---@param pathOrUuid Prefab|string a handle, a res:// path or a UUID string
---@param parent GameObject|nil
---@param position Vector3|nil
---@param rotation Quaternion|nil
---@return GameObject root
function Prefab.Instantiate(pathOrUuid, parent, position, rotation) end

---World-space text on the object's x/y plane, facing +Z, drawn with an SDF font in the Transparent queue.
---Sizes are in world units. Changing a setting other than the colour lays the text out again on the next draw.
---"Start" and "End" are Left and Right, or the other way round for a text whose first letter runs from the right (Arabic).
---@alias HorizontalAlign "Left"|"Center"|"Right"|"Start"|"End"
---@alias VerticalAlign "Top"|"Middle"|"Bottom"|"Baseline"
---@class TextRenderer : Component
TextRenderer = {}

---@param text string UTF-8; "\n" breaks lines
function TextRenderer:SetText(text) end

---@return string
function TextRenderer:GetText() end

---@param color Color
function TextRenderer:SetColor(color) end

---@return Color
function TextRenderer:GetColor() end

---@param size number world units per em (default 1)
function TextRenderer:SetFontSize(size) end

---@return number
function TextRenderer:GetFontSize() end

---@param width number wrap width in world units; 0 (the default) never wraps
function TextRenderer:SetMaxWidth(width) end

---@return number
function TextRenderer:GetMaxWidth() end

---@param spacing number multiplies the font's line height (default 1)
function TextRenderer:SetLineSpacing(spacing) end

---@return number
function TextRenderer:GetLineSpacing() end

---@param spacing number extra space between glyphs, in ems (default 0; negative tightens)
function TextRenderer:SetLetterSpacing(spacing) end

---@return number
function TextRenderer:GetLetterSpacing() end

---Reads tags in the text (default off): <b>, <i>, <color=#RRGGBB|#RRGGBBAA|#RGB|name>, <size=0.5> (world units) or
---<size=150%>, each closed by </name>, and <noparse>. Anything else, a bad value or an unmatched closing tag is shown
---as written; an unclosed tag lasts to the end
---@param richText boolean
function TextRenderer:SetRichText(richText) end

---@return boolean
function TextRenderer:GetRichText() end

---The characters that show: the text without its tags when rich text is on
---@return string
function TextRenderer:GetPlainText() end

---An outline around the glyphs, drawn under them. Lengths are in ems; effects are limited to 90% of the
---font's SDF spread (1/6 em for the default font: about 0.15 em), with one warning when reduced.
---@param width number outline width in ems; 0 (the default) turns it off
---@param color Color
function TextRenderer:SetOutline(width, color) end

---@return number width
---@return Color color
function TextRenderer:GetOutline() end

---A shadow under the text (with offset 0 and some softness, a glow). Off while the colour's alpha is 0 (the default).
---@param offsetX number ems, + right
---@param offsetY number ems, + up
---@param color Color
---@param softness number|nil how far its edge fades, in ems (default 0; ignored by the software renderer)
function TextRenderer:SetShadow(offsetX, offsetY, color, softness) end

---@return number offsetX
---@return number offsetY
---@return Color color
---@return number softness
function TextRenderer:GetShadow() end

---@param softness number how far the outer edges fade, in ems (default 0 = crisp; ignored by the software renderer)
function TextRenderer:SetSoftness(softness) end

---@return number
function TextRenderer:GetSoftness() end

---An extra effect pass: the glyph shape drawn in one colour behind the face, placed by its order (by default in
---front of the shadow, the outline and the passes added before it). The shape is the glyph grown outward by `width`, moved by the offset. With only
---an offset it is a shadow, with a width an outline, with softness and no offset a glow. Saved with the scene;
---each pass is one more draw, so keep the list short. Limited to the font's SDF spread like the other effects.
---@param offsetX number ems, + right
---@param offsetY number ems, + up
---@param color Color a colour with alpha 0 draws nothing
---@param width number|nil ems outward from the glyph edge (default 0)
---@param softness number|nil how far its edge fades, in ems (default 0; ignored by the software renderer)
---@param order integer|nil where it sits in the back-to-front list (default 0; lower draws further back). The settings
---shadow is at -200 and the settings outline at -100, so an order below -200 draws behind the shadow. The face is
---drawn after every pass, so an order above 0 is not supported: it counts as 0, with one warning.
function TextRenderer:AddEffectPass(offsetX, offsetY, color, width, softness, order) end

---Removes every extra pass; the shadow, outline and softness settings stay.
function TextRenderer:ClearEffectPasses() end

---@return integer
function TextRenderer:GetEffectPassCount() end

---Where the block sits relative to the object's origin. Unknown names raise an error and change nothing.
---@param horizontal HorizontalAlign default "Left"
---@param vertical VerticalAlign default "Top"
function TextRenderer:SetAlignment(horizontal, vertical) end

---@return HorizontalAlign horizontal
---@return VerticalAlign vertical
function TextRenderer:GetAlignment() end

---Draw with a font file; nil goes back to the built-in default font. Raises an error, keeping the
---current font, if the file doesn't load.
---@param path string|nil e.g. "res://fonts/Title.ttf"
function TextRenderer:SetFont(path) end

---The laid-out block in the object's local units (all 0 for empty text)
---@return number minX
---@return number minY
---@return number maxX
---@return number maxY
function TextRenderer:GetBounds() end

---Runs a behaviour script: a file returning a table whose __index is itself, with optional
---OnAttach, OnUpdate, OnFixedUpdate, OnLateUpdate, OnDestroy, OnEnable, OnDisable, OnApplicationQuit,
---OnApplicationFocus(focused) (see Application.IsFocused),
---OnSafeAreaChanged(left, top, right, bottom) (see Application.GetSafeAreaInsets), collision methods and
---the pointer methods OnMouseEnter, OnMouseOver, OnMouseExit, OnMouseDown, OnMouseDrag, OnMouseUp and
---OnMouseUpAsButton (no arguments; sent before OnUpdate to the object under the cursor, left button only),
---OnAnimationEvent(name) when a clip of an Animator on the object passes an event (Animator:AddEvent), and the
---UI selection methods OnSelect, OnDeselect, OnSubmit and OnCancel (sent to the selected object; see UI.SetSelected).
---Inside those methods, self.gameObject and self.component are set.
---The table may declare InstructionBudget = n (instructions): each call into the component, and each resume of a
---coroutine it started, then gets n instead of the runtime's budget when n is larger (cut to 500000000).
---Changes the script makes to its SerializableFields on self at runtime are not saved: a save writes the stored values.
---@class LuaComponent : Component
LuaComponent = {}

---@param path string e.g. "res://scripts/CameraController.lua"
function LuaComponent:SetScript(path) end

---@return string
function LuaComponent:GetScriptPath() end

---True when the script is missing, failed to load, or didn't return a table
---@return boolean
function LuaComponent:HasMissingScript() end

---The component's field values (its scriptData) as a new table, objects and arrays included (they are not put on
---the script's self). A copy: changing it changes nothing. Nesting deeper than 100 is an error.
---@return table
function LuaComponent:GetScriptData() end

---The running script's instance table (its self), or nil when no script runs. The same table each call; once the
---component is destroyed its gameObject and component fields are nil.
---@return table|nil
function LuaComponent:GetScript() end

---Runs fn(...) as a coroutine of this object, resumed once per frame by its scheduler (the first resume is on the next
---update, not inside this call). Inside it, coroutine.yield() waits a frame, coroutine.yield(seconds) waits that long in
---scaled time, coroutine.yield(WaitForSecondsRealtime(seconds)) waits that long in unscaled time, and coroutine.yield(tween)
---waits until a Tween is over, whatever ended it.
---Each resume gets the instruction budget (the script class's InstructionBudget when it declares a larger one).
---Stops with the object. Returns nil when none started (inactive object, script switched off).
---@param fn function
---@param ... any passed to fn
---@return ScriptCoroutine|nil
function LuaComponent:StartCoroutine(fn, ...) end

---Stops every coroutine this component started.
function LuaComponent:StopAllCoroutines() end

---@class ScriptCoroutine
ScriptCoroutine = {}

---Stops it: no further part of its body runs.
function ScriptCoroutine:Stop() end

---@return boolean true until it has finished, failed or been stopped
function ScriptCoroutine:IsRunning() end

---A wait in unscaled time, for coroutine.yield inside a StartCoroutine function: timeScale (hit-stop, a pause) does not
---stretch it. Frame time in every simulation mode, like every coroutine wait.
---@class WaitForSecondsRealtime
---@field seconds number read-only
---@overload fun(seconds: number): WaitForSecondsRealtime
WaitForSecondsRealtime = {}

---@class Component
Component = {}

---False once this component is destroyed (removed, its GameObject destroyed, or the scene unloaded);
---the other methods then raise an error
---@return boolean
function Component:IsValid() end

---True once this component is destroyed (the opposite of IsValid)
---@return boolean
function Component:IsDestroyed() end

---The GameObject this component is attached to
---@return GameObject
function Component:GetGameObject() end

---Check if this component is active
---@return boolean
function Component:IsActive() end

---Set whether this component is active
---@param active boolean
function Component:SetActive(active) end

-- ===== UI =====

-- UI (docs/ui.html). On a screen-space overlay canvas, canvas space is pixels in window units with the origin
-- at the bottom-left and y up (as in Unity), unlike Input.GetMousePosition, which is top-left and y down. On a
-- world-space canvas it is canvas units in the canvas's own rect, placed in the world by its object's transform.

---A rectangle in canvas space: (x, y) is its bottom-left corner
---@class Rect
---@field x number
---@field y number
---@field width number
---@field height number
Rect = {}

---Whether the point (canvas space) is inside, edges included; false for a rect with no area
---@param point Vector2
---@return boolean
function Rect:Contains(point) end

---Where a UI element sits in its parent's rect (Unity's RectTransform). One per object.
---@class RectTransform : Component
RectTransform = {}

---@return Vector2
function RectTransform:GetAnchorMin() end
---@param value Vector2 fractions of the parent rect, (0, 0) its bottom-left
function RectTransform:SetAnchorMin(value) end
---@return Vector2
function RectTransform:GetAnchorMax() end
---@param value Vector2 fractions of the parent rect, (1, 1) its top-right
function RectTransform:SetAnchorMax(value) end
---@return Vector2
function RectTransform:GetPivot() end
---@param value Vector2 fractions of the element's own size
function RectTransform:SetPivot(value) end
---@return Vector2
function RectTransform:GetAnchoredPosition() end
---@param value Vector2 the pivot's offset from the reference point inside the anchor box, in pixels
function RectTransform:SetAnchoredPosition(value) end
---@return Vector2
function RectTransform:GetSizeDelta() end
---@param value Vector2 the size minus the anchor box's size (with equal anchors, the size)
function RectTransform:SetSizeDelta(value) end
---@return Vector2
function RectTransform:GetOffsetMin() end
---Moves the bottom-left corner, keeping the top-right
---@param value Vector2
function RectTransform:SetOffsetMin(value) end
---@return Vector2
function RectTransform:GetOffsetMax() end
---Moves the top-right corner, keeping the bottom-left
---@param value Vector2
function RectTransform:SetOffsetMax(value) end
---Anchors (0, 0)-(1, 1) with zero offsets: covers the parent exactly
function RectTransform:StretchToParent() end
---The rect the last layout resolved (each UI pass and each pointer update); zeros before any. Without rotation or
---scale here or above it is in canvas space; with them, LocalToCanvas and GetCanvasCorners say where it is drawn
---@return Rect
function RectTransform:GetRect() end
---@return number degrees, counter-clockwise on screen, about the pivot
function RectTransform:GetRotation() end
---@param degrees number counter-clockwise on screen, about the pivot; turns the element and everything below it
function RectTransform:SetRotation(degrees) end
---@return Vector2
function RectTransform:GetScale() end
---@param scale Vector2 about the pivot, (1, 1) by default; negative mirrors, 0 shows nothing
function RectTransform:SetScale(scale) end
---A point of GetRect's space in canvas space, through this element's and its parents' rotation and scale
---@param point Vector2
---@return Vector2
function RectTransform:LocalToCanvas(point) end
---A canvas point in GetRect's space; nil when a scale of 0 flattens the element
---@param point Vector2
---@return Vector2?
function RectTransform:CanvasToLocal(point) end
---Where the element's corners are drawn, in canvas space: bottom-left, top-left, top-right, bottom-right
---@return Vector2[]
function RectTransform:GetCanvasCorners() end

---The root of a UI tree. A screen-space overlay canvas (the default) is drawn over the scene, and higher sort
---orders draw on top and are hit first. A world-space canvas is a rectangle in the world, drawn with the scene's
---transparent objects and hit by the camera's ray.
---@class Canvas : Component
Canvas = {}

---@return integer
function Canvas:GetSortOrder() end
---@param sortOrder integer only used by overlay canvases
function Canvas:SetSortOrder(sortOrder) end
---"WorldSpace" adds a transform (at the origin, scale 1) and a RectTransform if the object has none. An unknown
---name raises an error and changes nothing.
---@param mode "ScreenSpaceOverlay"|"WorldSpace"
function Canvas:SetRenderMode(mode) end
---@return "ScreenSpaceOverlay"|"WorldSpace"
function Canvas:GetRenderMode() end
---@return boolean
function Canvas:IsWorldSpace() end
---A world canvas's size in canvas units: its RectTransform's sizeDelta (100 x 100 without one). Its transform's
---scale is the size of a canvas unit in world units (0.01 from UI.CreateCanvas).
---@return Vector2
function Canvas:GetSize() end
---Sets the RectTransform's sizeDelta, adding a RectTransform if the object has none
---@param size Vector2
function Canvas:SetSize(size) end

---Scales a screen-space overlay canvas with the window (on the object with the root Canvas). With a scale s the
---canvas is the viewport divided by s, laid out in canvas units and drawn and hit s times as large: GetRect is in canvas
---units, the mouse and RectTransform:LocalToCanvas stay in window coordinates.
---@class CanvasScaler : Component
CanvasScaler = {}

---@return "ConstantPixelSize"|"ConstantPhysicalSize"|"ScaleWithScreenSize"
function CanvasScaler:GetUIScaleMode() end
---@param mode "ConstantPixelSize"|"ConstantPhysicalSize"|"ScaleWithScreenSize" an unknown name raises an error
function CanvasScaler:SetUIScaleMode(mode) end
---@return number
function CanvasScaler:GetScaleFactor() end
---@param factor number pixels per canvas unit, used with ConstantPixelSize
function CanvasScaler:SetScaleFactor(factor) end
---@return Vector2
function CanvasScaler:GetReferenceResolution() end
---@param resolution Vector2 the size the UI is laid out for, used with ScaleWithScreenSize (800 x 600 by default)
function CanvasScaler:SetReferenceResolution(resolution) end
---@return "MatchWidthOrHeight"|"Expand"|"Shrink"
function CanvasScaler:GetScreenMatchMode() end
---@param mode "MatchWidthOrHeight"|"Expand"|"Shrink" an unknown name raises an error
function CanvasScaler:SetScreenMatchMode(mode) end
---@return number
function CanvasScaler:GetMatchWidthOrHeight() end
---@param match number 0 follows the width, 1 the height
function CanvasScaler:SetMatchWidthOrHeight(match) end
---@return "Centimeters"|"Millimeters"|"Inches"|"Points"|"Picas"
function CanvasScaler:GetPhysicalUnit() end
---@param unit "Centimeters"|"Millimeters"|"Inches"|"Points"|"Picas" the length of a canvas unit with ConstantPhysicalSize (Points by default); an unknown name raises an error
function CanvasScaler:SetPhysicalUnit(unit) end
---@return number
function CanvasScaler:GetFallbackScreenDpi() end
---@param dpi number the pixels per inch ConstantPhysicalSize assumes when the screen's is unknown (96 by default)
function CanvasScaler:SetFallbackScreenDpi(dpi) end
---The scale the last layout used (1 before any)
---@return number
function CanvasScaler:GetAppliedScale() end

---A coloured rectangle over its object's rect, optionally showing a sprite (an image file). A raycast target
---(the default) takes the pointer: its object gets the OnMouse* callbacks and Input.IsPointerOverUI() is true.
---@class Image : Component
Image = {}

---Show a RenderTexture (issue #445) as the image's sprite, or nil for none
---@param texture RenderTexture|nil
function Image:SetRenderTexture(texture) end

---@return Color
function Image:GetColor() end

---Draw with a user shader (a .n2shader asset) instead of the built-in one; nil goes back and forgets the parameter values. The sprite is the shader's baseColorTexture, the colour (with a Button's tint) the baseColor; a raw texture still draws with the built-in shader. Runtime only: not saved in the scene, a prefab, a snapshot or any state hash.
---@param path string|nil a res:// path to a .n2shader
function Image:SetShader(path) end
---@return string|nil path the shader's path, nil for the built-in one
function Image:GetShader() end
---The shader's parameters, as a MaterialInstance on this component's own material (nothing else shares it). nil when there is no shader.
---@return MaterialInstance|nil instance
function Image:GetMaterialInstance() end
---@param color Color
function Image:SetColor(color) end
---@return boolean
function Image:GetRaycastTarget() end
---@param raycastTarget boolean false lets the pointer through to what is underneath
function Image:SetRaycastTarget(raycastTarget) end
---9-slicing (issue #445): the texture's border widths in texture pixels. All 0 (the default) stretches the texture over the
---rect. With a border and a sprite, the corners keep their size (border x sliceScale canvas units), the edges stretch along
---one axis and the centre both ways; a rect smaller than two borders shrinks them in proportion.
---@return number left
---@return number bottom
---@return number right
---@return number top
function Image:GetSliceBorder() end
---@param left number
---@param bottom number
---@param right number
---@param top number
function Image:SetSliceBorder(left, bottom, right, top) end
---Canvas units per texture pixel of the borders (default 1)
---@return number
function Image:GetSliceScale() end
---@param scale number
function Image:SetSliceScale(scale) end
---Whether a sliced image draws its centre (default true; false leaves a frame)
---@return boolean
function Image:GetFillCenter() end
---@param fill boolean
function Image:SetFillCenter(fill) end
---Whether it is drawn 9-sliced: a border above 0
---@return boolean
function Image:IsSliced() end
---@return number
function Image:GetSaturation() end
---1 (the default) draws the colour as it is, 0 grey, in between mixes, above 1 strengthens it (stored clamped to 0..4). Saved
---with the scene.
---@param saturation number
function Image:SetSaturation(saturation) end
---@return Color
function Image:GetFlash() end
---A colour mixed over the image by its alpha, after the saturation; Color.new(0, 0, 0, 0) (the default) is none. Saved with
---the scene.
---@param flash Color
function Image:SetFlash(flash) end
---Show an image file (PNG, JPEG, TGA or BMP) in the rect, multiplied by the colour; nil clears it. Raises an
---error, keeping the current sprite, if the file doesn't load. Saved with the scene.
---@param path string|nil e.g. "res://ui/icon.png"
function Image:SetSprite(path) end
---The sprite's path ("res://..." for a project asset), or nil without a sprite
---@return string|nil
function Image:GetSprite() end
---The part of the texture shown, as Sprite2D:SetRegion takes it: its lower-left corner and its size, in uv from 0 to 1 with y
---up. Vector2(0, 0) and Vector2(1, 1) is all of it. Saved with the scene.
---@param offset Vector2
---@param size Vector2
function Image:SetRegion(offset, size) end
---@return Vector2
function Image:GetRegionOffset() end
---@return Vector2
function Image:GetRegionSize() end

---Text drawn inside its object's rect, with an SDF font. Sizes are canvas pixels. Unlike Image it is not a
---raycast target by default, so a label lets the pointer through to what is underneath.
---Changing a setting other than the colour, or the rect's width with wrap on, lays the text out again.
---@class UIText : Component
UIText = {}

---@param text string UTF-8; "\n" breaks lines
function UIText:SetText(text) end
---@return string
function UIText:GetText() end
---@return Color
function UIText:GetColor() end
---@param color Color
function UIText:SetColor(color) end
---@return boolean
function UIText:GetRaycastTarget() end
---@param raycastTarget boolean true makes the text take the pointer (default false)
function UIText:SetRaycastTarget(raycastTarget) end
---@param size number canvas pixels per em (default 24)
function UIText:SetFontSize(size) end
---@return number
function UIText:GetFontSize() end
---@param wrap boolean whether lines wrap at the rect's width (default true)
function UIText:SetWrap(wrap) end
---@return boolean
function UIText:GetWrap() end
---@param spacing number multiplies the font's line height (default 1)
function UIText:SetLineSpacing(spacing) end
---@return number
function UIText:GetLineSpacing() end
---@param spacing number extra space between glyphs, in ems (default 0; negative tightens)
function UIText:SetLetterSpacing(spacing) end
---@return number
function UIText:GetLetterSpacing() end
---What happens to text that doesn't fit the rect: "Overflow" runs past it (the default), "Clip" cuts it at the edges,
---"Truncate" leaves out the characters and lines that don't fit, "Ellipsis" does so and marks it with an ellipsis. An
---unknown name raises an error
---@param mode "Overflow"|"Clip"|"Truncate"|"Ellipsis"
function UIText:SetOverflow(mode) end
---@return "Overflow"|"Clip"|"Truncate"|"Ellipsis"
function UIText:GetOverflow() end
---Whether the text doesn't fit the rect of the last layout (a line too wide, or too many lines)
---@return boolean
function UIText:IsOverflowing() end
---Reads tags in the text (default off): <b>, <i>, <color=#RRGGBB|#RRGGBBAA|#RGB|name>, <size=24> or <size=150%>, each
---closed by </name>, and <noparse>. Anything else, a bad value or an unmatched closing tag is shown as written; an
---unclosed tag lasts to the end
---@param richText boolean
function UIText:SetRichText(richText) end
---@return boolean
function UIText:GetRichText() end
---The characters that show: the text without its tags when rich text is on (what the character indices count)
---@return string
function UIText:GetPlainText() end
---An outline around the glyphs, drawn under them. Lengths are in ems (fontSize pixels each); effects are
---limited to 90% of the font's SDF spread (about 0.15 em for the default font), with one warning when reduced.
---@param width number outline width in ems; 0 (the default) turns it off
---@param color Color
function UIText:SetOutline(width, color) end
---@return number width
---@return Color color
function UIText:GetOutline() end
---A shadow under the text (with offset 0 and some softness, a glow). Off while the colour's alpha is 0 (the default).
---@param offsetX number ems, + right
---@param offsetY number ems, + up
---@param color Color
---@param softness number|nil how far its edge fades, in ems (default 0; ignored by the software renderer)
function UIText:SetShadow(offsetX, offsetY, color, softness) end
---@return number offsetX
---@return number offsetY
---@return Color color
---@return number softness
function UIText:GetShadow() end
---@param softness number how far the outer edges fade, in ems (default 0 = crisp; ignored by the software renderer)
function UIText:SetSoftness(softness) end
---@return number
function UIText:GetSoftness() end

---An extra effect pass: the glyph shape drawn in one colour behind the face, placed by its order (by default in
---front of the shadow, the outline and the passes added before it). The shape is the glyph grown outward by `width`, moved by the offset. With only
---an offset it is a shadow, with a width an outline, with softness and no offset a glow. Saved with the scene;
---each pass is one more draw, so keep the list short. Limited to the font's SDF spread like the other effects.
---@param offsetX number ems, + right
---@param offsetY number ems, + up
---@param color Color a colour with alpha 0 draws nothing
---@param width number|nil ems outward from the glyph edge (default 0)
---@param softness number|nil how far its edge fades, in ems (default 0; ignored by the software renderer)
---@param order integer|nil where it sits in the back-to-front list (default 0; lower draws further back). The settings
---shadow is at -200 and the settings outline at -100, so an order below -200 draws behind the shadow. The face is
---drawn after every pass, so an order above 0 is not supported: it counts as 0, with one warning.
function UIText:AddEffectPass(offsetX, offsetY, color, width, softness, order) end

---Removes every extra pass; the shadow, outline and softness settings stay.
function UIText:ClearEffectPasses() end

---Moves character `index` (1-based, in characters of the text) by (x, y) canvas units, +y up (TextMeshPro-style
---vertex effects: wave, shake). Not saved with the scene; kept across SetText
---@param index integer
---@param x number
---@param y number
function UIText:SetCharacterOffset(index, x, y) end

---Puts every character back where the layout places it
function UIText:ClearCharacterOffsets() end

---Colours character `index` (1-based, as SetCharacterOffset): the colour multiplies the text's colour on that
---character's face, and its alpha also fades the character's outline, shadow and extra passes. Components are clamped
---to 0..1. On the software renderer (Graphics.CanBlend() false) a character is drawn solid until its alpha is below the
---text's minimum. Not saved with the scene; kept across SetText
---@param index integer
---@param color Color
function UIText:SetCharacterColor(index, color) end

---Every character back to the text's own colour
function UIText:ClearCharacterColors() end

---Scales character `index` (1-based, as SetCharacterOffset) about the centre of its glyph: 1 is its size, 0 hides it,
---a negative scale counts as 0. Neighbours do not move. Not saved with the scene; kept across SetText
---@param index integer
---@param scale number
function UIText:SetCharacterScale(index, scale) end

---Every character back to its laid-out size
function UIText:ClearCharacterScales() end

---@return integer
function UIText:GetEffectPassCount() end

---Where the block sits inside the rect: Left/Center/Right against its left edge, centre and right edge;
---Top/Middle/Bottom against its top, centre and bottom; Baseline puts the first baseline on the rect's
---vertical centre. Unknown names raise an error and change nothing.
---@param horizontal HorizontalAlign default "Left"
---@param vertical VerticalAlign default "Top"
function UIText:SetAlignment(horizontal, vertical) end

---@return HorizontalAlign horizontal
---@return VerticalAlign vertical
function UIText:GetAlignment() end

---Draw with a font file; nil goes back to the built-in default font. Raises an error, keeping the
---current font, if the file doesn't load.
---@param path string|nil e.g. "res://fonts/Title.ttf"
function UIText:SetFont(path) end

---The laid-out block in canvas space, in the rect of the last layout (all 0 for empty text)
---@return number minX
---@return number minY
---@return number maxX
---@return number maxY
function UIText:GetBounds() end

---A clickable UI element: put it on an object with a raycast-target graphic (an Image). It tints its target
---graphic for its state (the graphic's own colour times the state's colour times the multiplier, so the
---graphic's colour itself never changes) and calls its OnClick listeners when the left button is pressed
---and released over it, if it is interactable and enabled. Listeners are not saved with the scene.
---@class Button : Component
Button = {}

---@return boolean
function Button:IsInteractable() end
---@param interactable boolean false shows the disabled colour and ignores clicks
function Button:SetInteractable(interactable) end
---@return Color
function Button:GetNormalColor() end
---@param color Color default white
function Button:SetNormalColor(color) end
---@return Color
function Button:GetHighlightedColor() end
---@param color Color shown while the pointer is over it (default 245/255 grey)
function Button:SetHighlightedColor(color) end
---@return Color
function Button:GetPressedColor() end
---@param color Color shown while pressed with the pointer over it (default 200/255 grey)
function Button:SetPressedColor(color) end
---@return Color
function Button:GetDisabledColor() end
---@param color Color shown while not interactable (default 200/255 grey at half alpha)
function Button:SetDisabledColor(color) end
---@return Color
function Button:GetSelectedColor() end
---@param color Color the tint while the button is the selected one (keyboard and gamepad navigation)
function Button:SetSelectedColor(color) end
---@return number
function Button:GetColorMultiplier() end
---@param multiplier number multiplies every state's colour (default 1)
function Button:SetColorMultiplier(multiplier) end
---@return number
function Button:GetFadeDuration() end
---@param seconds number unscaled seconds a tint change takes (default 0.1; 0 is instant)
function Button:SetFadeDuration(seconds) end
---The tint on the target graphic now (between two states' colours during a fade)
---@return Color
function Button:GetCurrentTint() end
---@return "Normal"|"Highlighted"|"Pressed"|"Disabled"|"Selected"
function Button:GetState() end
---The graphic tinted now, or nil
---@return Image|UIText|nil
function Button:GetTargetGraphic() end
---@param graphic Image|UIText|nil nil goes back to the first graphic on the button's object
function Button:SetTargetGraphic(graphic) end
---Calls fn on every click. An error in fn is logged and the other listeners still run. A listener a
---component script added stops once that component is destroyed.
---@param fn fun()
---@return integer id for RemoveOnClick
function Button:AddOnClick(fn) end
---@param id integer what AddOnClick returned (safe from inside a listener)
function Button:RemoveOnClick(id) end
function Button:ClearOnClick() end
---@return integer
function Button:GetOnClickListenerCount() end
---Calls the listeners as a click does, if interactable and enabled
---@return boolean whether it did
function Button:Click() end

---Clips everything below its object to its object's rect, for drawing and for the pointer (issue #445). Nested masks
---clip to the overlap. No settings of its own: enable or disable it with SetActive.
---@class RectMask : Component
RectMask = {}

---A scrollable view (issue #445): moves its content (a child RectTransform) with the mouse wheel, a drag (touch on the
---web player) and optional scrollbar handles. The normalized position is x 0 left .. 1 right, y 0 bottom .. 1 top.
---@class ScrollView : Component
ScrollView = {}
---@return number x
---@return number y
function ScrollView:GetNormalizedPosition() end
---Moves the content there (clamped to 0..1 unless "Unrestricted") and stops any movement
---@param x number
---@param y number
function ScrollView:SetNormalizedPosition(x, y) end
---@return number
function ScrollView:GetHorizontalNormalizedPosition() end
---@param x number
function ScrollView:SetHorizontalNormalizedPosition(x) end
---@return number
function ScrollView:GetVerticalNormalizedPosition() end
---@param y number
function ScrollView:SetVerticalNormalizedPosition(y) end
---@return boolean
function ScrollView:GetHorizontal() end
---@param enabled boolean
function ScrollView:SetHorizontal(enabled) end
---@return boolean
function ScrollView:GetVertical() end
---@param enabled boolean
function ScrollView:SetVertical(enabled) end
---@return "Unrestricted"|"Elastic"|"Clamped"
function ScrollView:GetMovementType() end
---An unknown name raises an error and changes nothing
---@param type "Unrestricted"|"Elastic"|"Clamped"
function ScrollView:SetMovementType(type) end
---@return number seconds an elastic view takes to spring back
function ScrollView:GetElasticity() end
---@param seconds number
function ScrollView:SetElasticity(seconds) end
---@return boolean
function ScrollView:GetInertia() end
---@param inertia boolean
function ScrollView:SetInertia(inertia) end
---@return number the share of the speed left after a second of coasting
function ScrollView:GetDecelerationRate() end
---@param rate number
function ScrollView:SetDecelerationRate(rate) end
---@return number canvas units per wheel notch
function ScrollView:GetScrollSensitivity() end
---@param sensitivity number
function ScrollView:SetScrollSensitivity(sensitivity) end
---@return number canvas units the pointer moves before a drag starts
function ScrollView:GetDragThreshold() end
---@param threshold number
function ScrollView:SetDragThreshold(threshold) end
---@return Vector2 canvas units per second
function ScrollView:GetVelocity() end
---@param velocity Vector2
function ScrollView:SetVelocity(velocity) end
function ScrollView:StopMovement() end
---A wheel step, as the mouse wheel over the view does
---@param x number notches
---@param y number notches, +y up (shows content further up)
function ScrollView:Scroll(x, y) end
---@return RectTransform|nil
function ScrollView:GetContent() end
---@param content RectTransform|nil nil uses the first child with a RectTransform
function ScrollView:SetContent(content) end
---@return RectTransform|nil
function ScrollView:GetVerticalScrollbar() end
---@param handle RectTransform|nil a handle placed inside its parent's rect (the track)
function ScrollView:SetVerticalScrollbar(handle) end
---@return RectTransform|nil
function ScrollView:GetHorizontalScrollbar() end
---@param handle RectTransform|nil
function ScrollView:SetHorizontalScrollbar(handle) end
---Calls fn(x, y) with the normalized position whenever the content moves. An error in fn is logged.
---@param fn fun(x: number, y: number)
---@return integer id for RemoveOnValueChanged
function ScrollView:AddOnValueChanged(fn) end
---@param id integer
function ScrollView:RemoveOnValueChanged(id) end
function ScrollView:ClearOnValueChanged() end
---@return integer
function ScrollView:GetOnValueChangedListenerCount() end

---@alias SliderDirection "LeftToRight"|"RightToLeft"|"BottomToTop"|"TopToBottom"

---A value picked by dragging along a bar (issue #445, like Unity's Slider). The value runs from minValue to maxValue (whole
---numbers only with wholeNumbers) along its object's rect, in `direction`. An optional fill rect is anchored over the part of
---its parent up to the value, and an optional handle rect sits at the value across its parent. While the left button is held
---after a press on the slider or below it, the value follows the pointer (screen-space overlay canvases only).
---@class Slider : Component
Slider = {}
---@return number
function Slider:GetValue() end
---Clamped to the range (rounded with wholeNumbers); the listeners run if it changed
---@param value number
function Slider:SetValue(value) end
---@param value number
function Slider:SetValueWithoutNotify(value) end
---0 at minValue, 1 at maxValue
---@return number
function Slider:GetNormalizedValue() end
---@param normalized number
function Slider:SetNormalizedValue(normalized) end
---@return number
function Slider:GetMinValue() end
---@param value number clamps the value into the new range
function Slider:SetMinValue(value) end
---@return number
function Slider:GetMaxValue() end
---@param value number
function Slider:SetMaxValue(value) end
---@return boolean
function Slider:GetWholeNumbers() end
---@param enabled boolean
function Slider:SetWholeNumbers(enabled) end
---@return boolean
function Slider:GetInteractable() end
---@param interactable boolean
function Slider:SetInteractable(interactable) end
---@return SliderDirection
function Slider:GetDirection() end
---@param direction SliderDirection an unknown name is an error
function Slider:SetDirection(direction) end
---@return Color
function Slider:GetSelectedColor() end
---@param color Color the handle's tint while the slider is the selected element
function Slider:SetSelectedColor(color) end

---How keyboard and gamepad navigation moves from and to an element (only needed to change the default, which is
---Automatic)
---@class Navigation : Component
Navigation = {}

---@return "Automatic"|"Explicit"|"None"
function Navigation:GetMode() end
---@param mode "Automatic"|"Explicit"|"None" Explicit goes to the neighbors set; None keeps the arrows off it
function Navigation:SetMode(mode) end
---@param direction "Up"|"Down"|"Left"|"Right"
---@return RectTransform?
function Navigation:GetNeighbor(direction) end
---@param direction "Up"|"Down"|"Left"|"Right"
---@param neighbor RectTransform|nil where the direction goes with Explicit; nil for nowhere
function Navigation:SetNeighbor(direction, neighbor) end
---@return RectTransform|nil
function Slider:GetFillRect() end
---@param fill RectTransform|nil
function Slider:SetFillRect(fill) end
---@return RectTransform|nil
function Slider:GetHandleRect() end
---@param handle RectTransform|nil
function Slider:SetHandleRect(handle) end
---Sets the value for a pointer at this canvas point, as a drag does
---@param x number
---@param y number
function Slider:SetValueFromPointer(x, y) end
---Calls fn(value) whenever the value changes. An error in fn is logged.
---@param fn fun(value: number)
---@return integer id for RemoveOnValueChanged
function Slider:AddOnValueChanged(fn) end
---@param id integer
function Slider:RemoveOnValueChanged(id) end
function Slider:ClearOnValueChanged() end
---@return integer
function Slider:GetOnValueChangedListenerCount() end

---@alias ChildAlignment "UpperLeft"|"UpperCenter"|"UpperRight"|"MiddleLeft"|"MiddleCenter"|"MiddleRight"|"LowerLeft"|"LowerCenter"|"LowerRight"

---Lays its children out in a row (issue #445): padding, spacing, child alignment, controlled and expanded child sizes
---@class HorizontalLayoutGroup : Component
HorizontalLayoutGroup = {}
---@return number left
---@return number right
---@return number top
---@return number bottom
function HorizontalLayoutGroup:GetPadding() end
---@param left number
---@param right number
---@param top number
---@param bottom number
function HorizontalLayoutGroup:SetPadding(left, right, top, bottom) end
---@return ChildAlignment
function HorizontalLayoutGroup:GetChildAlignment() end
---An unknown name raises an error and changes nothing
---@param alignment ChildAlignment
function HorizontalLayoutGroup:SetChildAlignment(alignment) end
---@return number
function HorizontalLayoutGroup:GetSpacing() end
---@param spacing number
function HorizontalLayoutGroup:SetSpacing(spacing) end
---@return boolean width
---@return boolean height
function HorizontalLayoutGroup:GetControlChildSize() end
---Whether the group sets its children's width and height (to their preferred sizes)
---@param width boolean
---@param height boolean
function HorizontalLayoutGroup:SetControlChildSize(width, height) end
---@return boolean width
---@return boolean height
function HorizontalLayoutGroup:GetChildForceExpand() end
---With control: share the free width out, and fill the height
---@param width boolean
---@param height boolean
function HorizontalLayoutGroup:SetChildForceExpand(width, height) end
---The size the children need, padding included
---@return number width
---@return number height
function HorizontalLayoutGroup:GetPreferredSize() end

---Lays its children out in a column from the top (issue #445); the same methods as HorizontalLayoutGroup
---@class VerticalLayoutGroup : HorizontalLayoutGroup
VerticalLayoutGroup = {}

---Lays its children out in rows of cells from the top-left (issue #445)
---@class GridLayoutGroup : Component
GridLayoutGroup = {}
---@return number left
---@return number right
---@return number top
---@return number bottom
function GridLayoutGroup:GetPadding() end
---@param left number
---@param right number
---@param top number
---@param bottom number
function GridLayoutGroup:SetPadding(left, right, top, bottom) end
---@return ChildAlignment
function GridLayoutGroup:GetChildAlignment() end
---@param alignment ChildAlignment
function GridLayoutGroup:SetChildAlignment(alignment) end
---@return Vector2
function GridLayoutGroup:GetCellSize() end
---@param size Vector2
function GridLayoutGroup:SetCellSize(size) end
---@return Vector2
function GridLayoutGroup:GetSpacing() end
---@param spacing Vector2
function GridLayoutGroup:SetSpacing(spacing) end
---@return "Flexible"|"FixedColumnCount"|"FixedRowCount"
function GridLayoutGroup:GetConstraint() end
---An unknown name raises an error and changes nothing
---@param constraint "Flexible"|"FixedColumnCount"|"FixedRowCount"
function GridLayoutGroup:SetConstraint(constraint) end
---@return integer
function GridLayoutGroup:GetConstraintCount() end
---@param count integer columns (FixedColumnCount) or rows (FixedRowCount)
function GridLayoutGroup:SetConstraintCount(count) end

---Overrides the size a layout group or a ContentSizeFitter uses for its object (issue #445); below 0 is not set
---@class LayoutElement : Component
LayoutElement = {}
---@return number
function LayoutElement:GetPreferredWidth() end
---@param width number
function LayoutElement:SetPreferredWidth(width) end
---@return number
function LayoutElement:GetPreferredHeight() end
---@param height number
function LayoutElement:SetPreferredHeight(height) end
---@return boolean
function LayoutElement:GetIgnoreLayout() end
---@param ignore boolean true leaves the object out of its parent's layout group
function LayoutElement:SetIgnoreLayout(ignore) end

---Sizes its object to its content: its layout group's or its UIText's preferred size (issue #445)
---@class ContentSizeFitter : Component
ContentSizeFitter = {}
---@return "Unconstrained"|"PreferredSize"
function ContentSizeFitter:GetHorizontalFit() end
---@param mode "Unconstrained"|"PreferredSize"
function ContentSizeFitter:SetHorizontalFit(mode) end
---@return "Unconstrained"|"PreferredSize"
function ContentSizeFitter:GetVerticalFit() end
---@param mode "Unconstrained"|"PreferredSize"
function ContentSizeFitter:SetVerticalFit(mode) end

---@class UI
UI = {}

---Sets the screen's pixels per inch, which a CanvasScaler in ConstantPhysicalSize mode uses. It wins over the DPI the
---platform reports (UI.GetPlatformScreenDpi); 0 or anything that is not a positive number hands the choice back to the
---platform (and where it reports none, each scaler uses its fallback DPI).
---@param dpi number
function UI.SetScreenDpi(dpi) end
---The DPI in use: the game's (UI.SetScreenDpi), else the platform's, else 0 (unknown)
---@return number
function UI.GetScreenDpi() end
---The DPI the platform reports for the screen the window is on, 0 when it reports none (docs/ui.html#scaler-physical)
---@return number
function UI.GetPlatformScreenDpi() end

---A new root GameObject on the UI layer with a Canvas (add it to the scene with AddRootGameObject). With mode
---"WorldSpace" it also gets a transform scaled to 0.01 and a 100 x 100 RectTransform (1 x 1 world units).
---An unknown mode raises an error.
---@param name? string defaults to "Canvas"
---@param mode? "ScreenSpaceOverlay"|"WorldSpace" defaults to "ScreenSpaceOverlay"
---@return GameObject
function UI.CreateCanvas(name, mode) end

---A new GameObject on the UI layer with a RectTransform (a 100x100 box at its parent's centre);
---parent it under a canvas or another element
---@param name? string defaults to "UIElement"
---@return GameObject
function UI.CreateElement(name) end

---UI.CreateElement with a UIText showing `text` (24 px, white, top-left, wrapped to the rect)
---@param name? string defaults to "Text"
---@param text? string defaults to ""
---@return GameObject
function UI.CreateText(name, text) end

---UI.CreateElement sized 160x40 with a white Image, a Button, and a child "Label" UIText stretched over it
---and centred (20 px, dark grey) showing `label`
---@param name? string defaults to "Button"
---@param label? string defaults to "Button"
---@return GameObject
function UI.CreateButton(name, label) end

---A 160 x 20 bar with a dark Image, a Slider, a "Fill" child and a "Handle" child (issue #445)
---@param name? string defaults to "Slider"
---@return GameObject
function UI.CreateSlider(name) end

---A 300 x 200 element with a dark Image, a RectMask and a ScrollView, a "Content" child (put the items in it) and a
---scrollbar per enabled axis (issue #445)
---@param name? string defaults to "ScrollView"
---@param vertical? boolean defaults to true
---@param horizontal? boolean defaults to false
---@return GameObject
function UI.CreateScrollView(name, vertical, horizontal) end

---Keyboard and gamepad navigation. Nothing is selected, and the UI takes no keys, until a script selects something.
---While an element is selected the arrows, d-pad and left stick move the selection (or change a selected slider), Tab
---and Shift+Tab step through the elements, Enter, Space and the gamepad's South button submit, and Escape and East
---cancel. Input is not consumed: Input and action maps still see it
---@return GameObject?
function UI.GetSelected() end
---Selects an object (its components get OnSelect, the one before OnDeselect); nil selects nothing
---@param gameObject GameObject|nil
function UI.SetSelected(gameObject) end
---What an arrow does; false when nothing is selected or there is nowhere to go
---@param direction "Up"|"Down"|"Left"|"Right"
---@return boolean
function UI.MoveSelection(direction) end
---What Tab does
---@return boolean
function UI.SelectNext() end
---What Shift+Tab does
---@return boolean
function UI.SelectPrevious() end
---Sends OnSubmit to the selected object (a Button clicks)
function UI.Submit() end
---Sends OnCancel to the selected object
function UI.Cancel() end
---Whether submit was pressed this frame with something selected
---@return boolean
function UI.WasSubmitPressed() end
---@return boolean
function UI.WasCancelPressed() end
---Turns the keyboard and gamepad handling off or on (on by default); selecting from scripts works either way
---@param enabled boolean
function UI.SetNavigationEnabled(enabled) end
---@return boolean
function UI.IsNavigationEnabled() end
---While something is selected, makes action maps read the keys and gamepad inputs navigation uses (arrows, Tab, Enter, Space, Escape, d-pad, left stick, South, East) as not pressed. Off by default. Input.GetKey and the mouse still see them.
---@param consume boolean
function UI.SetConsumeNavigationInput(consume) end
---@return boolean
function UI.IsConsumingNavigationInput() end

---@class Scene
---@field sceneName string The name of this scene
Scene = {}

---False once this scene is unloaded (after another scene was loaded; it still works in the OnDestroy calls of
---the unload); the other methods then raise an error
---@return boolean
function Scene:IsValid() end

---Find a GameObject by name
---@param name string
---@return GameObject|nil
function Scene:FindGameObject(name) end

---Find the first GameObject (active or not) whose tag is exactly tag
---@param tag string
---@return GameObject|nil
function Scene:FindGameObjectWithTag(tag) end

---Find all GameObjects (active or not) whose tag is exactly tag
---@param tag string
---@return GameObject[]
function Scene:FindGameObjectsWithTag(tag) end

---The same as FindGameObjectsWithTag (the older name)
---@param tag string
---@return GameObject[]
function Scene:FindGameObjectsByTag(tag) end

---Get all GameObjects in the scene
---@return GameObject[]
function Scene:GetAllGameObjects() end

---Get all root GameObjects
---@return GameObject[]
function Scene:GetRootGameObjects() end

---Add a root GameObject
---@param gameObject GameObject
function Scene:AddRootGameObject(gameObject) end

---Remove a root GameObject (false if it isn't one, or for nil)
---@param gameObject GameObject
---@return boolean
function Scene:RemoveRootGameObject(gameObject) end

---Destroy a GameObject (false if it's already destroyed, or for nil)
---@param gameObject GameObject
---@return boolean
function Scene:DestroyGameObject(gameObject) end

---@class SceneManager
SceneManager = {}

---Get the current scene. A kept reference stops working once another scene is loaded.
---@return Scene|nil nil when no scene is loaded
function SceneManager.GetCurrentScene() end

---Get the current scene index
---@return integer
function SceneManager.GetCurrentSceneIndex() end

---Load a scene by index
---@param sceneIndex integer
function SceneManager.LoadScene(sceneIndex) end

-- ===== ENTITIES =====

---The entities of the current scene: thousands of simple things beside the GameObjects (docs/entities.html). An entity is
---an integer, which stays safe to keep when it is gone. A component's value is a table of its fields, an engine value for
---one that is a vector, quaternion or colour (Position, Rotation, Scale, Velocity, Tint), or true for its defaults. What a
---value does not name gets its default.
---@class Entities
Entities = {}

---@alias EntityComponents table<string, table|Vector2|Vector3|Vector4|Quaternion|Color|true> values by component name

---Look = { mesh = "res://rock.obj", material = "res://rock.mat" } draws it: "Cube", "Sphere" and "Quad" are meshes too.
---Sprite = { texture = "res://bird.png", size = Vector2(1, 1), sortingOrder = 2 } draws a flat picture in a 2D game, or a
---plain rectangle or circle without a texture. Its other fields: pivot, regionOffset, regionSize, flipX, flipY, additive, circle.
---Steering = { speed = 3 }, with Seek = { target = Vector3(9, 0, 4) } or Seek = { entity = e }, and Flee likewise, sets its
---Velocity each tick, past everything that has a Body = { radius = 0.5 }.
---BodyShape = { halfExtents = Vector3(4, 1, 0.1) } makes it a box for Near, Nearest and Raycast instead of a ball, and
---BodyShape = { kind = 1, radius = 0.4, height = 1.8 } a capsule. offset moves it, and it turns with the Rotation.
---With Parent = { entity = e, position = Vector3(0, 1, 0), rotation = ..., scale = ... } it follows e, is where that says at
---once, and is destroyed when e is gone. It is an error if e is gone already.
---@param components EntityComponents e.g. { Position = Vector3(0, 5, 0), Lifetime = { seconds = 3 } }
---@return integer entity
function Entities.Create(components) end
---@param components EntityComponents
---@param count integer 0 to 1000000
---@return integer[] entities
function Entities.CreateMany(components, count) end
---A prefab's objects as entities: the root and all that is under it, which follows it. Only the first call for a prefab
---builds its objects.
---@param prefab Prefab|string a Prefab, a res:// path or a UUID
---@param components EntityComponents|nil changes to the root's: { Position = Vector3(0, 5, 0), Heat = { degrees = 80 } }
---@return integer entity the root's
function Entities.Spawn(prefab, components) end
---@param prefab Prefab|string
---@param components EntityComponents|nil
---@param count integer 0 to 1000000
---@return integer[] entities the roots
function Entities.SpawnMany(prefab, components, count) end
---@param entity integer
---@return boolean destroyed false when it was gone already
function Entities.Destroy(entity) end
---@param entity integer
---@return boolean
function Entities.IsAlive(entity) end
---A copy: changing it changes nothing.
---@param entity integer
---@param component string
---@return table|Vector2|Vector3|Vector4|Quaternion|Color|nil value nil when it has none or is gone
function Entities.Get(entity, component) end
---Adds the component, or replaces the one there is
---@param entity integer
---@param component string
---@param value table|Vector2|Vector3|Vector4|Quaternion|Color|true|nil
---@return boolean set false when the entity is gone
function Entities.Set(entity, component, value) end
---@param entity integer
---@param component string
---@return boolean removed false when it had none or is gone
function Entities.Remove(entity, component) end
---The first entity that has every component named, or nil: for the one player, the one boss
---@param ... string
---@return integer|nil
function Entities.First(...) end

---Every entity that has all the components named. An array made for the call: for thousands of them each frame, use a system.
---@param ... string
---@return integer[]
function Entities.All(...) end

---The entities within `radius` of a point, the nearest first: by their edge for one with a Body or BodyShape,
---else by their Position.
---Asked about an entity's own place, that entity is among them.
---@param point Vector3
---@param radius number
---@param ... string only those that have these components too
---@return integer[]
function Entities.Near(point, radius, ...) end

---The nearest of them, and how far its edge is (below 0 for a point inside it); nil when there is none
---@param point Vector3
---@param radius number
---@param ... string
---@return integer|nil entity
---@return number|nil distance
function Entities.Nearest(point, radius, ...) end

---The first entity with a Body or a BodyShape on a line, how far it is and where; nil when there is none. One that the line starts in is not
---met. Colliders are Physics.Raycast's.
---@param from Vector3
---@param direction Vector3 of any length
---@param distance number
---@param ... string only those that have these components too
---@return integer|nil entity
---@return number|nil distance
---@return Vector3|nil point
function Entities.Raycast(from, direction, distance, ...) end

---How many entities have every component named; without names, how many there are
---@param ... string
---@return integer
function Entities.Count(...) end

---What a file in assets/entity-systems/ returns
---@class EntitySystem
---@field stage "fixed"|"frame"|nil "fixed" (the default): each fixed tick; "frame": each frame, before drawing
---@field order integer|nil lowest first (default 0; the engine's own systems have 1000)
---@field parallel boolean|nil true: runs on several threads, WITHOUT the engine API, globals or anything kept between calls. Read docs/entities.html#lua-parallel first.
---@field reads string[]|nil components it needs and does not change
---@field writes string[]|nil components it needs and may change
---@field without string[]|nil entities with one of these are left out
---@field components table<string, table>|nil component types it describes: defaults by field name, or { type = "int", default = 3 }
---@field update fun(chunk: EntityChunk, dt: number) called for each chunk of the entities that match

---Some of a system's entities. Each component named in reads or writes is a table of arrays, one value for each entity from
---1 to count: chunk.Position.x[i], chunk.Heat.degrees[i]. Usable only while the system runs.
---@class EntityChunk
---@field count integer
---@field entities integer[]
---@field [string] table
local EntityChunk = {}
---Entities to make when the system is done
---@param components EntityComponents
---@param count integer|nil default 1
function EntityChunk:Create(components, count) end
---Destroys it when the system is done
---@param entity integer
function EntityChunk:Destroy(entity) end
---Adds or replaces a component when the system is done
---@param entity integer
---@param component string
---@param value table|Vector2|Vector3|Vector4|Quaternion|Color|true|nil
function EntityChunk:Set(entity, component, value) end
---Removes a component when the system is done
---@param entity integer
---@param component string
function EntityChunk:Remove(entity, component) end

-- ===== LAYERS =====

---The project's 32 layers (as in Unity) and which of them collide. A layer mask has bit (1 << layer)
---set for each layer it includes.
---@class Layers
---@field Default integer 0
---@field TransparentFX integer 1
---@field IgnoreRaycast integer 2 ("Ignore Raycast"): left out of queries by default
---@field Water integer 4
---@field UI integer 5
---@field AllLayers integer Every layer (0xFFFFFFFF)
---@field DefaultRaycastMask integer Every layer except Ignore Raycast
Layers = {}

---The mask holding just this layer (1 << layer), or 0 for an out-of-range layer
---@param layer integer
---@return integer
function Layers.MaskOf(layer) end

---The layer with this name, or -1
---@param name string
---@return integer
function Layers.NameToLayer(name) end

---The layer's name, or "" for an unnamed or out-of-range layer
---@param layer integer
---@return string
function Layers.LayerToName(layer) end

---Name a user layer (3, 6..31); an empty name clears it. False for a built-in layer, an
---out-of-range one, or a name another layer already has.
---@param layer integer
---@param name string
---@return boolean
function Layers.SetName(layer, name) end

---The mask of the named layers; unknown names are skipped
---@param ... string
---@return integer
function Layers.GetMask(...) end

---Whether colliders on layers a and b interact (contacts and triggers). Symmetric. Pairs that are
---touching when collision is turned off end with an Exit.
---@param a integer
---@param b integer
---@param collide boolean
function Layers.SetCollision(a, b, collide) end

---@param a integer
---@param b integer
---@return boolean
function Layers.GetCollision(a, b) end

-- ===== PHYSICS =====

---@enum BodyType
BodyType = {
    Static = 0,
    Dynamic = 1,
    Kinematic = 2,
}

---The argument of OnCollisionEnter/Stay/Exit. Safe to keep after the callback: its objects are
---references like any other (see CORE OBJECTS).
---@class Collision
---@field gameObject GameObject The object receiving the callback
---@field otherGameObject GameObject|nil The other object
---@field rigidbody Rigidbody|nil The receiver's Rigidbody (nil for a static collider)
---@field otherRigidbody Rigidbody|nil The other object's Rigidbody (nil for a static collider)
---@field relativeVelocity Vector3
---@field impulse Vector3
---@field contactCount integer
Collision = {}

---A contact point, 1-based
---@param index integer
---@return ContactPoint|nil
function Collision:GetContact(index) end

---@return Vector3
function Collision:GetAverageContactPoint() end

---@class ContactPoint
---@field point Vector3
---@field normal Vector3
---@field separation number
---@field normalImpulse number
ContactPoint = {}

---The argument of OnTriggerEnter/Stay/Exit; safe to keep, like Collision
---@class Trigger
---@field gameObject GameObject
---@field otherGameObject GameObject|nil
---@field rigidbody Rigidbody|nil
---@field otherRigidbody Rigidbody|nil
Trigger = {}

---A raycast hit. Safe to keep: its objects are references like any other (see CORE OBJECTS).
---@class RaycastHit
---@field point Vector3
---@field normal Vector3
---@field distance number
---@field gameObject GameObject|nil The hit body's object (its Rigidbody's object for a compound body)
---@field collider Component|nil The collider that was hit, as its own type (BoxCollider, ...)
---@field rigidbody Rigidbody|nil nil for a static collider
RaycastHit = {}

---@class Physics
Physics = {}

---The closest hit along a ray, or nil. Without physics (no backend, or built without PhysX) nothing is hit.
---A zero direction or a distance that is not above 0 hits nothing; a ray that starts inside a collider hits it at distance 0.
---@param origin Vector3
---@param direction Vector3 normalised internally
---@param maxDistance number|nil default and maximum (longer ones, math.huge included, are clamped): 1e9
---@param layerMask integer|nil default: Layers.DefaultRaycastMask (every layer except Ignore Raycast); Layers.AllLayers or -1 for every layer
---@return RaycastHit|nil
function Physics.Raycast(origin, direction, maxDistance, layerMask) end

---Every hit along a ray, nearest first (an empty table for none). Arguments as Physics.Raycast.
---@param origin Vector3
---@param direction Vector3
---@param maxDistance number|nil
---@param layerMask integer|nil
---@return RaycastHit[]
function Physics.RaycastAll(origin, direction, maxDistance, layerMask) end

---The closest hit of a sphere swept along a direction, or nil. The same hit table as Physics.Raycast: `point` is on the
---surface that was hit and `distance` is how far the sphere's centre travelled. A sphere that starts inside a collider
---hits it at distance 0 (the normal is the opposite of the direction, the point is `origin`). A zero direction, a
---negative distance or a radius that is not above zero hits nothing. Sweeps are limited to a distance of 1e7.
---@param origin Vector3 the sphere's centre
---@param radius number above 0
---@param direction Vector3 normalised internally
---@param maxDistance number|nil default and maximum (longer ones, math.huge included, are clamped): 1e7
---@param layerMask integer|nil as Physics.Raycast
---@return RaycastHit|nil
function Physics.SphereCast(origin, radius, direction, maxDistance, layerMask) end

---The closest hit of a capsule swept along a direction, or nil. The capsule is the segment point0-point1 (the centres
---of its two end spheres) with a radius, as in Unity; equal points make a sphere. The hit table, the start-inside
---rule and the limits are those of Physics.SphereCast; `distance` is how far the capsule's centre (the middle of the
---segment) travelled.
---@param point0 Vector3
---@param point1 Vector3
---@param radius number above 0
---@param direction Vector3 normalised internally
---@param maxDistance number|nil default and maximum (longer ones, math.huge included, are clamped): 1e7
---@param layerMask integer|nil as Physics.Raycast
---@return RaycastHit|nil
function Physics.CapsuleCast(point0, point1, radius, direction, maxDistance, layerMask) end

---One collider an overlap query found
---@class OverlapHit
---@field gameObject GameObject|nil The collider's body's object (its Rigidbody's object for a compound body)
---@field collider Component|nil The collider, as its own type (BoxCollider, ...)
---@field rigidbody Rigidbody|nil nil for a static collider
OverlapHit = {}

---Every collider that overlaps a sphere, each once, as an array ordered by body, then by the order the colliders were
---added to it (an empty table for none, or for a radius that is not above 0). A collider that only touches the
---sphere's surface may or may not be found.
---@param center Vector3
---@param radius number above 0
---@param layerMask integer|nil as Physics.Raycast
---@return OverlapHit[]
function Physics.OverlapSphere(center, radius, layerMask) end

---Every collider that overlaps a box, as Physics.OverlapSphere. The box has the given half extents (each above 0)
---around `center`, turned by `rotation`.
---@param center Vector3
---@param halfExtents Vector3 half the box's size on each axis
---@param rotation Quaternion|nil default: Quaternion.Identity
---@param layerMask integer|nil as Physics.Raycast
---@return OverlapHit[]
function Physics.OverlapBox(center, halfExtents, rotation, layerMask) end

---Every collider that overlaps a capsule (the segment point0-point1 with a radius, as Physics.CapsuleCast), as
---Physics.OverlapSphere.
---@param point0 Vector3
---@param point1 Vector3
---@param radius number above 0
---@param layerMask integer|nil as Physics.Raycast
---@return OverlapHit[]
function Physics.OverlapCapsule(point0, point1, radius, layerMask) end

---True only when the GPU physics scene is up (physics.gpu is auto or on, and the CUDA probe succeeded).
---@return boolean
function Physics.IsGpuAvailable() end

---@alias BodyType2D integer
---@class BodyType2DValues
---@field Static BodyType2D
---@field Dynamic BodyType2D
---@field Kinematic BodyType2D
BodyType2D = {}

---A point of a 2D contact. The normal points from the other collider to this one.
---@class ContactPoint2D
---@field point Vector2
---@field normal Vector2
---@field separation number
---@field normalImpulse number
---@field tangentImpulse number
ContactPoint2D = {}

---The argument of OnCollisionEnter2D/Stay2D/Exit2D. Safe to keep after the callback: its objects are checked references.
---relativeVelocity is after this step's solve, so it is not the approach speed.
---@class Collision2D
---@field gameObject GameObject|nil The object receiving the callback
---@field otherGameObject GameObject|nil The other object
---@field rigidbody Rigidbody2D|nil nil for a collider alone
---@field otherRigidbody Rigidbody2D|nil nil for a collider alone
---@field collider BoxCollider2D|CircleCollider2D|PolygonCollider2D|nil nil when it was removed
---@field otherCollider BoxCollider2D|CircleCollider2D|PolygonCollider2D|nil nil when it was removed
---@field relativeVelocity Vector2
---@field impulse Vector2
---@field contactCount integer
Collision2D = {}

---A contact point, 1-based
---@param index integer
---@return ContactPoint2D|nil
function Collision2D:GetContact(index) end

---@return Vector2
function Collision2D:GetAverageContactPoint() end

---The argument of OnTriggerEnter2D/Stay2D/Exit2D; safe to keep, like Collision2D
---@class Trigger2D
---@field gameObject GameObject|nil
---@field otherGameObject GameObject|nil
---@field rigidbody Rigidbody2D|nil
---@field otherRigidbody Rigidbody2D|nil
---@field collider BoxCollider2D|CircleCollider2D|PolygonCollider2D|nil
---@field otherCollider BoxCollider2D|CircleCollider2D|PolygonCollider2D|nil
Trigger2D = {}

---What a 2D ray or cast found
---@class RaycastHit2D
---@field point Vector2
---@field normal Vector2
---@field distance number
---@field gameObject GameObject|nil
---@field collider BoxCollider2D|CircleCollider2D|PolygonCollider2D|nil
---@field rigidbody Rigidbody2D|nil nil for a collider alone

---One collider a 2D overlap found
---@class OverlapHit2D
---@field gameObject GameObject|nil
---@field collider BoxCollider2D|CircleCollider2D|PolygonCollider2D|nil
---@field rigidbody Rigidbody2D|nil nil for a collider alone

---2D physics on the loaded scene (docs/physics2d.html). Every query finds nothing when the scene has no 2D component, or in a
---build without Box2D. A layerMask of -1 means every layer; the default is every layer but Ignore Raycast.
---@class Physics2D
Physics2D = {}

---The nearest hit, or nil
---@param origin Vector2
---@param direction Vector2
---@param maxDistance? number
---@param layerMask? integer
---@param ignoreTriggers? boolean
---@return RaycastHit2D|nil
function Physics2D.Raycast(origin, direction, maxDistance, layerMask, ignoreTriggers) end

---Every hit, nearest first
---@param origin Vector2
---@param direction Vector2
---@param maxDistance? number
---@param layerMask? integer
---@param ignoreTriggers? boolean
---@return RaycastHit2D[]
function Physics2D.RaycastAll(origin, direction, maxDistance, layerMask, ignoreTriggers) end

---@param origin Vector2
---@param radius number
---@param direction Vector2
---@param maxDistance? number
---@param layerMask? integer
---@param ignoreTriggers? boolean
---@return RaycastHit2D|nil
function Physics2D.CircleCast(origin, radius, direction, maxDistance, layerMask, ignoreTriggers) end

---@param origin Vector2
---@param halfExtents Vector2
---@param angle number|nil Radians
---@param direction Vector2
---@param maxDistance? number
---@param layerMask? integer
---@param ignoreTriggers? boolean
---@return RaycastHit2D|nil
function Physics2D.BoxCast(origin, halfExtents, angle, direction, maxDistance, layerMask, ignoreTriggers) end

---@param center Vector2
---@param radius number
---@param layerMask? integer
---@param ignoreTriggers? boolean
---@return OverlapHit2D[]
function Physics2D.OverlapCircle(center, radius, layerMask, ignoreTriggers) end

---@param center Vector2
---@param halfExtents Vector2
---@param angle? number Radians
---@param layerMask? integer
---@param ignoreTriggers? boolean
---@return OverlapHit2D[]
function Physics2D.OverlapBox(center, halfExtents, angle, layerMask, ignoreTriggers) end

---The loaded scene's gravity; wakes its dynamic bodies. It ends with the scene. A top-down game sets it to zero.
---@param gravity Vector2
function Physics2D.SetGravity(gravity) end

---The loaded scene's gravity, or the default when it has no 2D world
---@return Vector2
function Physics2D.GetGravity() end

---A 2D body: uses the object's world x, y and rotation about z.
---@class Rigidbody2D : Component
Rigidbody2D = {}
---@param bodyType BodyType2D
function Rigidbody2D:SetBodyType(bodyType) end
---@return BodyType2D
function Rigidbody2D:GetBodyType() end
---Overrides the mass worked out from the colliders' density
---@param mass number
function Rigidbody2D:SetMass(mass) end
---@return number
function Rigidbody2D:GetMass() end
function Rigidbody2D:UseAutoMass() end
---@return boolean
function Rigidbody2D:UsesAutoMass() end
---Kept and applied when the body exists, if it does not yet
---@param velocity Vector2
function Rigidbody2D:SetLinearVelocity(velocity) end
---@return Vector2
function Rigidbody2D:GetLinearVelocity() end
---@param radiansPerSecond number
function Rigidbody2D:SetAngularVelocity(radiansPerSecond) end
---@return number
function Rigidbody2D:GetAngularVelocity() end
---@param damping number
function Rigidbody2D:SetLinearDamping(damping) end
---@return number
function Rigidbody2D:GetLinearDamping() end
---@param damping number
function Rigidbody2D:SetAngularDamping(damping) end
---@return number
function Rigidbody2D:GetAngularDamping() end
---@param scale number
function Rigidbody2D:SetGravityScale(scale) end
---@return number
function Rigidbody2D:GetGravityScale() end
---@param fixed boolean
function Rigidbody2D:SetFixedRotation(fixed) end
---@return boolean
function Rigidbody2D:IsFixedRotation() end
---Continuous collision against other moving bodies, for fast projectiles
---@param bullet boolean
function Rigidbody2D:SetBullet(bullet) end
---@return boolean
function Rigidbody2D:IsBullet() end
---@param force Vector2
function Rigidbody2D:AddForce(force) end
---@param impulse Vector2
function Rigidbody2D:AddImpulse(impulse) end
---@param torque number
function Rigidbody2D:AddTorque(torque) end
---@param impulse number
function Rigidbody2D:AddAngularImpulse(impulse) end

---What every 2D collider has. Sizes ignore the transform's scale.
---@class Collider2D : Component
local Collider2D = {}
---A trigger reports overlaps and does not collide. Toggling it ends and restarts its pairs.
---@param isTrigger boolean
function Collider2D:SetIsTrigger(isTrigger) end
---@return boolean
function Collider2D:IsTrigger() end
---dynamicFriction and restitution apply
---@param material PhysicsMaterial
function Collider2D:SetMaterial(material) end
---@return PhysicsMaterial
function Collider2D:GetMaterial() end
---@param offset Vector2
function Collider2D:SetOffset(offset) end
---@return Vector2
function Collider2D:GetOffset() end
---@param density number
function Collider2D:SetDensity(density) end
---@return number
function Collider2D:GetDensity() end
---Moves what touches this surface along it, for conveyors
---@param speed number
function Collider2D:SetSurfaceSpeed(speed) end
---@return number
function Collider2D:GetSurfaceSpeed() end

---@class BoxCollider2D : Collider2D
BoxCollider2D = {}
---@param size Vector2
function BoxCollider2D:SetSize(size) end
---@return Vector2
function BoxCollider2D:GetSize() end
---@param halfExtents Vector2
function BoxCollider2D:SetHalfExtents(halfExtents) end
---@return Vector2
function BoxCollider2D:GetHalfExtents() end

---@class CircleCollider2D : Collider2D
CircleCollider2D = {}
---@param radius number
function CircleCollider2D:SetRadius(radius) end
---@return number
function CircleCollider2D:GetRadius() end

---A convex polygon of 3 to 8 points
---@class PolygonCollider2D : Collider2D
PolygonCollider2D = {}
---@param vertices Vector2[]
function PolygonCollider2D:SetVertices(vertices) end
---@return Vector2[]
function PolygonCollider2D:GetVertices() end

---What a Joint2D allows (issue #445)
---@enum JointType2D
JointType2D = {
    Fixed = 0,
    Hinge = 1,
    Slider = 2,
    Distance = 3,
    Wheel = 4,
    Target = 5,
}

---A deformable 2D body (Box2D): a ring of nodes joined by springs to each other and to a centre, drawn filled. The body is
---made in the first FixedUpdate from the object's position, rotation and scale; the object then follows the centre,
---moving it moves the whole body, and changing the shape or a physics setting rebuilds it at rest. The nodes collide by
---the object's layer. Queries find the nodes (not the area between them) with no collider in the hit, and collision and
---trigger messages come to the object as one body, with no collider and no rigidbody on its side
---@class SoftBody2D : Component
SoftBody2D = {}

---@param radius number
---@param nodes integer 3 to 64
function SoftBody2D:SetCircle(radius, nodes) end
---@param size Vector2
---@param nodes integer 3 to 64 (at least 4 are used)
function SoftBody2D:SetBox(size, nodes) end
---@param points Vector2[] 3 to 64 points around the object's origin, either winding
function SoftBody2D:SetOutline(points) end
---@return "Circle"|"Box"|"Outline"
function SoftBody2D:GetShape() end
---@return integer
function SoftBody2D:GetNodeCount() end
---@param node integer 1 to GetNodeCount()
---@return Vector2 its world position
function SoftBody2D:GetNodePosition(node) end
---@return Vector2[] world positions, in outline order
function SoftBody2D:GetNodePositions() end
---@return Vector2
function SoftBody2D:GetCentre() end
---@return Vector2 the centre's velocity
function SoftBody2D:GetVelocity() end
---Holds a node where it is, or lets it go
---@param node integer 1 to GetNodeCount()
---@param pinned boolean
function SoftBody2D:SetNodePinned(node, pinned) end
---@param node integer
---@return boolean
function SoftBody2D:IsNodePinned(node) end
---An impulse on the whole body; nothing before there is a body
---@param impulse Vector2
function SoftBody2D:AddImpulse(impulse) end
---Rebuilds the body at rest where the object is, in the next FixedUpdate
function SoftBody2D:Rebuild() end
---@return boolean
function SoftBody2D:HasBody() end
---@param edgeFrequency number hertz, the outline's springs (default 8)
---@param edgeDamping number damping ratio (default 0.5)
---@param shapeFrequency number hertz, the springs to the centre (default 3)
---@param shapeDamping number damping ratio (default 0.5)
function SoftBody2D:SetStiffness(edgeFrequency, edgeDamping, shapeFrequency, shapeDamping) end
---@return number edgeFrequency
---@return number edgeDamping
---@return number shapeFrequency
---@return number shapeDamping
function SoftBody2D:GetStiffness() end
---@param radius number each node's collision circle, in metres (default 0.1)
function SoftBody2D:SetNodeRadius(radius) end
---@return number
function SoftBody2D:GetNodeRadius() end
---@param density number
function SoftBody2D:SetDensity(density) end
---@return number
function SoftBody2D:GetDensity() end
---@param friction number
function SoftBody2D:SetFriction(friction) end
---@return number
function SoftBody2D:GetFriction() end
---@param bounciness number
function SoftBody2D:SetBounciness(bounciness) end
---@return number
function SoftBody2D:GetBounciness() end
---@param scale number
function SoftBody2D:SetGravityScale(scale) end
---@return number
function SoftBody2D:GetGravityScale() end
---@param damping number
function SoftBody2D:SetLinearDamping(damping) end
---@return number
function SoftBody2D:GetLinearDamping() end
---@param color Color
function SoftBody2D:SetColor(color) end
---@return Color
function SoftBody2D:GetColor() end
---@param path string|nil an image mapped over the rest shape; nil for the colour alone
function SoftBody2D:SetTexture(path) end
---@param order integer lower draws first
function SoftBody2D:SetSortingOrder(order) end
---@return integer
function SoftBody2D:GetSortingOrder() end
---@param mode "Alpha"|"Additive"
function SoftBody2D:SetBlendMode(mode) end
---@return "Alpha"|"Additive"
function SoftBody2D:GetBlendMode() end

---Joins this object's 2D body (its Rigidbody2D's, or a collider's static body) to another object's, or to the world. Made in
---the first fixed step in which both bodies exist, from their poses then (that pose is its zero). A value of the wrong type,
---a non-finite number or settings the joint cannot use raises an error. Scripts on the object get OnJointBreak2D(joint) when
---it breaks, and the component then disables itself.
---@class Joint2D : Component
Joint2D = {}
---@param jointType JointType2D
function Joint2D:SetJointType(jointType) end
---@return JointType2D
function Joint2D:GetJointType() end
---The object whose 2D body this one is joined to; nil joins it to the world (Target ignores it)
---@param body GameObject|nil
function Joint2D:SetConnectedBody(body) end
---@return GameObject|nil
function Joint2D:GetConnectedBody() end
---The joint's point on this body, in its local space
---@param anchor Vector2
function Joint2D:SetAnchor(anchor) end
---@return Vector2
function Joint2D:GetAnchor() end
---The point on the connected body (its local space), or the world point without one
---@param anchor Vector2
function Joint2D:SetConnectedAnchor(anchor) end
---@return Vector2
function Joint2D:GetConnectedAnchor() end
---Slider and Wheel: the direction in this body's local space (not zero)
---@param axis Vector2
function Joint2D:SetAxis(axis) end
---@return Vector2
function Joint2D:GetAxis() end
---@param collide boolean
function Joint2D:SetCollideConnected(collide) end
---@return boolean
function Joint2D:GetCollideConnected() end
---Degrees within -178 to 178 for a hinge, metres otherwise; a hinge, slider or wheel range holds 0
---@param enabled boolean
---@param min number
---@param max number
function Joint2D:SetLimits(enabled, min, max) end
---@return boolean
function Joint2D:GetUseLimits() end
---@return number
function Joint2D:GetLimitMin() end
---@return number
function Joint2D:GetLimitMax() end
---Frequency in hertz and damping ratio, neither negative. Target always uses its spring.
---@param enabled boolean
---@param frequency number
---@param damping number
function Joint2D:SetSpring(enabled, frequency, damping) end
---@return boolean
function Joint2D:GetUseSpring() end
---@return number
function Joint2D:GetSpringFrequency() end
---@return number
function Joint2D:GetSpringDamping() end
---Degrees per second and newton-metres for a hinge or wheel; metres per second and newtons for a slider or distance joint
---@param enabled boolean
---@param speed number
---@param maxForce number
function Joint2D:SetMotor(enabled, speed, maxForce) end
---@return boolean
function Joint2D:GetUseMotor() end
---@return number
function Joint2D:GetMotorSpeed() end
---@return number
function Joint2D:GetMaxMotorForce() end
---Target: the world point the anchor is pulled toward (the connected anchor), without making the joint again
---@param target Vector2
function Joint2D:SetTarget(target) end
---@return Vector2
function Joint2D:GetTarget() end
---Target: the most force its spring applies (newtons)
---@param force number
function Joint2D:SetMaxForce(force) end
---@return number
function Joint2D:GetMaxForce() end
---The reaction force past which the joint breaks; 0 or math.huge never breaks
---@param force number
function Joint2D:SetBreakForce(force) end
---@return number
function Joint2D:GetBreakForce() end
---@param torque number
function Joint2D:SetBreakTorque(torque) end
---@return number
function Joint2D:GetBreakTorque() end
---The 2D world holds the joint now
---@return boolean
function Joint2D:IsCreated() end
---Hinge: degrees from the zero pose
---@return number
function Joint2D:GetJointAngle() end
---Slider: metres along the axis; Distance: the current length
---@return number
function Joint2D:GetJointTranslation() end
---@return Vector2
function Joint2D:GetReactionForce() end
---@return number
function Joint2D:GetReactionTorque() end
---@alias Sprite2DShape integer
---@class Sprite2DShapeValues
---@field Rect Sprite2DShape
---@field Triangle Sprite2DShape
---@field Circle Sprite2DShape
---@field RegularPolygon Sprite2DShape
---@field Polygon Sprite2DShape
Sprite2DShape = {}

---A flat shape in the object's x, y plane (docs/sprite2d.html): filled or outlined, coloured, optionally textured. Lower sorting
---orders draw first; equal ones back to front by depth.
---@class Sprite2D : Component
Sprite2D = {}
---@param shape Sprite2DShape
function Sprite2D:SetShape(shape) end
---@return Sprite2DShape
function Sprite2D:GetShape() end

---Draw with a user shader (a .n2shader asset) instead of the built-in one; nil goes back and forgets the parameter values. The sprite's texture is the shader's baseColorTexture, its colour the baseColor, and its saturation and flash are not applied. Runtime only: not saved in the scene, a prefab, a snapshot or any state hash.
---@param path string|nil a res:// path to a .n2shader
function Sprite2D:SetShader(path) end
---@return string|nil path the shader's path, nil for the built-in one
function Sprite2D:GetShader() end
---The shader's parameters, as a MaterialInstance on this component's own material (nothing else shares it). nil when there is no shader.
---@return MaterialInstance|nil instance
function Sprite2D:GetMaterialInstance() end
---World units; for a circle or regular polygon, the diameter on each axis
---@param size Vector2
function Sprite2D:SetSize(size) end
---@return Vector2
function Sprite2D:GetSize() end
---RegularPolygon: 3 to 64
---@param sides integer
function Sprite2D:SetSides(sides) end
---@return integer
function Sprite2D:GetSides() end
---Polygon: 3 to 64 convex points, in units of the size
---@param vertices Vector2[]
function Sprite2D:SetVertices(vertices) end
---@return Vector2[]
function Sprite2D:GetVertices() end
---0 fills; above 0, only a border this wide, in world units
---@param width number
function Sprite2D:SetOutline(width) end
---@return number
function Sprite2D:GetOutline() end
---@param color Color
function Sprite2D:SetColor(color) end
---@return Color
function Sprite2D:GetColor() end
---1 (the default) draws the colour as it is, 0 grey (its own luminance), in between mixes, above 1 strengthens it
---(stored clamped to 0..4). sprite:SetSaturation(0) is a greyed-out icon. Saved with the scene.
---@param saturation number
function Sprite2D:SetSaturation(saturation) end
---@return number
function Sprite2D:GetSaturation() end
---A colour mixed over the sprite by its alpha, after the saturation; the sprite's own alpha (its shape) is unchanged.
---Color.new(1, 1, 1, 0.8) for a few frames is a hit flash; a hue that cycles each frame is a rainbow. Color.new(0, 0, 0, 0) (the
---default) is none. Saved with the scene.
---@param flash Color
function Sprite2D:SetFlash(flash) end
---@return Color
function Sprite2D:GetFlash() end
---How the sprite mixes with what is behind it, on every renderer (the software one included): "Alpha" (the default),
---"Additive" (adds its colour: glows, halos, neon) or "Multiply" (what is behind times its colour; alpha unused, so transparent
---texels must be white). No user shader needed. With a user shader that declares a state.blend hint, the hint wins. Saved with
---the scene. Another name is an error.
---@param mode "Alpha"|"Additive"|"Multiply"
function Sprite2D:SetBlendMode(mode) end
---@return "Alpha"|"Additive"|"Multiply"
function Sprite2D:GetBlendMode() end
---A res:// path to an image, or nil for a plain colour
---@param path string|nil
function Sprite2D:SetTexture(path) end
---Show a RenderTexture (issue #445), or nil for none. GetTexture then returns "" (it has no path)
---@param texture RenderTexture|nil
function Sprite2D:SetRenderTexture(texture) end
---@return boolean
function Sprite2D:HasTexture() end
---The texture's resource path (as SetTexture takes it), or nil without one
---@return string|nil
function Sprite2D:GetTexture() end
---The texture's size in pixels, or nil without a texture
---@return Vector2|nil
function Sprite2D:GetTextureSize() end
---Makes this sprite's texture an outline of `source` (a res:// path, or a Sprite2D whose texture it takes): the source's
---shape grown by `widthPixels` (a whole number, 0 to 256) and padded by it on every side, in `color`, transparent elsewhere.
---Made once on the CPU and cached, so asking again is cheap. Draw it behind the source (a lower sorting order), sized up by
---the padding: see docs/sprite2d.html#texture-outline. A bad source or width raises an error and keeps the texture.
---@param source string|Sprite2D
---@param widthPixels integer
---@param color Color
function Sprite2D:SetOutlineTextureOf(source, widthPixels, color) end
---The part of the texture shown, in uv with v up: its lower-left corner and its size
---@param offset Vector2
---@param size Vector2
function Sprite2D:SetRegion(offset, size) end
---@return Vector2
function Sprite2D:GetRegionOffset() end
---@return Vector2
function Sprite2D:GetRegionSize() end
---@param flip boolean
function Sprite2D:SetFlipX(flip) end
---@return boolean
function Sprite2D:GetFlipX() end
---@param flip boolean
function Sprite2D:SetFlipY(flip) end
---@return boolean
function Sprite2D:GetFlipY() end
---Where the object's position sits within the size: (0.5, 0.5) is the middle
---@param pivot Vector2
function Sprite2D:SetPivot(pivot) end
---@return Vector2
function Sprite2D:GetPivot() end
---Lower draws first
---@param order integer
function Sprite2D:SetSortingOrder(order) end
---@return integer
function Sprite2D:GetSortingOrder() end

---@alias Blend2DName "Alpha"|"Additive"
---@alias LineJoinName "Miter"|"Bevel"
---@alias LineCapName "Butt"|"Square"

---A polyline drawn as one mesh (docs/meshes.html#lines): flat in the x, y plane of its space, in the Transparent queue by
---sorting order. Points are in the object's space unless SetUseWorldSpace(true).
---@class LineRenderer : Component
LineRenderer = {}
---Replaces every point (at most 16384; more is an error)
---@param points (Vector2|Vector3)[]
function LineRenderer:SetPositions(points) end
---@return Vector3[]
function LineRenderer:GetPositions() end
---Point i (1-based, 1 to the count; anything else is an error)
---@param index integer
---@param point Vector2|Vector3
function LineRenderer:SetPosition(index, point) end
---@param index integer
---@return Vector3
function LineRenderer:GetPosition(index) end
---Fewer drops the last points, more adds points at the origin (0 to 16384)
---@param count integer
function LineRenderer:SetPositionCount(count) end
---@return integer
function LineRenderer:GetPositionCount() end
---Both the start and end width
---@param width number
function LineRenderer:SetWidth(width) end
---@param width number
function LineRenderer:SetStartWidth(width) end
---@return number
function LineRenderer:GetStartWidth() end
---@param width number
function LineRenderer:SetEndWidth(width) end
---@return number
function LineRenderer:GetEndWidth() end
---Both the start and end colour
---@param color Color
function LineRenderer:SetColor(color) end
---@param color Color
function LineRenderer:SetStartColor(color) end
---@return Color
function LineRenderer:GetStartColor() end
---@param color Color
function LineRenderer:SetEndColor(color) end
---@return Color
function LineRenderer:GetEndColor() end
---@param loop boolean joins the last point back to the first
function LineRenderer:SetLoop(loop) end
---@return boolean
function LineRenderer:GetLoop() end
---@param world boolean
function LineRenderer:SetUseWorldSpace(world) end
---@return boolean
function LineRenderer:GetUseWorldSpace() end
---@param join LineJoinName
function LineRenderer:SetJoin(join) end
---@return LineJoinName
function LineRenderer:GetJoin() end
---The longest miter, in half widths, before a corner is bevelled (default 4)
---@param limit number
function LineRenderer:SetMiterLimit(limit) end
---@return number
function LineRenderer:GetMiterLimit() end
---@param cap LineCapName
function LineRenderer:SetCap(cap) end
---@return LineCapName
function LineRenderer:GetCap() end
---@param mode Blend2DName
function LineRenderer:SetBlendMode(mode) end
---@return Blend2DName
function LineRenderer:GetBlendMode() end
---Lower draws first
---@param order integer
function LineRenderer:SetSortingOrder(order) end
---@return integer
function LineRenderer:GetSortingOrder() end

-- ===== STATE MACHINES AND BEHAVIOUR TREES (docs/decisions.html) =====

---A function that gets the script first, or the name of one of the script's own functions
---@alias DecisionCall string|function

---A way out of a state. All that it has must hold: `when` says yes, `after` seconds have passed in the state, and what runs
---inside the state has just ended so.
---@class StateMachineWay
---@field to string
---@field when? DecisionCall fun(self): boolean
---@field after? number
---@field on? "success"|"failure"|"end"

---@class StateMachineState
---@field enter? DecisionCall fun(self, from: string|nil)
---@field update? DecisionCall fun(self, dt: number): string|nil the state to go to
---@field exit? DecisionCall fun(self, to: string|nil)
---@field go? StateMachineWay[] the first that holds is taken
---@field tree? BehaviourTreeNode runs inside the state
---@field machine? StateMachineDefinition runs inside the state
---@field ends? "success"|"failure" being in this state ends the machine

---@class StateMachineDefinition
---@field initial string
---@field states table<string, StateMachineState>
---@field always? StateMachineWay[] ways out of every state, looked at first

---@class StateMachine
StateMachine = {}
---@param self table the script
---@param definition StateMachineDefinition
---@param field string|nil a string field of the script that holds all of its state; replicated, it is in rollback snapshots
---@return StateMachine
function StateMachine.New(self, definition, field) end
---One step; the first one enters `initial`
---@param dt number seconds
---@return "running"|"success"|"failure"
function StateMachine:Update(dt) end
---To another state now, or when the function of the machine that calls this has returned
---@param state string
function StateMachine:Go(state) end
---Leaves the state; the next Update begins again
function StateMachine:Stop() end
---@return string|nil
function StateMachine:GetState() end
---With the states of the machines inside: "fight/reload"
---@return string|nil
function StateMachine:GetPath() end
---@return number seconds
function StateMachine:GetTimeInState() end
---@return string
function StateMachine:Save() end
---@param text string what Save gave
---@return boolean taken false for a text that cannot be of this definition; nothing changes then
function StateMachine:Load(text) end

---A node: a function, the name of one of the script's own, or a table. The nodes under it are the table's list.
---@class BehaviourTreeNodeTable
---@field type? "sequence"|"selector"|"parallel"|"invert"|"succeed"|"repeat"|"cooldown"|"limit"|"wait" not with run or check
---@field name? string for the inspector
---@field run? DecisionCall fun(self, dt: number, node: table): boolean|"running"|"success"|"failure"|nil nil is a failure
---@field check? DecisionCall fun(self, dt: number, node: table): any anything but false and nil succeeds
---@field enter? DecisionCall fun(self, node: table) before the first call of run
---@field exit? DecisionCall fun(self, how: "success"|"failure"|"aborted")
---@field reactive? boolean a sequence or selector that asks from its first node every time
---@field need? integer how many of a parallel's nodes must succeed; all of them unless you say
---@field times? integer of a repeat; for ever unless you say
---@field seconds? number of a wait, cooldown or limit
---@field [integer] BehaviourTreeNode

---@alias BehaviourTreeNode BehaviourTreeNodeTable|DecisionCall

---@class BehaviourTree
BehaviourTree = {}
---@param self table the script
---@param definition BehaviourTreeNode
---@param field string|nil a string field of the script that holds all of its state; replicated, it is in rollback snapshots
---@return BehaviourTree
function BehaviourTree.New(self, definition, field) end
---@param dt number seconds
---@return "running"|"success"|"failure"
function BehaviourTree:Update(dt) end
---Aborts what runs. Cooldowns go on.
function BehaviourTree:Stop() end
---@return boolean
function BehaviourTree:IsRunning() end
---@return string
function BehaviourTree:Save() end
---@param text string what Save gave
---@return boolean taken false for a text that cannot be of this definition; nothing changes then
function BehaviourTree:Load(text) end

---The ground of the current scene's NavMeshSurfaces (docs/navigation.html). A point counts as on it when it is within `reach`,
---2 units unless you say otherwise. With several surfaces the one nearest to the first point answers.
NavMesh = {}
---The shortest way from one point to another: the corners to walk to in turn, first the start and last the end
---@param from Vector3
---@param to Vector3
---@param reach number|nil
---@return Vector3[]|nil corners nil when one of the two is not near the ground
---@return boolean complete false when the goal cannot be reached: the way then ends at the nearest place that can
function NavMesh.FindPath(from, to, reach) end
---The nearest place to stand on
---@param point Vector3
---@param reach number|nil
---@return Vector3|nil
function NavMesh.NearestPoint(point, reach) end
---Where the edge of the ground stops a straight walk
---@param from Vector3
---@param to Vector3
---@return Vector3|nil hit nil when nothing does
function NavMesh.Raycast(from, to) end
---A place on the ground, every one as likely, from the engine's random numbers
---@return Vector3|nil
function NavMesh.RandomPoint() end

---Where agents of one size can walk in the scene, baked from what stands still (docs/navigation.html). Settings count from the
---next Bake.
---@class NavMeshSurface : Component
NavMeshSurface = {}
---Bakes what stands in the scene now: after your script has built or changed the level
---@return boolean baked
---@return string|nil why not; the ground stays what it was then
function NavMeshSurface:Bake() end
---@return boolean
function NavMeshSurface:HasMesh() end
---Uses a baked file; nil goes back to baking by itself
---@param path string|nil "res://levels/one.navmesh"
function NavMeshSurface:SetNavMesh(path) end
---@param source "Both"|"Meshes"|"Colliders"
function NavMeshSurface:SetSource(source) end
---@return "Both"|"Meshes"|"Colliders"
function NavMeshSurface:GetSource() end
---@param mask integer a bit for each layer; -1 is every layer
function NavMeshSurface:SetLayerMask(mask) end
---@return integer
function NavMeshSurface:GetLayerMask() end
---@param half Vector3 half the size of the box around the object that is baked; 0 on an axis takes all
function NavMeshSurface:SetArea(half) end
---@return Vector3
function NavMeshSurface:GetArea() end
---Agents keep this far from walls and edges
---@param value number 0 to 100 (default 0.5)
function NavMeshSurface:SetAgentRadius(value) end
---@return number
function NavMeshSurface:GetAgentRadius() end
---Where there is less room above, they do not go
---@param value number 0.01 to 1000 (default 2)
function NavMeshSurface:SetAgentHeight(value) end
---@return number
function NavMeshSurface:GetAgentHeight() end
---The steepest ground they walk on
---@param value number degrees, 0 to 85 (default 45)
function NavMeshSurface:SetMaxSlope(value) end
---@return number
function NavMeshSurface:GetMaxSlope() end
---The tallest step they walk up
---@param value number 0 to 100 (default 0.4)
function NavMeshSurface:SetMaxStep(value) end
---@return number
function NavMeshSurface:GetMaxStep() end
---How finely the ground is measured
---@param value number 0 to 100 (default 0: a third of the radius, or more for a tall agent)
function NavMeshSurface:SetCellSize(value) end
---@return number
function NavMeshSurface:GetCellSize() end
---Smaller pieces of ground are left out
---@param value number square units, 0 to 1,000,000 (default 2)
function NavMeshSurface:SetMinArea(value) end
---@return number
function NavMeshSurface:GetMinArea() end

---Walks its object along the ground of a NavMeshSurface, in fixed ticks; with a CharacterController on the object it steers that
---(docs/navigation.html#agents)
---@class NavAgent : Component
NavAgent = {}
---Starts to walk there, or to the nearest place that can be reached
---@param goal Vector3
---@return boolean started false when the goal or the agent is not near the ground: it goes on with what it was doing
function NavAgent:SetDestination(goal) end
---Stands still and forgets the goal
function NavAgent:Stop() end
---@return boolean false once it has arrived
function NavAgent:IsMoving() end
---@return Vector3
function NavAgent:GetDestination() end
---@return "None"|"Partial"|"Complete" Partial: it cannot reach the goal itself
function NavAgent:GetPathStatus() end
---@return number
function NavAgent:GetRemainingDistance() end
---@return Vector3[] the corners it still has to pass, the next one first
function NavAgent:GetCorners() end
---@return Vector3 units a second
function NavAgent:GetVelocity() end
---Units a second
---@param value number 0 to 1000 (default 3.5)
function NavAgent:SetSpeed(value) end
---@return number
function NavAgent:GetSpeed() end
---Units a second, a second, also for slowing down at the goal
---@param value number 0 to 100,000 (default 20); 0: at full speed at once
function NavAgent:SetAcceleration(value) end
---@return number
function NavAgent:GetAcceleration() end
---Degrees a second towards where it goes, +Z in front
---@param value number 0 to 100,000 (default 360); 0: it does not turn
function NavAgent:SetTurnSpeed(value) end
---@return number
function NavAgent:GetTurnSpeed() end
---It has arrived this far from its goal
---@param value number 0 to 1000 (default 0.1)
function NavAgent:SetStoppingDistance(value) end
---@return number
function NavAgent:GetStoppingDistance() end
---How much room it takes up for other agents, and for entities that steer
---@param value number 0 to 1000 (default 0.5); 0: they do not see it
function NavAgent:SetRadius(value) end
---@return number
function NavAgent:GetRadius() end
---It goes round other agents, and round entities with a Body, that it would run into within so many seconds
---@param value number 0 to 10 (default 1); 0: it walks through them
function NavAgent:SetLookAhead(value) end
---@return number
function NavAgent:GetLookAhead() end
---How high the object's origin is above the ground; a CharacterController knows itself
---@param value number -1000 to 1000 (default 0)
function NavAgent:SetHeightOffset(value) end
---@return number
function NavAgent:GetHeightOffset() end

---@alias CrowdFacingName "Camera"|"Upright"|"Ground"
---@alias CrowdBlendName "Cutout"|"Alpha"|"Additive"

---Many simple things made and drawn by one component, as entities (docs/entities.html#crowd). They end with the component.
---After the spawn they are the entity systems' affair: moving this object does not move them.
---@class Crowd : Component
Crowd = {}
---Makes entities around `position`, or around this object without one: fewer than `count` when GetMaxCount is reached. They
---start in the box of GetArea with GetVelocity plus or minus GetVelocitySpread, both turned with the object.
---@param count integer
---@param position Vector3|nil in the world
---@return integer made how many
function Crowd:Spawn(count, position) end
---Destroys its entities
function Crowd:Clear() end
---How many of its entities there are
---@return integer
function Crowd:GetCount() end
---What entities spawned from now on start with. Not saved with the scene: SetComponents and the inspector are. Position,
---Velocity and Lifetime come from the crowd's own settings.
---@param typeName string an entity component: "Scale", "Tint", "Rotation", or a plugin's, as "myplugin.Heat"
---@param fields table|nil the values that differ from the defaults, by field name
function Crowd:SetComponent(typeName, fields) end
---@param count integer made when the component starts (default 100)
function Crowd:SetStartCount(count) end
---@return integer
function Crowd:GetStartCount() end
---@param count integer the most it has at once (default 10000, never over 1000000)
function Crowd:SetMaxCount(count) end
---@return integer
function Crowd:GetMaxCount() end
---@param halfExtents Vector3 half the size of the box they start in
function Crowd:SetArea(halfExtents) end
---@return Vector3
function Crowd:GetArea() end
---@param velocity Vector3 units a second
function Crowd:SetVelocity(velocity) end
---@return Vector3
function Crowd:GetVelocity() end
---@param spread Vector3 at random, up to this much more or less
function Crowd:SetVelocitySpread(spread) end
---@return Vector3
function Crowd:GetVelocitySpread() end
---@param seconds number how long one spawned from now on lives; 0 (the default) for ever
function Crowd:SetLifetime(seconds) end
---@return number
function Crowd:GetLifetime() end
---@param names string more entity components for those spawned from now on, with commas between them
function Crowd:SetComponents(names) end
---@return string
function Crowd:GetComponents() end
---@param seed integer for the random places and velocities
function Crowd:SetSeed(seed) end
---@return integer
function Crowd:GetSeed() end
---Draws each entity as a mesh instead of a sprite, all in one draw call a submesh, with its Position, Rotation, Scale and
---Tint. The sprite's texture, size, facing and blend mode do nothing then. Raises an error (keeping the current mesh) if it
---doesn't load; nil goes back to sprites.
---@param nameOrPath string|ProceduralMesh|nil "Cube", "Sphere", "Quad", or e.g. "res://models/fish.glb#mesh/Body"
function Crowd:SetMesh(nameOrPath) end
---@return string|nil the mesh's name or path ("" for one made at runtime); nil for sprites
function Crowd:GetMesh() end
---The material of the mesh's submesh `index` (1-based): a .mat file or a model's material; nil draws it lit white. Raises an
---error (keeping the slot) if it doesn't load.
---@param index integer
---@param path string|nil
function Crowd:SetMaterial(index, path) end
---@param index integer
---@return string|nil the path; nil for an empty slot
function Crowd:GetMaterial(index) end
---With a mesh: turns each entity that has no Rotation about the up axis, so that its front (+Z) goes the way it moves
---@param face boolean (default false)
function Crowd:SetFaceVelocity(face) end
---@return boolean
function Crowd:GetFaceVelocity() end
---@param path string|nil an image file such as "res://sprites/bird.png"; nil for the colour alone
function Crowd:SetTexture(path) end
---@param color Color
function Crowd:SetColor(color) end
---@return Color
function Crowd:GetColor() end
---@param size Vector2 width and height in world units (default 1, 1)
function Crowd:SetSize(size) end
---@return Vector2
function Crowd:GetSize() end
---@param facing CrowdFacingName "Camera" (the default), "Upright" (turned about the up axis) or "Ground" (flat)
function Crowd:SetFacing(facing) end
---@return CrowdFacingName
function Crowd:GetFacing() end
---@param mode CrowdBlendName "Cutout" (the default: a pixel is drawn or not), "Alpha" (not sorted) or "Additive"
function Crowd:SetBlendMode(mode) end
---@return CrowdBlendName
function Crowd:GetBlendMode() end
---For Alpha and Additive: lower draws first
---@param order integer
function Crowd:SetSortingOrder(order) end
---@return integer
function Crowd:GetSortingOrder() end

---A trail behind its object (docs/meshes.html#trails). Points age by the scaled delta time and are dropped after `time`
---seconds; width and colour go from start (the head) to end (a point `time` old).
---@class TrailRenderer : Component
TrailRenderer = {}
---Forgets every point: call it after a teleport
function TrailRenderer:Clear() end
---@return integer
function TrailRenderer:GetPointCount() end
---@param seconds number how long a point lives (default 1)
function TrailRenderer:SetTime(seconds) end
---@return number
function TrailRenderer:GetTime() end
---@param distance number how far the object moves before a new point (default 0.1)
function TrailRenderer:SetMinVertexDistance(distance) end
---@return number
function TrailRenderer:GetMinVertexDistance() end
---@param emitting boolean false: no new points; the old ones still age away
function TrailRenderer:SetEmitting(emitting) end
---@return boolean
function TrailRenderer:IsEmitting() end
---@param width number
function TrailRenderer:SetWidth(width) end
---@param width number
function TrailRenderer:SetStartWidth(width) end
---@return number
function TrailRenderer:GetStartWidth() end
---@param width number
function TrailRenderer:SetEndWidth(width) end
---@return number
function TrailRenderer:GetEndWidth() end
---@param color Color
function TrailRenderer:SetColor(color) end
---@param color Color
function TrailRenderer:SetStartColor(color) end
---@return Color
function TrailRenderer:GetStartColor() end
---@param color Color
function TrailRenderer:SetEndColor(color) end
---@return Color
function TrailRenderer:GetEndColor() end
---@param join LineJoinName
function TrailRenderer:SetJoin(join) end
---@return LineJoinName
function TrailRenderer:GetJoin() end
---@param limit number
function TrailRenderer:SetMiterLimit(limit) end
---@return number
function TrailRenderer:GetMiterLimit() end
---@param mode Blend2DName
function TrailRenderer:SetBlendMode(mode) end
---@return Blend2DName
function TrailRenderer:GetBlendMode() end
---@param order integer
function TrailRenderer:SetSortingOrder(order) end
---@return integer
function TrailRenderer:GetSortingOrder() end

---How a tween gets from its beginning to its end. In starts slowly, Out ends slowly, InOut does both. Back and Elastic go past
---the end on the way.
---@alias EaseName "Linear"|"InSine"|"OutSine"|"InOutSine"|"InQuad"|"OutQuad"|"InOutQuad"|"InCubic"|"OutCubic"|"InOutCubic"|"InQuart"|"OutQuart"|"InOutQuart"|"InQuint"|"OutQuint"|"InOutQuint"|"InExpo"|"OutExpo"|"InOutExpo"|"InCirc"|"OutCirc"|"InOutCirc"|"InBack"|"OutBack"|"InOutBack"|"InElastic"|"OutElastic"|"InOutElastic"|"InBounce"|"OutBounce"|"InOutBounce"

---@class TweenOptions
---@field ease EaseName|nil the curve (default "Linear")
---@field delay number|nil seconds before it starts to move (default 0)
---@field loops integer|nil how many times it plays (default 1); -1: until it is stopped
---@field yoyo boolean|nil every second play goes backwards
---@field from any where it begins, set at once (default: where the object is when the delay is over). Not for Tween.Value
---@field onComplete function|nil called once at the end; not when it is stopped or its object goes

---A value that changes over time (docs/tweens.html). It counts scaled time from the frame after the one it was started in,
---stands still while its object is inactive, and ends quietly when its object is destroyed or leaves the scene.
---@class Tween
Tween = {}
---@param gameObject GameObject
---@param to Vector3
---@param duration number seconds; 0 is there in the next frame
---@param options TweenOptions|nil
---@return Tween
function Tween.Position(gameObject, to, duration, options) end
---@param gameObject GameObject
---@param to Vector3
---@param duration number
---@param options TweenOptions|nil
---@return Tween
function Tween.LocalPosition(gameObject, to, duration, options) end
---The shorter way round
---@param gameObject GameObject
---@param to Quaternion
---@param duration number
---@param options TweenOptions|nil
---@return Tween
function Tween.Rotation(gameObject, to, duration, options) end
---@param gameObject GameObject
---@param to Quaternion
---@param duration number
---@param options TweenOptions|nil
---@return Tween
function Tween.LocalRotation(gameObject, to, duration, options) end
---@param gameObject GameObject
---@param to Vector3
---@param duration number
---@param options TweenOptions|nil
---@return Tween
function Tween.Scale(gameObject, to, duration, options) end
---@param gameObject GameObject
---@param to Vector3
---@param duration number
---@param options TweenOptions|nil
---@return Tween
function Tween.LocalScale(gameObject, to, duration, options) end
---The colour of a Sprite2D, Image, UIText, TextRenderer, MeshRenderer2D, CubeRenderer, SphereRenderer or QuadRenderer
---@param component Component
---@param to Color
---@param duration number
---@param options TweenOptions|nil
---@return Tween
function Tween.Color(component, to, duration, options) end
---The alpha of the same components; the rest of the colour stays free to change
---@param component Component
---@param to number
---@param duration number
---@param options TweenOptions|nil
---@return Tween
function Tween.Alpha(component, to, duration, options) end
---Any value: setter is called with it once a frame. from and to are both numbers, or both a Vector2, Vector3, Color or
---Quaternion. An error in setter is logged and ends the tween.
---@generic T
---@param gameObject GameObject the object it lives and dies with
---@param from T
---@param to T
---@param duration number
---@param setter fun(value: T)
---@param options TweenOptions|nil
---@return Tween
function Tween.Value(gameObject, from, to, duration, setter, options) end
---Stops every tween of an object, not those of its children
---@param gameObject GameObject
function Tween.StopAll(gameObject) end
---The curve alone: the eased progress for a progress from 0 to 1
---@param ease EaseName
---@param t number
---@return number
function Tween.Ease(ease, t) end
---Ends it where it is; onComplete is not called. Does nothing when it is over.
function Tween:Stop() end
---@return boolean true until it has completed, failed or been stopped
function Tween:IsRunning() end

---Plays the frames of a sprite sheet on the Sprite2D, or the UI Image, of its object (docs/tweens.html#sprites). Frames are
---numbered from 0, from left to right and then from top to bottom.
---@class SpriteAnimation : Component
SpriteAnimation = {}
---Plays from the first frame: a clip, or without a name the component's own frames (SetFrames). What plays already goes on.
---Raises an error for a clip that does not exist.
---@param clip string|nil
function SpriteAnimation:Play(clip) end
---Stays at the frame it is at; the next Play begins at the first one
function SpriteAnimation:Stop() end
---@return boolean false once one that does not loop is at its end
function SpriteAnimation:IsPlaying() end
---@return integer the frame it shows, counted in the whole sheet
function SpriteAnimation:GetFrame() end
---Goes to a frame of what it plays, or played last; one outside is cut to the nearest
---@param frame integer counted in the whole sheet
function SpriteAnimation:SetFrame(frame) end
---@return string|nil the clip it plays, or played last; nil for the component's own frames
function SpriteAnimation:GetClip() end
---Adds a clip, or replaces the one of that name. Not saved with the scene.
---@param name string
---@param firstFrame integer
---@param frameCount integer 0: to the end of the sheet
---@param framesPerSecond number|nil default: the component's
---@param loop boolean|nil default: the component's
function SpriteAnimation:AddClip(name, firstFrame, frameCount, framesPerSecond, loop) end
---@param columns integer how many frames stand side by side (1 to 1024)
---@param rows integer
function SpriteAnimation:SetSheet(columns, rows) end
---@return integer columns, integer rows
function SpriteAnimation:GetSheet() end
---What Play() without a name plays
---@param firstFrame integer
---@param frameCount integer 0: to the end of the sheet
function SpriteAnimation:SetFrames(firstFrame, frameCount) end
---@return integer firstFrame, integer frameCount
function SpriteAnimation:GetFrames() end
---@param framesPerSecond number default 12; 0 stands still
function SpriteAnimation:SetFramesPerSecond(framesPerSecond) end
---@return number
function SpriteAnimation:GetFramesPerSecond() end
---@param loop boolean false: it stops at the last frame
function SpriteAnimation:SetLoop(loop) end
---@return boolean
function SpriteAnimation:GetLoop() end
---@param play boolean whether it plays its own frames as soon as its object is in the scene (default true)
function SpriteAnimation:SetPlayOnStart(play) end
---@return boolean
function SpriteAnimation:GetPlayOnStart() end

---Draws a mesh as Sprite2D draws its shapes: unlit, both faces, blended, in the vertex colours times its colour, by sorting order
---(docs/meshes.html#mesh-renderer-2d)
---@class MeshRenderer2D : Component
MeshRenderer2D = {}
---@param mesh ProceduralMesh|string|nil a ProceduralMesh, a built-in name ("Quad"), a mesh asset's path, or nil
function MeshRenderer2D:SetMesh(mesh) end
---@return ProceduralMesh|nil
function MeshRenderer2D:GetMesh() end
---@param color Color
function MeshRenderer2D:SetColor(color) end
---@return Color
function MeshRenderer2D:GetColor() end
---@param path string|nil an image file; nil for the vertex colours alone. One that doesn't load is an error
function MeshRenderer2D:SetTexture(path) end
---@return string|nil
function MeshRenderer2D:GetTexture() end
---@param mode Blend2DName
function MeshRenderer2D:SetBlendMode(mode) end
---@return Blend2DName
function MeshRenderer2D:GetBlendMode() end
---@param order integer
function MeshRenderer2D:SetSortingOrder(order) end
---@return integer
function MeshRenderer2D:GetSortingOrder() end

---A mesh description for Mesh.Create and ProceduralMesh:SetData. Without indices the vertices are a simple polygon's outline
---(x, y), triangulated.
---@class MeshDescription
---@field vertices (Vector2|Vector3)[] 1 to Mesh.MaxVertices
---@field indices integer[]|nil 1-based, three per triangle, at most Mesh.MaxIndices
---@field colors Color[]|nil one per vertex
---@field uvs Vector2[]|nil one per vertex

---A mesh made at runtime (docs/meshes.html#script-meshes)
---@class ProceduralMesh
ProceduralMesh = {}
---Replaces the geometry (the same rules as Mesh.Create); a bad description is an error and keeps the old geometry
---@param desc MeshDescription
function ProceduralMesh:SetData(desc) end
---@return integer
function ProceduralMesh:GetVertexCount() end
---@return integer
function ProceduralMesh:GetIndexCount() end
---@return BoundingBox
function ProceduralMesh:GetBounds() end

---@class MeshStatic
---@field MaxVertices integer 65536
---@field MaxIndices integer 196608
Mesh = {}
---A new mesh; any problem (an index outside the vertices, counts that don't match, over a limit) is an error
---@param desc MeshDescription
---@return ProceduralMesh
function Mesh.Create(desc) end
---Triangles covering a simple polygon (concave allowed, 3 to 1024 points): 1-based indices, three per triangle
---@param points Vector2[]
---@return integer[]
function Mesh.Triangulate(points) end

---@class PhysicsMaterial
---@field staticFriction number Friction when not moving (0-1)
---@field dynamicFriction number Friction when sliding (0-1)
---@field restitution number Bounciness (0-1)
PhysicsMaterial = {}

---Create a new physics material
---@return PhysicsMaterial
function PhysicsMaterial.new() end

---Get the default material
---@return PhysicsMaterial
function PhysicsMaterial.Default() end

---Get an ice material
---@return PhysicsMaterial
function PhysicsMaterial.Ice() end

---Get a rubber material
---@return PhysicsMaterial
function PhysicsMaterial.Rubber() end

---Get a bouncy material
---@return PhysicsMaterial
function PhysicsMaterial.Bouncy() end

---Get a metal material
---@return PhysicsMaterial
function PhysicsMaterial.Metal() end

---A component of a native plugin, from GameObject:GetComponent("<plugin>.<component>") (docs/scripting-lua.html#native-fields).
---Its fields read and write as members (spinner.angle, spinner.speed = 90), by their kinds: boolean, integer, number,
---string, Vector2, Vector3, Vector4, Quaternion, Color, and an enum as its option's name. A write is checked and clamped
---as the editor's is; an unknown field, a value of another kind or one the field cannot take is an error.
---@class PluginComponent : Component
PluginComponent = {}

---The type's name, "<plugin>.<component>"
---@return string
function PluginComponent:GetTypeName() end

---The names of the type's fields, in their declared order
---@return string[]
function PluginComponent:GetFieldNames() end

---The field's value (reaches a field whose name a method has)
---@param name string
---@return any
function PluginComponent:GetField(name) end

---Sets the field as the editor does (reaches a field whose name a method has)
---@param name string
---@param value any
function PluginComponent:SetField(name, value) end

---@class Rigidbody : Component
Rigidbody = {}

---Set the body type
---@param bodyType BodyType
function Rigidbody:SetBodyType(bodyType) end

---Get the body type
---@return BodyType
function Rigidbody:GetBodyType() end

---Set the mass
---@param mass number
function Rigidbody:SetMass(mass) end

---Get the mass
---@return number
function Rigidbody:GetMass() end

---Set whether gravity is enabled
---@param enabled boolean
function Rigidbody:SetGravityEnabled(enabled) end

---Check if gravity is enabled
---@return boolean
function Rigidbody:IsGravityEnabled() end

---Add a force
---@param force Vector3
function Rigidbody:AddForce(force) end

---Add an impulse
---@param impulse Vector3
function Rigidbody:AddImpulse(impulse) end

---Set the velocity
---@param velocity Vector3
function Rigidbody:SetVelocity(velocity) end

---Set the angular velocity
---@param velocity Vector3
function Rigidbody:SetAngularVelocity(velocity) end

---Get the velocity
---@return Vector3
function Rigidbody:GetVelocity() end

---Get the angular velocity
---@return Vector3
function Rigidbody:GetAngularVelocity() end

---@class BoxCollider : Component
BoxCollider = {}

---Set the size
---@param size Vector3
function BoxCollider:SetSize(size) end

---Get the size
---@return Vector3
function BoxCollider:GetSize() end

---Set the half extents
---@param halfExtents Vector3
function BoxCollider:SetHalfExtents(halfExtents) end

---Get the half extents
---@return Vector3
function BoxCollider:GetHalfExtents() end

---Set whether this is a trigger
---@param isTrigger boolean
function BoxCollider:SetIsTrigger(isTrigger) end

---Check if this is a trigger
---@return boolean
function BoxCollider:IsTrigger() end

---Set the physics material
---@param material PhysicsMaterial
function BoxCollider:SetMaterial(material) end

---Get the physics material
---@return PhysicsMaterial
function BoxCollider:GetMaterial() end

---Set the offset
---@param offset Vector3
function BoxCollider:SetOffset(offset) end

---Get the offset
---@return Vector3
function BoxCollider:GetOffset() end

---@class SphereCollider : Component
SphereCollider = {}

---Set the radius
---@param radius number
function SphereCollider:SetRadius(radius) end

---Get the radius
---@return number
function SphereCollider:GetRadius() end

---Set whether this is a trigger
---@param isTrigger boolean
function SphereCollider:SetIsTrigger(isTrigger) end

---Check if this is a trigger
---@return boolean
function SphereCollider:IsTrigger() end

---Set the physics material
---@param material PhysicsMaterial
function SphereCollider:SetMaterial(material) end

---Get the physics material
---@return PhysicsMaterial
function SphereCollider:GetMaterial() end

---Set the offset
---@param offset Vector3
function SphereCollider:SetOffset(offset) end

---Get the offset
---@return Vector3
function SphereCollider:GetOffset() end

---@class CapsuleCollider : Component
CapsuleCollider = {}

---Set the radius
---@param radius number
function CapsuleCollider:SetRadius(radius) end

---Get the radius
---@return number
function CapsuleCollider:GetRadius() end

---Set the height
---@param height number
function CapsuleCollider:SetHeight(height) end

---Get the height
---@return number
function CapsuleCollider:GetHeight() end

---Set whether this is a trigger
---@param isTrigger boolean
function CapsuleCollider:SetIsTrigger(isTrigger) end

---Check if this is a trigger
---@return boolean
function CapsuleCollider:IsTrigger() end

---Set the physics material
---@param material PhysicsMaterial
function CapsuleCollider:SetMaterial(material) end

---Get the physics material
---@return PhysicsMaterial
function CapsuleCollider:GetMaterial() end

---Set the offset
---@param offset Vector3
function CapsuleCollider:SetOffset(offset) end

---Get the offset
---@return Vector3
function CapsuleCollider:GetOffset() end

---@enum JointType
JointType = {
    Fixed = 0,
    Hinge = 1,
    Ball = 2,
    Slider = 3,
    Distance = 4,
}

---Constrains this object's body to another object's body, or to the world. Needs a physics backend with joints (Jolt);
---on another one the component warns once and does nothing. The joint is made from the bodies' poses when both exist
---(that pose is its zero), and again when a body is replaced. A value of the wrong type or a non-finite number raises an error.
---@class Joint : Component
Joint = {}

---@param jointType JointType
function Joint:SetJointType(jointType) end

---@return JointType
function Joint:GetJointType() end

---The object whose body this one is joined to; nil joins it to the world
---@param body GameObject|nil
function Joint:SetConnectedBody(body) end

---@return GameObject|nil
function Joint:GetConnectedBody() end

---The joint's point on this body, in its local space
---@param anchor Vector3
function Joint:SetAnchor(anchor) end

---@return Vector3
function Joint:GetAnchor() end

---The same point on the connected body (local space); the world position when there is none
---@param anchor Vector3
function Joint:SetConnectedAnchor(anchor) end

---@return Vector3
function Joint:GetConnectedAnchor() end

---Hinge axis or slider direction, in this body's local space
---@param axis Vector3
function Joint:SetAxis(axis) end

---@return Vector3
function Joint:GetAxis() end

---Whether the two joined bodies still collide with each other (default false)
---@param collide boolean
function Joint:SetCollideConnected(collide) end

---@return boolean
function Joint:GetCollideConnected() end

---Limits a hinge's angle (degrees) or a slider's or distance joint's length (metres). A hinge's and a slider's range
---holds 0, the pose the joint was made at.
---@param enabled boolean
---@param min number
---@param max number
function Joint:SetLimits(enabled, min, max) end

---@return boolean
function Joint:GetUseLimits() end

---@return number
function Joint:GetLimitMin() end

---@return number
function Joint:GetLimitMax() end

---True while the backend holds the joint (false while a body is missing or the backend has no joints)
---@return boolean
function Joint:IsCreated() end

---An engine-owned character controller (docs/physics.html, "Character controller"): an upright capsule moved once per
---fixed tick over the physics backend's capsule casts, so it behaves the same on PhysX and Jolt. It has no body of its
---own (other bodies do not see it) and moves the object. Leave the layer of the object's own colliders out of its
---layer mask. The input is held until the next SetInput, except the jump, which is one press. Settings are read at
---every step; a value that is not a finite number in the setting's range raises an error.
---@class CharacterController : Component
CharacterController = {}

---The input of the next ticks
---@param move Vector3 the wanted horizontal velocity in world units per second (y is ignored)
---@param jump boolean|nil jump on the next tick (only a grounded character jumps); nil is false
function CharacterController:SetInput(move, jump) end

---@return {move: Vector3, jump: boolean}
function CharacterController:GetInput() end

---A copy of the state (what a prediction saves)
---@return {position: Vector3, velocity: Vector3, grounded: boolean, groundNormal: Vector3}
function CharacterController:GetState() end

---Restores a saved state (what a server correction does) and moves the object to its position
---@param state {position: Vector3, velocity: Vector3|nil, grounded: boolean|nil, groundNormal: Vector3|nil} position is required; velocity defaults to rest, grounded to false, groundNormal to up
function CharacterController:SetState(state) end

---The state at `position`, at rest and not grounded (the next step finds the ground)
---@param position Vector3
function CharacterController:Teleport(position) end

---One step now with the held input (what the fixed tick does)
---@param dt number seconds, above 0
---@return boolean ran false when there is no physics backend or the settings are not valid
function CharacterController:Step(dt) end

---@return boolean
function CharacterController:IsGrounded() end

---@return Vector3 the centre of the capsule
function CharacterController:GetPosition() end

---@return Vector3 x and z: the horizontal velocity the last step achieved; y: the vertical velocity
function CharacterController:GetVelocity() end

---@param radius number 0.01 to 100 (default 0.5)
function CharacterController:SetRadius(radius) end

---@return number
function CharacterController:GetRadius() end

---@param height number the whole height, caps included, 0.02 to 1000 (default 2); a height under twice the radius is a sphere
function CharacterController:SetHeight(height) end

---@return number
function CharacterController:GetHeight() end

---@param stepOffset number the tallest step it walks up, 0 to 100 (default 0.3)
function CharacterController:SetStepOffset(stepOffset) end

---@return number
function CharacterController:GetStepOffset() end

---@param degrees number the steepest ground it stands on or walks up, 0 to 89 (default 45)
function CharacterController:SetSlopeLimit(degrees) end

---@return number
function CharacterController:GetSlopeLimit() end

---@param skinWidth number the gap kept to what it touches, 0.0001 to 1 (default 0.02); at most half the radius is used
function CharacterController:SetSkinWidth(skinWidth) end

---@return number
function CharacterController:GetSkinWidth() end

---@param speed number the upward speed of a jump, 0 to 1000 (default 5)
function CharacterController:SetJumpSpeed(speed) end

---@return number
function CharacterController:GetJumpSpeed() end

---@param scale number multiplies the physics gravity's y, -100 to 100 (default 1)
function CharacterController:SetGravityScale(scale) end

---@return number
function CharacterController:GetGravityScale() end

---@param speed number the fastest it falls, 0.01 to 100000 (default 50)
function CharacterController:SetMaxFallSpeed(speed) end

---@return number
function CharacterController:GetMaxFallSpeed() end

---@param layerMask integer the layers it collides with, cut to 32 bits so -1 means every layer (default: every layer but Ignore Raycast)
function CharacterController:SetLayerMask(layerMask) end

---@return integer
function CharacterController:GetLayerMask() end

-- ===== AUDIO =====

---@class AudioSource : Component
AudioSource = {}

---Play the audio clip from the beginning (restarts it if it's already playing or paused)
function AudioSource:Play() end

---Pause the audio clip
function AudioSource:Pause() end

---Resume a paused clip from where it was paused
function AudioSource:UnPause() end

---Stop the audio clip
function AudioSource:Stop() end

---Check if currently playing
---@return boolean
function AudioSource:IsPlaying() end

---Check if currently paused
---@return boolean
function AudioSource:IsPaused() end

---Set the volume
---@param volume number Volume (0-1)
function AudioSource:SetVolume(volume) end

---Get the volume
---@return number
function AudioSource:GetVolume() end

---Set the pitch: a playback-rate multiplier (2 is an octave up, 0.5 an octave down), clamped to 1/8..8. The pitch
---applied is this times the mixer group's pitch, clamped to 1/8..8 again.
---@param pitch number Pitch multiplier, 0.125..8
function AudioSource:SetPitch(pitch) end

---Get the pitch
---@return number
function AudioSource:GetPitch() end

---Set whether to loop
---@param loop boolean
function AudioSource:SetLoop(loop) end

---Check if looping
---@return boolean
function AudioSource:GetLoop() end

---Set whether spatial audio is enabled
---@param spatial boolean
function AudioSource:SetSpatial(spatial) end

---Check if spatial audio is enabled
---@return boolean
function AudioSource:GetSpatial() end

---Set the mixer group
---@param group string
function AudioSource:SetMixerGroup(group) end

---Get the mixer group
---@return string
function AudioSource:GetMixerGroup() end

---Set the minimum distance for 3D audio
---@param distance number
function AudioSource:SetMinDistance(distance) end

---Set the maximum distance for 3D audio
---@param distance number
function AudioSource:SetMaxDistance(distance) end

---Set the rolloff factor for 3D audio
---@param factor number
function AudioSource:SetRolloffFactor(factor) end

---Set the clip: a path, loaded through the resource cache (a clip that does not load is a Lua error), or an AudioClip
---from Audio.CreateTone / Audio.CreateClip
---@param clip string|AudioClip e.g. "res://audio/music.ogg"
function AudioSource:SetClip(clip) end

---Play, started on the exact output sample of a DSP time (Audio.GetDspTime) instead of now. A time already reached plays
---at once. Sources scheduled for the same time start on the same sample and stay aligned (music stems). On the web the
---start is frame-accurate only (Audio.IsSampleAccurate() is false). Play, Stop or Pause before then cancels it.
---@param dspTime number seconds on the DSP clock
function AudioSource:PlayScheduled(dspTime) end

---Playback position in seconds into the clip (within the current loop for a looping clip; 0 without a source)
---@return number
function AudioSource:GetTime() end

---Move a playing or paused source to this position, clamped to the clip's length
---@param seconds number
function AudioSource:SetTime(seconds) end

---@return boolean
function AudioSource:HasClip() end

---@param playOnAwake boolean
function AudioSource:SetPlayOnAwake(playOnAwake) end

---@return boolean
function AudioSource:GetPlayOnAwake() end

---@class AudioListener : Component
AudioListener = {}

---@class Audio
Audio = {}

---Set the master volume
---@param volume number Volume (0-1)
function Audio.SetMasterVolume(volume) end

---Get the master volume
---@return number
function Audio.GetMasterVolume() end

---Set the listener position
---@param x number
---@param y number
---@param z number
function Audio.SetListenerPosition(x, y, z) end

---Set the listener orientation
---@param fx number Forward X
---@param fy number Forward Y
---@param fz number Forward Z
---@param ux number Up X
---@param uy number Up Y
---@param uz number Up Z
function Audio.SetListenerOrientation(fx, fy, fz, ux, uy, uz) end

---Fire-and-forget playback. Returns a handle id, 0 when the sound was dropped. A clip that does not load is a Lua error.
---@param clip string|AudioClip a path (e.g. "res://audio/shoot.ogg") or an AudioClip from CreateTone / CreateClip
---@param volume number|nil default 1
---@param pitch number|nil default 1 (0.125..8)
---@param group string|nil mixer group, default "SFX"
---@return integer
function Audio.PlayOneShot(clip, volume, pitch, group) end

---PlayOneShot, started on the exact output sample of dspTime (the clock of Audio.GetDspTime). A time already reached plays
---at once. Note the order: group before pitch.
---@param clip string|AudioClip
---@param dspTime number seconds on the DSP clock
---@param volume number|nil default 1
---@param group string|nil mixer group, default "SFX"
---@param pitch number|nil default 1
---@return integer handle id, 0 when the sound was dropped
function Audio.PlayOneShotAt(clip, dspTime, volume, group, pitch) end

---Playback position of a one-shot in seconds into its clip (0 for an unknown id)
---@param id integer
---@return number
function Audio.GetOneShotTime(id) end

---The DSP clock: samples the mixer has produced divided by the output rate, in seconds. Monotonic; moves in the mixer's
---update steps; 0 without an audio output. Schedule on this clock, not on Time.time.
---@return number
function Audio.GetDspTime() end

---The output's sample rate in Hz (0 without an audio output)
---@return integer
function Audio.GetSampleRate() end

---Whether scheduled sounds start on their exact sample (native builds); false on the web, where they start in the first
---frame at or after their time
---@return boolean
function Audio.IsSampleAccurate() end

---Lets go of a clip loaded by path, so its decoded samples are freed once nothing plays it (the music of a level that is
---over). The next use loads the file again.
---@param path string
---@return boolean false when it was not loaded
function Audio.ReleaseClip(path) end

---@param id integer a PlayOneShot handle
function Audio.StopOneShot(id) end

---@param id integer a PlayOneShot handle
---@return boolean
function Audio.IsOneShotPlaying(id) end

---Mixer group volume, clamped to 0..1 (groups: Master, Music, SFX, UI, Voice, Ambient). Unknown groups are ignored.
---@param group string
---@param volume number
function Audio.SetGroupVolume(group, volume) end

---@param group string
---@return number 1 for an unknown group
function Audio.GetGroupVolume(group) end

---@param group string
---@param muted boolean
function Audio.SetGroupMuted(group, muted) end

---@param group string
---@return boolean
function Audio.IsGroupMuted(group) end

---@param group string
---@return boolean
function Audio.HasGroup(group) end

---@class AudioGroupSettings
---@field volume number|nil 0..1, default 1
---@field maxVolume number|nil cap on each sound's own volume, 0..1, default 1
---@field pitch number|nil 0.125..8, default 1
---@field muted boolean|nil default false
---@field maxConcurrent integer|nil most sounds playing in the group at once; nil or below 1 is no limit

---Create a mixer group. Groups are flat (no parent). Returns false, and changes nothing, when the group exists.
---@param name string
---@param settings AudioGroupSettings|nil
---@return boolean
function Audio.CreateGroup(name, settings) end

---@param group string
---@param max integer|nil nil or 0 removes the limit
function Audio.SetGroupMaxConcurrent(group, max) end

---@param group string
---@return integer|nil nil for no limit or an unknown group
function Audio.GetGroupMaxConcurrent(group) end

---@param group string
---@param pitch number 0.125..8
function Audio.SetGroupPitch(group, pitch) end

---@param group string
---@return number 1 for an unknown group
function Audio.GetGroupPitch(group) end

---@param group string
---@param maxVolume number 0..1, caps each sound's own volume
function Audio.SetGroupMaxVolume(group, maxVolume) end

---@alias AudioWaveform "sine"|"square"|"saw"|"triangle"|"noise"

---@class ToneOptions
---@field waveform AudioWaveform|nil default "sine"
---@field frequency number|nil Hz, more than 0 and at most sampleRate / 2; default 440
---@field duration number|nil seconds, more than 0 and at most 30; default 0.25
---@field volume number|nil peak, 0..1; default 0.5
---@field attack number|nil seconds; default 0.005
---@field decay number|nil seconds; default 0.05
---@field sustain number|nil level 0..1; default 0.7
---@field release number|nil seconds, the end of the note; default 0.05
---@field sampleRate integer|nil 8000..192000; default 48000
---@field seed integer|nil the noise seed; default 1

---A clip of one synthesised note, exactly round(duration * sampleRate) frames, with a linear ADSR envelope.
---Invalid options are a Lua error; nil when there is no audio output to hold the clip.
---@param options ToneOptions|nil
---@return AudioClip|nil
function Audio.CreateTone(options) end

---A clip from PCM samples (-1..1, clamped; stereo interleaved left, right), at most 30 seconds. Invalid input is a Lua
---error; nil when there is no audio output to hold the clip.
---@param samples number[]
---@param sampleRate integer|nil 8000..192000, default 48000
---@param channels integer|nil 1 or 2, default 1
---@return AudioClip|nil
function Audio.CreateClip(samples, sampleRate, channels) end

---A clip made in Lua (Audio.CreateTone, Audio.CreateClip); pass it to PlayOneShot, PlayOneShotAt or AudioSource:SetClip
---@class AudioClip
AudioClip = {}

---@return number seconds
function AudioClip:GetDuration() end

---@return integer
function AudioClip:GetFrameCount() end

---@return integer
function AudioClip:GetSampleRate() end

---@return integer
function AudioClip:GetChannels() end

---@return boolean
function AudioClip:IsLoaded() end

-- ===== SAVE DATA AND JSON =====

---Small text files in the project's user://saves folder. Names are plain file names (letters, digits, _ - .,
---at most 64 characters, not starting with '.'); anything else is a Lua error. Files are at most 1 MiB.
---@class SaveData
SaveData = {}

---Write the whole file (atomically: a temporary file is renamed over the old one)
---@param name string
---@param text string
---@return boolean ok
---@return string|nil message
function SaveData.Write(name, text) end

---@param name string
---@return string|nil text nil when the file does not exist
function SaveData.Read(name) end

---@param name string
---@return boolean
function SaveData.Exists(name) end

---@param name string
---@return boolean existed
function SaveData.Delete(name) end

---When the file was last written, as Unix time (UTC seconds, the clock of Time.unixTime)
---@param name string
---@return number|nil seconds nil when the file does not exist
function SaveData.GetModifiedTime(name) end

-- ===== PLAYER CONFIG =====

---This player's start-up settings: player.json in the project's user:// folder, or the file the desktop player's
-----config names (docs/build-targets.html#player-config). The player reads it before the window opens.
---@class PlayerConfig
PlayerConfig = {}

---@class PlayerSettings
---@field renderer "auto"|"opengl"|"vulkan"|"software"|nil
---@field windowMode "windowed"|"fullscreen"|"borderless"|nil
---@field vsync boolean|nil
---@field maxFrameRate integer|nil 0: none

---The saved settings; a key the file does not set is nil
---@return PlayerSettings
function PlayerConfig.Get() end

---Save the renderer to start with next time (nil: back to the project's setting). It applies after a restart.
---@param name "auto"|"opengl"|"vulkan"|"software"|nil
---@return boolean ok
---@return string|nil message
function PlayerConfig.SetRenderer(name) end

---Save the window mode, and apply it now when one is given
---@param name "windowed"|"fullscreen"|"borderless"|nil
---@return boolean ok
---@return string|nil message
function PlayerConfig.SetWindowMode(name) end

---Save vsync, and apply it now when a value is given
---@param enabled boolean|nil
---@return boolean ok
---@return string|nil message
function PlayerConfig.SetVSync(enabled) end

---Save the maximum frame rate (0: none; else 5 to 1000), and apply it now when a value is given
---@param framesPerSecond integer|nil
---@return boolean ok
---@return string|nil message
function PlayerConfig.SetMaxFrameRate(framesPerSecond) end

---The names SetRenderer takes in this build
---@return string[]
function PlayerConfig.GetRendererOptions() end

---The renderer drawing now
---@return "opengl"|"vulkan"|"software"|"webgpu"|"none"
function PlayerConfig.GetActiveRenderer() end

---What chose the renderer. "host": the program running the game decides (the editor's play mode, lua_project)
---@return "commandLine"|"config"|"project"|"default"|"host"
function PlayerConfig.GetRendererSource() end

---True when the renderer asked for did not start and another one is drawing
---@return boolean
function PlayerConfig.DidRendererFallBack() end

---True when a restart would start another renderer than this run asked for (never with --renderer, or on a host)
---@return boolean
function PlayerConfig.IsRestartRequired() end

---The config file's path
---@return string
function PlayerConfig.GetPath() end

---@class Json
Json = {}

---A Lua value as JSON text (a table with keys 1..n is an array; object keys are sorted). Lua integers are written as
---JSON integers and Lua floats as JSON floats (6/2 as 3.0), so a round trip keeps the subtype; NaN and inf become null.
---@param value any
---@param pretty boolean|nil indent with two spaces
---@return string
function Json.Encode(value, pretty) end

---@class JsonDecodeOptions
---@field numbers? "auto"|"float" "auto" (default): integers as Lua integers; "float": every number a Lua float

---JSON text as a Lua value (null is nil), or nil and a message
---@param text string
---@param options JsonDecodeOptions|nil
---@return any value
---@return string|nil message
function Json.Decode(text, options) end

-- ===== NATIVE PLUGINS (docs/scripting-lua.html#native-plugins) =====

---A flat array of numbers in the Lua state's memory, which a native plugin reads and writes without a copy
---@class Buffer
Buffer = {}

---A zero-filled buffer (at most 1 GiB; it counts against the state's memory cap)
---@param type "f32"|"f64"|"i32"|"u8"
---@param count integer
---@return Buffer
function Buffer.New(type, count) end

---@param index integer 1 to #buffer
---@return number
function Buffer:Get(index) end

---@param index integer 1 to #buffer
---@param value number a whole number in range for "i32" and "u8"
function Buffer:Set(index, value) end

---Every element set to value
---@param value number
function Buffer:Fill(value) end

---The elements from an array of exactly #buffer numbers
---@param values number[]
function Buffer:FromTable(values) end

---@return number[]
function Buffer:ToTable() end

---@return "f32"|"f64"|"i32"|"u8"
function Buffer:Type() end

---The native plugins the process has loaded
---@class Plugins
Plugins = {}

---A new table of the plugin's functions, or nil when it is not loaded. Each takes nil, booleans, numbers and Buffers
---(at most 16) and returns nil, a boolean or a number; a failure is a Lua error
---@param name string
---@return NativePlugin|nil
function Plugins.Get(name) end

---What Plugins.Get gives: the plugin's functions, and its events
---@class NativePlugin
---@field [string] function
NativePlugin = {}

---Calls the function for every event of that name the plugin posts, when a frame starts, with the event's data ("" when
---it has none). Ends with the component whose script asked for it
---@param event string
---@param callback fun(data: string)
---@return integer id for Off
function NativePlugin:On(event, callback) end

---Ends a subscription; false when there is none of that id
---@param id integer
---@return boolean
function NativePlugin:Off(id) end

---@param name string
---@return boolean
function Plugins.IsLoaded(name) end

-- ===== INPUT =====

---@enum ActionPhase
ActionPhase = {
    Waiting = 0,
    Started = 1,
    Performed = 2,
    Cancelled = 3,
}

---@class InputValue
InputValue = {}

---Get the value as a boolean
---@return boolean
function InputValue:GetBool() end

---Get the value as a float
---@return number
function InputValue:GetFloat() end

---Get the value as a Vector2
---@return Vector2
function InputValue:GetVector2() end

---@class InputAction
InputAction = {}

---False once this action is freed: replaced or removed from its map, or its map replaced (e.g. by
---Input.CreateActionMap with the same name). Replaced from inside an input callback, it's freed when that
---frame's input update ends. The other methods then raise an error.
---@return boolean
function InputAction:IsValid() end

---Get the current phase
---@return ActionPhase
function InputAction:GetPhase() end

---Check if the action was started this frame
---@return boolean
function InputAction:WasStarted() end

---Check if the action was performed this frame
---@return boolean
function InputAction:WasPerformed() end

---Check if the action was cancelled this frame: let go in the first frame it was held, or its map disabled
---@return boolean
function InputAction:WasCancelled() end

---Whether it was let go this frame, however long it was held. Not when its map was disabled or switched away.
---@return boolean
function InputAction:WasReleased() end

---Check if the action is currently active
---@return boolean
function InputAction:IsActive() end

---Get the value as a Vector2
---@return Vector2
function InputAction:GetVector2Value() end

---Get the value as a boolean
---@return boolean
function InputAction:GetBoolValue() end

---Get the value as a float
---@return number
function InputAction:GetFloatValue() end

---Check if the action is disabled
---@return boolean
function InputAction:GetDisabled() end

---Set whether the action is disabled
---@param disabled boolean
function InputAction:SetDisabled(disabled) end

---Get the action name
---@return string
function InputAction:GetName() end

---Subscribe to state changes.
---Subscribed from a LuaComponent script, the callback stops firing once that component is destroyed.
---@param callback fun(action: InputAction)
---@return integer subscriptionId Use this to unsubscribe later
function InputAction:Subscribe(callback) end

---Unsubscribe from state changes
---@param id integer Subscription ID returned from Subscribe
function InputAction:Unsubscribe(id) end

---Get the event for manual subscription: the action itself, which has the event's Subscribe/Unsubscribe
---(the event lives on the action and goes when it's freed)
---@return InputAction
function InputAction:OnStateChanged() end

---@class ActionMap
---@field disabled boolean Whether this action map is disabled
---@field name string The name of this action map
ActionMap = {}

---False once this map is freed (replaced, e.g. by Input.CreateActionMap with its name; replaced from inside
---an input callback, it's freed when that frame's input update ends). The other methods then raise an error.
---@return boolean
function ActionMap:IsValid() end

---Get an action by name. map["Jump"] works too, except for actions named like an ActionMap member
---(IsValid, Get, name, disabled), which only Get reaches.
---@param actionName string
---@return InputAction|nil
function ActionMap:Get(actionName) end

---The cursor and mouse buttons, sampled once at the start of each frame. Buttons are 0..7: 0 left, 1 right,
---2 middle (out-of-range buttons read false).
---@class Mouse
Mouse = {}

---The mouse, or nil without a window
---@return Mouse|nil
function Mouse.Get() end

---Cursor position in window coordinates: origin at the top-left, y down (the window's centre while Locked)
---@return Vector2
function Mouse:GetPosition() end

---Movement since the last frame; while Locked, the relative movement (zero in the frame after a mode change)
---@return Vector2
function Mouse:GetPositionDelta() end

---@return Vector2
function Mouse:GetScrollDelta() end

---@param button integer
---@return boolean
function Mouse:GetButton(button) end

---True only in the frame the button went down
---@param button integer
---@return boolean
function Mouse:GetButtonDown(button) end

---True only in the frame the button was released
---@param button integer
---@return boolean
function Mouse:GetButtonUp(button) end

---@alias CursorMode "Normal"|"Hidden"|"Locked"

---Ask for a cursor mode: Normal (visible, free), Hidden (hidden over the window, free) or Locked (hidden and held
---in the window; GetPosition stays at the window's centre and GetPositionDelta is the relative movement, with no
---limit). It stays across scene changes, and the first delta after a change is zero. Locked is released while the
---window is not focused and comes back on refocus. Without a window it changes nothing. Any other name is an error.
---@param mode CursorMode
function Mouse:SetCursorMode(mode) end

---The mode the game asked for (focus does not change it)
---@return CursorMode
function Mouse:GetCursorMode() end

---Whether the cursor is locked right now: Locked was asked for, the window is focused and the system applied it
---@return boolean
function Mouse:IsCursorLocked() end

---Shorthand for the mode: false hides the cursor (Hidden; a Locked cursor stays locked), true shows it (Normal,
---which also releases a lock)
---@param visible boolean
function Mouse:SetCursorVisible(visible) end

---Whether the game asked for a visible cursor (the mode is Normal)
---@return boolean
function Mouse:IsCursorVisible() end

---Raw (unaccelerated) mouse motion while Locked, where the system has it. On by default.
---@param on boolean
function Mouse:SetRawMotion(on) end

---@return boolean
function Mouse:GetRawMotion() end

---@class Input
Input = {}

---Cursor position in window coordinates (top-left origin, y down); (0, 0) without a window
---@return Vector2
function Input.GetMousePosition() end

---Whether a mouse button is held (0 left, 1 right, 2 middle); false without a window
---@param button integer
---@return boolean
function Input.GetMouseButton(button) end

---True only in the frame the button went down
---@param button integer
---@return boolean
function Input.GetMouseButtonDown(button) end

---True only in the frame the button was released
---@param button integer
---@return boolean
function Input.GetMouseButtonUp(button) end

---The number of touches this frame (Input.touchCount); 0 on desktop (GLFW has no touch)
---@return integer
function Input.GetTouchCount() end

---Touch `index` (1-based) this frame: { id, x, y, phase } with phase "Began", "Moved", "Stationary", "Ended" or "Canceled"; nil past the count
---@param index integer
---@return {id: integer, x: number, y: number, phase: string}|nil
function Input.GetTouch(index) end

---Gamepad rumble (Gamepad.SetMotorSpeeds): low- and high-frequency motors 0..1, for `seconds` of real time (nil or 0:
---until StopGamepadRumble), on `gamepad` (a slot, default 0, or "any": the one used last). False when there is no gamepad there
---or it can't rumble
---@param low number
---@param high number
---@param seconds? number
---@param gamepad? integer|"any"
---@return boolean
function Input.SetGamepadRumble(low, high, seconds, gamepad) end

---Stops `gamepad`'s rumble, or every gamepad's without an argument
---@param gamepad? integer|"any"
function Input.StopGamepadRumble(gamepad) end

---The gamepads plugged in now, by slot. `id` is what a binding's gamepadId takes; `mapped` is false for a joystick bindings
---can't read; `type` says whose button labels it wears. Ask again now and then to see one plugged in or out. Under Steam
---Input every controller can look like an Xbox one.
---@return {id: integer, name: string, mapped: boolean, type: "xbox"|"playstation"|"switch"|"unknown"}[]
function Input.GetConnectedGamepads() end

---The slot of the gamepad used last (a button went down, a stick or trigger moved), nil until one is. gamepadId = "any" reads
---this one.
---@return integer|nil
function Input.GetLastUsedGamepad() end

---Whether the pointer was over a UI element (a raycast-target graphic under a canvas) in the last pointer update
---@return boolean
function Input.IsPointerOverUI() end

---Get an action map by name
---@param mapName string
---@return ActionMap|nil
function Input.GetActionMap(mapName) end

---Load an action map by name
---@param mapName string
---@return ActionMap|nil
function Input.LoadActionMap(mapName) end

---A key held this frame, by its action-map name ("A", "Space", "LeftShift", "Enter"). An unknown name is a Lua error.
---@param name string
---@return boolean
function Input.GetKey(name) end

---A key that went down this frame
---@param name string
---@return boolean
function Input.GetKeyDown(name) end

---A key that went up this frame
---@param name string
---@return boolean
function Input.GetKeyUp(name) end

---The characters typed since the previous frame (UTF-8), "" when none
---@return string
function Input.GetTypedText() end

---Create (or replace) an action map. Each action lists bindings; fields and names follow the action map JSON format:
---  { type = "KeyboardButton", key = "Escape" }
---  { type = "Vector2Composite", up = "W", down = "S", left = "A", right = "D" }
---  { type = "GamepadStick", xAxis = "LeftX", yAxis = "LeftY", deadzone = 0.25, invertX = false, invertY = true }
---  { type = "GamepadButton", button = "South" }, { type = "GamepadAxis", axis = "LeftTrigger" }, { type = "MouseButton", button = "Left" }
---  { type = "GamepadAxis", axis = "LeftX", direction = "Negative", pressPoint = 0.5 } (one half of an axis, as a button)
---  { type = "GamepadButtonComposite", up = "DpadUp", down = "DpadDown", left = "DpadLeft", right = "DpadRight" }
---  { type = "Chord", modifier = { type = "GamepadButton", button = "LeftThumb" }, binding = { type = "GamepadButton", button = "RightThumb" } }
---Gamepad bindings take gamepadId: a slot (default 0), or "any" for the gamepad used last.
---@param mapName string
---@param actions table<string, table[]> e.g. { ["Quit"] = { { type = "KeyboardButton", key = "Escape" } } }
---@return ActionMap|nil nil without a window, or if the map is malformed. References to a map it replaces stop working.
function Input.CreateActionMap(mapName, actions) end

-- ===== EVENTS =====

---@class Event
Event = {}

---Subscribe to this event.
---Subscribed from a LuaComponent script, the callback stops firing once that component is destroyed.
---@param callback fun()
---@return integer subscriptionId Use this to unsubscribe later
function Event:Subscribe(callback) end

---Unsubscribe from this event
---@param id integer Subscription ID returned from Subscribe
function Event:Unsubscribe(id) end

---Invoke this event
function Event:Invoke() end

---Get the number of subscribers
---@return integer
function Event:GetSubscriberCount() end

---@class WindowResizeEvent
WindowResizeEvent = {}

---Subscribe to window resize events.
---Subscribed from a LuaComponent script, the callback stops firing once that component is destroyed.
---@param callback fun(width: integer, height: integer)
---@return integer subscriptionId
function WindowResizeEvent:Subscribe(callback) end

---Unsubscribe from window resize events
---@param id integer
function WindowResizeEvent:Unsubscribe(id) end

---@class GameObjectEvent
GameObjectEvent = {}

---Subscribe to GameObject events.
---Subscribed from a LuaComponent script, the callback stops firing once that component is destroyed.
---@param callback fun(gameObject: GameObject)
---@return integer subscriptionId
function GameObjectEvent:Subscribe(callback) end

---Unsubscribe from GameObject events
---@param id integer
function GameObjectEvent:Unsubscribe(id) end

-- ===== TIME =====

---@class Time
---@field deltaTime number Time since last frame (scaled)
---@field time number Time since game start (scaled)
---@field fixedDeltaTime number Fixed timestep for physics (scaled)
---@field unscaledDeltaTime number Time since last frame (unscaled)
---@field unscaledTime number Time since game start (unscaled)
---@field fixedUnscaledDeltaTime number Fixed timestep for physics (unscaled)
---@field unixTime number Wall clock: UTC seconds since 1970 (read-only; differs between machines, never use in network simulation code)
---@field tick integer Fixed ticks begun so far (read-only): 0 before the first, N inside tick N's OnFixedUpdate
---@field timeScale number Time scale multiplier (1.0 = normal, 0.5 = slow motion, 0.0 = paused)
Time = {}

-- ===== NETWORK =====

---One control of the networked input layout (netcode stage B4)
---@class InputControlDeclaration
---@field name string 1 to 32 characters of A-Z, a-z, 0-9 and _, not starting with a digit, unique in the layout
---@field kind "button"|"axis"|"vector2"|"vector3"
---@field bits? integer Bits per component, 1 to 16 (2 to 16 when signed); default 8; a button ignores it
---@field range? number The largest magnitude of a component, above 0 and at most 1000000; default 1
---@field signed? boolean true (default): [-range, range] with an exact zero; false: [0, range]

---@class Network
Network = {}

---Declare the networked input layout: which controls a player input holds and how each is quantised on the wire. Call it
---once, at the top level of a script that loads with the scene; the server and every client must declare the same layout or a
---client is refused at join. A malformed declaration is an error and changes nothing; the last valid one wins.
---@param controls InputControlDeclaration[]
function Network.DeclareInputLayout(controls) end

---On a server: the input of the client that OWNS this object (the owner the server gave it at spawn) for the current fixed tick.
---Returns a table of the layout controls (a button is a boolean, an axis a number, a vector2/vector3 a Vector2/Vector3) and where
---it came from: "frame" (a frame arrived for the tick), "repeated" (the last input again) or "neutral" (no input). Returns nothing
---when there is no server in this process, the object has no NetworkObject, the server owns it, or its owner has no input.
---@param gameObject GameObject
---@return table<string, boolean|number|Vector2|Vector3>? input
---@return ("frame"|"repeated"|"neutral")? source
function Network.GetInput(gameObject) end

---The server's time in seconds (its fixed tick divided by its tick rate). On a client it is the estimate from the clock sync
---(netcode stage B3): it never decreases, and it is nil until the first answer from the server has arrived. On a server it is
---the server's own tick count. nil when this process runs neither.
---@return number? seconds
function Network.GetServerTime() end

---The server's fixed tick: fractional on a client (an estimate, never decreasing), whole on a server. nil under the same
---conditions as Network.GetServerTime.
---@return number? tick
function Network.GetServerTick() end

---The round trip from this client to the server in seconds (the median of its recent clock pings). nil on a process that
---runs no client and before the clock has synced.
---@return number? seconds
function Network.GetRtt() end

---The jitter of the round trip in seconds (the mean absolute deviation of the recent clock pings from their median). nil under
---the same conditions as Network.GetRtt.
---@return number? seconds
function Network.GetJitter() end

---@class PredictionTuning
---@field positionEpsilon number Server and predicted position agree within this many units (default 0.01)
---@field velocityEpsilon number ... and vertical speed within this (default 0.05)
---@field snapDistance number A correction over this many units snaps instead of sliding (default 1)
---@field smoothingMs number A smaller correction fades out over this many milliseconds (default 100; 0 to 5000)
---@field applySmoothing boolean true: the engine shows the smoothed position; false: read the offset yourself

---The client prediction tuning in force, for tuning the feel live. nil on a process that runs no client or whose prediction is off.
---@return PredictionTuning? tuning
function Network.GetPredictionTuning() end

---Changes the fields present in `tuning` (the others keep their value) on the running client; takes effect at the next frame.
---An unknown field, a value that is not a number of 0 or more (applySmoothing: a boolean) is an error and changes nothing.
---Returns false when there is no client with prediction on.
---@param tuning PredictionTuning|table
---@return boolean applied
function Network.SetPredictionTuning(tuning) end

---The tick to stamp the client's input with now so that it reaches the server just in time:
---floor(server tick) + ceil((RTT / 2 + jitter allowance) * tick rate) - the server's input delay (the server applies a frame stamped T on
---tick T + delay, so the delay is slack that lets the stamp be earlier). nil on a process that runs no client and before the clock has synced.
---@return number? tick
function Network.GetSuggestedInputTick() end

---@class TimeDilation
---@field enabled boolean Opt-in; off by default. When on, the engine runs the client's fixed-step clock a little fast or slow to keep input stamps at the suggested tick (Authoritative mode only; the server and lockstep/rollback are never touched)
---@field minScale number Slowest the fixed-step clock may run (0.5 to 1, default 0.9)
---@field maxScale number Fastest (1 to 2, default 1.1)
---@field deadZoneTicks number A lead error within this many ticks is left alone (0 to 10, default 0.5)
---@field gainPerTick number Scale change per tick of error beyond the dead zone (default 0.02)
---@field smoothingMs number Time constant of the low-pass filter on the error (default 250)
---@field maxSlewPerSecond number The scale moves at most this much a second (default 0.25)
---@field resyncTicks number An error over this many ticks holds or skips that many ticks at once instead (default 10)
---@field resyncCooldownMs number After a resync the controller waits this long (default 1000)
---@field scale number (read-only) the fixed-step factor in force now
---@field leadTicks number? (read-only) how many ticks the client's newest input stamp is ahead of the suggested tick; nil until known

---The client's time dilation setting and state. nil on a process that runs no client.
---@return TimeDilation? dilation
function Network.GetTimeDilation() end

---Changes the fields present in `dilation` (the others keep their value) on the running client. Values are clamped. An unknown or
---read-only field, or a value of the wrong type (enabled: a boolean; the rest: a number of 0 or more) is an error and changes nothing.
---Returns false when there is no client.
---@param dilation TimeDilation|table
---@return boolean applied
function Network.SetTimeDilation(dilation) end

-- ===== ASSETS =====

---Files that may come after the start: a web package fetches the folders of build.web.lateAssets once the game runs
---@class Assets
Assets = {}

---Whether a res:// file can be loaded now: false while its late pack has not arrived, or when it does not exist
---@param path string
---@return boolean
function Assets.IsAvailable(path) end

---How many late packs have not arrived yet (0 outside the web player)
---@return integer
function Assets.PendingCount() end

---How many late packs could not be fetched (the loader tried three times): their files will not come in this session
---@return integer
function Assets.FailedCount() end

-- ===== APPLICATION =====

---@class Application
Application = {}

---Quit the application
function Application.Quit() end

---Get the platform name: "Windows", "Android", "iOS", "macOS", "Linux" or "Unknown" (the web)
---@return string
function Application.GetPlatform() end

---The languages the player set on the device, in their order of preference, as BCP 47 tags: {"zh-Hant-TW", "en-US"}. Empty when
---the platform says nothing. A tag has a language, and a script or a region only when the platform gives one: compare the parts
---you need. It can change while the game runs. Not for the simulation of a network game: every peer has other ones.
---@return string[]
function Application.GetPreferredLanguages() end

---Whether the player's input goes to the game. False while another window has it, a browser's page is left or a phone shows
---another app; always true without a window. A script's OnApplicationFocus(focused) is called when it changes.
---@return boolean
function Application.IsFocused() end

---How far the system draws over each edge of the window (a notch, rounded corners, the home indicator, bars), in pixels as
---Window.GetWidth counts them; 0 where it doesn't, and always on desktops and the web. Keep buttons and text inside. A phone may
---report it only some frames after the start, and it changes as the device turns: a script's
---OnSafeAreaChanged(left, top, right, bottom) is called then.
---@return integer left
---@return integer top
---@return integer right
---@return integer bottom
function Application.GetSafeAreaInsets() end

---Draw at most this many frames a second, for this run (5 to 1000, others are clamped; 0 or nil: no maximum). With V-sync on,
---the lower of the two holds. The simulation doesn't change. PlayerConfig.SetMaxFrameRate also saves it for the next start.
---@param framesPerSecond integer|nil
function Application.SetMaxFrameRate(framesPerSecond) end

---0: no maximum
---@return integer
function Application.GetMaxFrameRate() end

-- ===== CLIPBOARD =====

---The system's clipboard, text only. It works only while the game has the focus (Application.IsFocused). Not for the simulation
---of a network game: every peer has another one.
---@class Clipboard
Clipboard = {}

---The clipboard's text, or nil and why there is none. It can be anything: check it like a file from a stranger. At most 1 MiB.
---In a browser it is what the player last pasted into the page (Ctrl+V); Android and iOS have none yet.
---@return string|nil text
---@return string|nil message
function Clipboard.GetText() end

---Puts text on the clipboard: UTF-8, at most 1 MiB, without zero bytes. A browser allows it only shortly after a click or a key.
---Android and iOS have none yet.
---@param text string
---@return boolean ok
---@return string|nil message
function Clipboard.SetText(text) end

---Get the main camera
---@return Camera
function Application.GetCamera() end

-- ===== WINDOW =====

---@enum WindowMode
WindowMode = {
    Windowed = 0,
    Fullscreen = 1,
    BorderlessWindowed = 2,
}

---@class Window
Window = {}

---Get the window instance
---@return Window
function Window.Get() end

---Get the window width
---@return integer
function Window.GetWidth() end

---Get the window height
---@return integer
function Window.GetHeight() end

---Set the window title
---@param title string
function Window.SetTitle(title) end

---Set the window mode
---@param mode WindowMode
function Window.SetMode(mode) end

---Set the clear color
---@param color Color
function Window.SetClearColor(color) end

-- ===== SCREEN =====

---The screen tint: a saturation change inside (or outside) a circle on the screen, applied to the scene and not to the
---screen-space UI (the HUD stays in colour). For the time-stop effect (animate `radius` from 0 to the corner distance and
---back with `saturation = 0.2`; from the middle the corners are `math.sqrt((Window.GetWidth() / Window.GetHeight())^2 + 1)`
---half heights away: about 2.04 at 16:9, 2.54 at 21:9) and full-screen grey (`saturation = 0` with no radius). Every
---renderer draws it (OpenGL, Vulkan, WebGPU and software), and the clear colour is tinted with the scene.
---@class ScreenTint
---@field saturation number 0 (grey) to 1 (no tint)
---@field centre Vector2 the circle's centre, 0 to 1 of the screen from the bottom left (default (0.5, 0.5))
---@field radius number the circle's radius in half screen heights: 1 reaches the top and bottom edges from the middle (default: covers the screen)
---@field inside boolean true (the default): the tint applies inside the circle; false: outside it

---@class Screen
Screen = {}

---Set the screen tint for every frame drawn from now on, until it is changed or cleared. `saturation` is required; the other fields
---are optional and take their defaults on every call (not the previous tint's values). A field of the wrong type, out of
---range (saturation outside 0..1, a negative radius) or unknown is an error, and the tint is left as it was.
---@param tint ScreenTint
function Screen.SetTint(tint) end

---Remove the screen tint
function Screen.ClearTint() end

---The screen tint as it is now (saturation 1 when there is none)
---@return ScreenTint
function Screen.GetTint() end

-- ===== GRAPHICS =====

---What the renderer the game runs on can do
---@class Graphics
Graphics = {}

---False on the software renderer (the web player's fallback when the browser has no WebGPU), which cannot blend: a
---half-transparent pixel is drawn opaque or not at all, so a soft particle or UI image becomes a hard shape. Skip such
---effects when it is false. Sprite2D is the exception: the software renderer blends sprites (Sprite2D:SetBlendMode). True on OpenGL, Vulkan and WebGPU, and without a renderer.
---@return boolean
function Graphics.CanBlend() end

---Whether PostProcessStack effects and render-texture captures run (true on OpenGL, Vulkan, WebGPU and software; false
---without a renderer) (issue #445)
---@return boolean
function Graphics.CanPostProcess() end

-- ===== POST-PROCESSING AND RENDER TEXTURES (issue #445, docs/post-processing.html) =====

---The fields of a PostProcessStack, as Set takes them (every one optional there) and Get returns them
---@class PostProcessFields
---@field bloom boolean|nil glow around the bright parts (default false)
---@field bloomThreshold number|nil brightness (the largest of r, g, b) above which a pixel glows, 0 to 1 (default 0.7)
---@field bloomIntensity number|nil how much glow is added back, 0 to 16 (default 1)
---@field bloomIterations integer|nil blur passes, 1 to 8: the glow widens with each (default 4)
---@field bloomTint Color|nil the glow's colour (default white)
---@field invert number|nil 0 (none) to 1 (a full negative)
---@field chromaticAberration number|nil red and blue fringes, 0 to 0.25 (0.02 is strong)
---@field vignette number|nil darkened corners, 0 to 1
---@field blur boolean|nil blur the whole scene, before the other effects
---@field blurStrength number|nil 0 (sharp) to 1 (blurred, the default)
---@field blurIterations integer|nil blur passes, 1 to 8 (default 3): the blur widens with each
---@field distortion number|nil lens distortion, -1 to 1: above 0 the middle bulges, below 0 it pinches
---@field waveAmplitude number|nil how far a wave moves points, 0 to 0.1 of the screen
---@field waveFrequency number|nil waves from edge to edge, 0 to 64 (default 4)
---@field wavePhase number|nil where the wave is in its cycle, in cycles
---@field waveSpeed number|nil cycles a second the wave travels by itself (unscaled time)

---The scene's full-screen effects, run after the scene and before the screen-space UI (the HUD is not bloomed). The first
---active PostProcessStack of the scene is used; add it with go:AddComponent("PostProcessStack"). Saved with the scene and
---edited in the inspector.
---@class PostProcessStack : Component
PostProcessStack = {}

---Change the fields given (the others stay). A field of the wrong type or an unknown one is an error and changes nothing;
---out-of-range numbers are clamped when a frame uses them.
---@param fields PostProcessFields
function PostProcessStack:Set(fields) end

---Every field as it is now
---@return PostProcessFields
function PostProcessStack:Get() end

---A texture the frame can be drawn into: show it with Sprite2D:SetRenderTexture or Image:SetRenderTexture, and fill it with
---Camera:RenderToTexture (once) or Camera:SetTargetTexture (every frame). Its first row is the bottom of the frame, so it
---shows upright; it is opaque. Transparent black until the first capture.
---@class RenderTexture
RenderTexture = {}

---@param width integer 1 to 8192
---@param height integer 1 to 8192
---@return RenderTexture
function RenderTexture.new(width, height) end

---@return integer
function RenderTexture:GetWidth() end

---@return integer
function RenderTexture:GetHeight() end

---How many times a frame was captured into it
---@return integer
function RenderTexture:GetCaptureCount() end

---@class FrameStats
---@field drawCalls integer Draw calls of the last finished frame, all renderables (the renderer's counters)
---@field triangles integer
---@field vertices integer
---@field sprites integer Sprite2D components and entities with a Sprite drawn in the latest frame
---@field spriteDrawCalls integer Draw calls those sprites made: one per batch, one per sprite drawn alone
---@field spriteBatches integer Batches of two or more sprites
---@field batchedSprites integer Sprites drawn inside those batches
---@field culledSprites integer Entities with a Sprite left out because they are out of the camera's view
---@field meshes integer MeshRenderer components drawn
---@field culledMeshes integer MeshRenderer components left out because they are out of the camera's view
---@field meshBatches integer Groups of alike MeshRenderers drawn as instances of one mesh
---@field batchedMeshes integer MeshRenderers drawn inside those groups
---@field entities integer Entities with a Look drawn (not those of a Crowd)
---@field culledEntities integer Entities with a Look left out because they are out of the camera's view
---@field entityBatches integer Groups of entities with the same Look

---What the latest frame drew (issue #445): the renderer's draw calls, triangles and vertices, and how Sprite2D components were
---batched (docs/sprite2d.html#batching), and MeshRenderers (docs/meshes.html#batching). All zeros without a renderer.
---@return FrameStats
function Graphics.GetFrameStats() end

---Which opaque MeshRenderers may share a draw call (docs/meshes.html#batching): "runs" (the default) for alike ones next to
---each other in the hierarchy, "any" for alike ones anywhere, which gives up the order opaque objects are drawn in (it shows
---only where two surfaces lie at exactly the same depth), "off" for none.
---@param batching "off"|"runs"|"any"
function Graphics.SetMeshBatching(batching) end

---@return "off"|"runs"|"any"
function Graphics.GetMeshBatching() end

-- ===== CAMERA =====

---@enum OrthographicResizeMode
OrthographicResizeMode = {
    MaintainVertical = 0,
    MaintainHorizontal = 1,
    MaintainLarger = 2,
}

---@class BoundingBox
---@field min Vector3
---@field max Vector3
BoundingBox = {}

---Create a new bounding box
---@param min Vector3
---@param max Vector3
---@return BoundingBox
function BoundingBox.new(min, max) end

---Get the center of the bounding box
---@return Vector3
function BoundingBox:GetCenter() end

---Get the extents (half-sizes) of the bounding box
---@return Vector3
function BoundingBox:GetExtents() end

---Get a corner of the bounding box
---@param index integer Corner index (0-7)
---@return Vector3
function BoundingBox:GetCorner(index) end

---@class Frustum
Frustum = {}

---Check if a bounding box is visible in the frustum
---@param bbox BoundingBox
---@return boolean
function Frustum:IsVisible(bbox) end

---@class Ray
---@field origin Vector3
---@field direction Vector3
Ray = {}

---@param origin Vector3|nil
---@param direction Vector3|nil
---@return Ray
function Ray.new(origin, direction) end

---The point distance units along the ray
---@param distance number
---@return Vector3
function Ray:GetPoint(distance) end

---@class Camera
Camera = {}

---Get the main camera (it lives as long as the application, so a kept reference stays valid)
---@return Camera
function Camera.Main() end

---Set the camera position
---@param position Vector3
function Camera:SetPosition(position) end

---Set the camera rotation
---@param rotation Quaternion
function Camera:SetRotation(rotation) end

---Turn the camera to view a target. The camera looks down its local -Z (objects face +Z), so this points
---the camera's -Z at the target. A target at the camera's position keeps the rotation; an up vector that is zero
---or parallel to the view direction falls back to Vector3.Up, or, within about 8 degrees of vertical, to the
---world Z axis on the side that keeps the screen's up continuous.
---@param target Vector3
---@param up Vector3|nil Optional up vector (default: Vector3.Up)
function Camera:LookAt(target, up) end

---The world direction the camera views: its rotation applied to -Z (unlike Positionable:GetForward, which is +Z)
---@return Vector3
function Camera:GetForward() end

---The world direction of the screen's up: its rotation applied to +Y
---@return Vector3
function Camera:GetUp() end

---The world direction of the screen's right: its rotation applied to +X
---@return Vector3
function Camera:GetRight() end

---Get the camera position
---@return Vector3
function Camera:GetPosition() end

---Get the camera rotation
---@return Quaternion
function Camera:GetRotation() end

---Set perspective projection
---@param fov number Field of view in degrees
---@param aspect number Aspect ratio
---@param nearPlane number Near clipping plane
---@param farPlane number Far clipping plane
function Camera:SetPerspective(fov, aspect, nearPlane, farPlane) end

---Set orthographic projection
---@param left number
---@param right number
---@param bottom number
---@param top number
---@param nearPlane number
---@param farPlane number
function Camera:SetOrthographic(left, right, bottom, top, nearPlane, farPlane) end

---Set orthographic resize mode
---@param mode OrthographicResizeMode
function Camera:SetOrthographicResizeMode(mode) end

---Update the aspect ratio
---@param newAspect number
function Camera:UpdateAspectRatio(newAspect) end

---Get the aspect ratio
---@return number
function Camera:GetAspectRatio() end

---Get the view matrix
---@return Matrix4
function Camera:GetViewMatrix() end

---Get the projection matrix
---@return Matrix4
function Camera:GetProjectionMatrix() end

---Get the view-projection matrix
---@return Matrix4
function Camera:GetViewProjectionMatrix() end

---Get the view frustum
---@return Frustum
function Camera:GetViewFrustum() end

---Get the near clipping plane
---@return number
function Camera:GetNearPlane() end

---Get the far clipping plane
---@return number
function Camera:GetFarPlane() end

---Get the field of view
---@return number
function Camera:GetFOV() end

---The ray through a screen point, from the near plane away from the camera (unit direction). Takes window
---coordinates (top-left origin, y down), as Input.GetMousePosition returns. The viewport defaults to the
---window's size; pass both width and height to use another (only one of them is an error).
---  local mouse = Input.GetMousePosition()
---  local ray = Camera.Main():ScreenPointToRay(mouse.x, mouse.y)
---  local hit = Physics.Raycast(ray.origin, ray.direction, 100)
---@param x number
---@param y number
---@param width integer|nil
---@param height integer|nil
---@return Ray
function Camera:ScreenPointToRay(x, y, width, height) end

---Fill `texture` once with the next frame's scene (after post-processing, without the screen-space UI), scaled to its size.
---For a snapshot, such as a zoom-out effect: show it on a sprite the next frame.
---@param texture RenderTexture
function Camera:RenderToTexture(texture) end

---Copy every frame's scene into `texture` (nil stops). The frame still shows on the screen.
---@param texture RenderTexture|nil
function Camera:SetTargetTexture(texture) end

---@return RenderTexture|nil
function Camera:GetTargetTexture() end

-- ===== DEBUG =====

---@class Debug
Debug = {}

---Log a message
---@param message string
function Debug.Log(message) end

---Log a warning
---@param message string
function Debug.Warn(message) end

---Log an error
---@param message string
function Debug.Error(message) end

---Marks parts of a script for the profiler (n2build profile, the editor's Profiler panel). Costs next to nothing while
---nothing is recorded, and does nothing in a build without the recorder. A script cannot read a time back.
---@class Profiler
Profiler = {}

---Open a scope; Profiler.End closes it. One left open is closed when the callback ends, with a warning. Use a fixed name:
---one made up for each call (with an id in it) fills the table of names.
---@param name string
function Profiler.Begin(name) end

---Close the scope that Profiler.Begin opened last in this callback
function Profiler.End() end

---Run fn(...) in a scope of that name and return its results. The scope is closed however fn ends, also by an error.
---@generic T
---@param name string
---@param fn fun(...): T
---@param ... any
---@return T
function Profiler.Measure(name, fn, ...) end

---Record a number for this frame (enemies alive, paths searched): the last value of a frame counts
---@param name string
---@param value number
function Profiler.Counter(name, value) end


---@class LagCompensatedHit
---@field netId integer
---@field hitbox integer
---@field point Vector3
---@field normal Vector3
---@field distance number
---@field timeMicros integer

---Server only. renderTimeMicros is on NetworkServer.Update's monotonic clock. Rewind is capped by measured RTT.
---@param clientId integer authenticated requesting client
---@param renderTimeMicros integer
---@param origin Vector3
---@param direction Vector3
---@param maxDistance number
---@param layerMask integer|nil
---@param ignoreNetId integer|nil
---@return LagCompensatedHit|nil
function Physics.RaycastLagCompensated(clientId, renderTimeMicros, origin, direction, maxDistance, layerMask, ignoreNetId) end

---@param clientId integer
---@param renderTimeMicros integer
---@param origin Vector3
---@param radius number
---@param direction Vector3
---@param maxDistance number
---@param layerMask integer|nil
---@param ignoreNetId integer|nil
---@return LagCompensatedHit|nil
function Physics.SphereCastLagCompensated(clientId, renderTimeMicros, origin, radius, direction, maxDistance, layerMask, ignoreNetId) end

---@class Network
Network = {}
---@param object GameObject
---@param mode string always, owner or radius
---@param radius number
---@param priority number positive, 0.001 to 1000
---@return boolean
function Network.SetInterestPolicy(object, mode, radius, priority) end
---@param clientId integer
---@param object GameObject must belong to the requesting client in the server world
---@return boolean
function Network.SetObserver(clientId, object) end
---@param clientId integer
---@return boolean
function Network.ClearObserver(clientId) end

---Plays a model's animations on the objects under its own (docs/animation.html). The root that Model.Instantiate returns has one
---when the model has animations. Objects are moved after Update and before LateUpdate.
---@class Animator : Component
Animator = {}
---@class AnimatorPlayOptions
---@field fade number|nil seconds to go over from what it plays now (default 0)
---@field loop boolean|nil default GetLoop()
---@field layer integer|nil 0 to 7 (default 0): a higher layer covers those below it
---@field fadeOut number|nil for a clip that doesn't loop: it fades out over its last so many seconds, and leaves its layer

---Plays the clip with this name from its beginning. The one that is playing plays on, so it may be called every frame; one that
---has ended starts again.
---@param clip string
---@param options AnimatorPlayOptions|nil
---@return boolean found false, with a warning, when it has no such clip
function Animator:Play(clip, options) end
---Plays several clips as one, mixed by the number that SetBlend sets: { { "Idle", 0 }, { "Walk", 2 }, { "Run", 6 } }. At a clip's
---number it shows alone, between two they mix, in step with each other. The numbers must rise.
---@param clips table[] { clip name, number } each
---@param options AnimatorPlayOptions|nil
---@return boolean found false, with a warning, when a clip is not there or the numbers don't rise
function Animator:PlayBlend(clips, options) end
---@param value number
---@param layer integer|nil default 0, also below
function Animator:SetBlend(value, layer) end
---@param layer integer|nil
---@return number
function Animator:GetBlend(layer) end
---Stops every layer, and puts the objects back where they were before the first Play
function Animator:Stop() end
---Stops one layer: those below it show again
---@param layer integer
---@param fade number|nil seconds (default 0)
function Animator:StopLayer(layer, fade) end
---@param layer integer|nil
---@return boolean false after the end of a clip that does not loop
function Animator:IsPlaying(layer) end
---@param layer integer|nil
---@return string|nil name what was played last, also after its end; nil after Stop. Of a blend, the clip that shows most.
function Animator:GetClip(layer) end
---@return string[]
function Animator:GetClipNames() end
---@param layer integer|nil
---@return number seconds the length of what was played last; 0 without one
function Animator:GetDuration(layer) end
---@param seconds number past the end a loop goes round, and another stands at its end
---@param layer integer|nil
function Animator:SetTime(seconds, layer) end
---@param layer integer|nil
---@return number seconds
function Animator:GetTime(layer) end
---The layer moves only the objects with these names and everything under them
---@param layer integer
---@param names string[]|nil none: every object
function Animator:SetLayerMask(layer, names) end
---@param layer integer
---@param weight number 0 to 1 (default 1): how much it covers the layers below
function Animator:SetLayerWeight(layer, weight) end
---@param layer integer
---@return number
function Animator:GetLayerWeight(layer) end
---Each time the clip passes this moment, the scripts on the object get OnAnimationEvent(name)
---@param clip string
---@param seconds number
---@param name string
function Animator:AddEvent(clip, seconds, name) end
function Animator:ClearEvents() end
---@param value number 0 to 100 (default 1); 0 holds the clips. A fade takes as long as before.
function Animator:SetSpeed(value) end
---@return number
function Animator:GetSpeed() end
---@return boolean simulated whether it steps in the fixed step and is part of rollback (a setting of the component)
function Animator:IsSimulated() end
---For the clips played from now on
---@param value boolean default true
function Animator:SetLoop(value) end
---@return boolean
function Animator:GetLoop() end
---Whether it plays the first of its clips when the scene starts
---@param value boolean default false
function Animator:SetPlayOnStart(value) end
---@return boolean
function Animator:GetPlayOnStart() end

---On a server: a component of yours is sent with every entity that has it and `Networked`. The engine's own that say where an
---entity is and what it looks like are sent without this; `Velocity` and `Lifetime` never are. An error says why one cannot be.
---@param component string
---@param step number|nil its numbers go as whole multiples of this, which takes fewer bytes; without it they are exact
---@return boolean sent false where no server runs, so that a script may call it on both sides
function Network.SendComponent(component, step) end

---The entity whose `Networked.id` is this number, here: the same thing on the server and on every client that has it
---@param id integer
---@return integer|nil
function Network.FindEntity(id) end
