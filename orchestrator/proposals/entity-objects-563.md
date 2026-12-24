# Entities as a full object model (issue #563, stage O)

Status (2026-12-23): the design, after a review by a second agent that checked it against the code. It builds on #569 to
#577. The owner asked for "a separate approach for games that would benefit": a game whose things are entities from the scene
file on, with no GameObject for each. `docs/entities.html` describes what is built and wins where it differs.

## 1. What is missing for such a game

Entities come from code or a `Crowd`. They are in no scene file, prefab, inspector or replication, they have no parents, and
only a `Crowd` draws them.

## 2. How entities are authored: objects that become entities

The scene file, prefabs and the editor stay as they are. A GameObject with the component `EntityObject` is authored like any
other. In a running scene it is turned into an entity, and the object is gone. The alternative, a second scene format, would
write files, nesting, overrides, undo, picking, gizmos and MCP tools a second time.

The price: every object is still parsed and built when the scene loads, so this saves time in play, not load time or peak
memory. Converting at build time could come later without a change for the game. And an entity in play is not what the editor
shows, so play mode needs a view of its own (section 8).

## 3. Parents

`Parent` holds the parent's handle and the place relative to it.

- `AttachSystem` (fixed) writes the world place of every entity with a `Parent`. It walks up to the ancestor without one,
  whose place this system never writes, so chunks run in parallel and no order of depth is needed. It runs after
  `MoveSystem` and `LifetimeSystem`: the children of an expired root go in the same tick.
- An entity with a dead ancestor is destroyed. So is one with more than 512 ancestors (`JsonLimits::MaxHierarchyDepth`),
  which covers cycles.
- `Position`, `Rotation` and `Scale` that are missing are added.
- `Velocity` of an entity with a `Parent` moves it relative to the parent. `MoveSystem` leaves it out.
- Outside a tick, whoever sets a `Parent` places the entity at once (`PlaceAttached`), or it would show at the origin first.

## 4. Drawing: Look

`Look { mesh, material, material2, material3, material4 }` names assets by UUID, in a new field kind `Asset` of 16 bytes. An
empty material slot is lit white, as on a `MeshRenderer`; a mesh with more than four submeshes is a warning.

- A renderer in `Scene::Render` gathers all entities with a `Position` and a `Look` on the worker pool: out of view left out,
  one instanced draw for each look and submesh. Blended looks are one entry each in the Transparent queue.
- In Lua an asset is a string: a `res://` path, a built-in mesh's name, or "" for none. **Not in the arrays of a chunk**,
  where a string for each entity would be slow and a parallel system could not resolve it: that is an error with a message.
  `Entities.Get/Set/Create` and `chunk:Set/Create` take it.
- `Asset` is the last of `ECS::FieldKind`, since the number goes on the wire. Everything with a default case has to know it:
  `FieldNumbers`, `LuaChunkView`, `LuaEntityValues`, the kind names of `LuaSystems`, `PluginEntities` and `n2plugin.hpp`
  (with a feature bit: `N2_FIELD_ASSET` means text elsewhere).

## 5. The conversion: EntityObject

One saved field, `components`: a JSON object from component names to values, such as `{"Heat": {"degrees": 50}}`.

| On the object | On the entity |
|---|---|
| its transform | `Position`, `Rotation`, `Scale`, in the world |
| a parent that becomes an entity too | `Parent` |
| `MeshRenderer` | `Look` |
| `components` | those components |
| anything else | nothing, and one warning that names the component type and the object |

It converts the object and everything under it. It happens in `Scene::ProcessAttachQueue`, not when the object joins:
`PrefabSpawn` sets the pose after that. The queue is live, so a list of pending `EntityObject`s is emptied before **every**
entry is taken from it. Not in a scene opened for editing. Inactive objects make no entity and are removed.

- What never attached leaves without `OnAttach` or `OnDestroy`. What did attach (an object that was live before) gets the
  normal teardown, or its bodies, sounds and scripts would leak.
- C++ references to it are raw pointers: the conversion clears them across the scene (`ForgetGameObjectsIf`,
  `ForgetComponentsIf`).
- A tree with a `NetworkObject` is refused with an error: net ids are numbered by the scene's objects.
- An `EntityObject` under an ordinary object that stays is converted without a `Parent`, with a warning: it stops following.
- `Prefab.Instantiate` of such a prefab returns an object that is gone after the next attach pass. Use `Entities.Spawn`.

Finding one again is by component: `Entities.First("Player")`, `Entities.All("Player")`. Entities have no names.

## 6. Lockstep and rollback

A session begins with an empty store, and the objects are gone, so the store keeps what the scene file's objects became, as
a snapshot of a store that has nothing else in it. (Entity fields cannot be authored: a handle means nothing in a file.)

- They are made in a **reserved group**. At the start of every tick, before the host's hook, they are made if the group is
  absent. Groups are part of a snapshot, so a late joiner does not make them twice and a rollback past the first tick makes
  them again.
- `SessionEntities` converts pending scene objects before it empties the store. Only objects of the scene file become
  templates, not what was spawned in a lobby. They are left out of the warning about entities that are gone.
- The session's own `Spawn` refuses a prefab with an `EntityObject` anywhere in it, and names `Entities.Spawn`.

## 7. Prefabs

`Entities.Spawn("res://enemies/fish.prefab", { Position = ..., Heat = ... }, count)` in Lua, the same in C++ and for plugins.
The prefab's tree is converted once into templates, kept by the scene until the file changes, and copied for each spawn. The
values given replace the root's. The prefab needs no `EntityObject`: the call says what is wanted.

## 8. The editor

- The inspector of `EntityObject`: a list of component types with proper fields.
- In play, a panel "Entities": how many for each set of components, a filter, the values of the selected one, editable.
- MCP: `list_entities`, `get_entity`, `set_entity_component`. One protocol version (1.48.0) for all of it.

## 9. Left out on purpose

- **Rigidbodies and colliders on entities.** The physics backends and contact events are built on objects. Overlap and ray
  queries over entities come with steering (A2), which needs them too. Whether that is enough is a question for the owner once
  they exist.
- **Scripts on entities** (behaviour is a system), **lights, text, particles and sounds as entities**, and **saving entities
  during play to a scene file**.

## 10. Steps, a pull request each

| Step | Contents |
|---|---|
| O1 | `Parent`, `AttachSystem`, optional columns for systems |
| O2 | `Asset` fields, `Look` and its renderer |
| O3 | `EntityObject` and the conversion, `First` and `All` |
| O4 | Authored entities in lockstep and rollback |
| O5 | `Entities.Spawn` of prefabs in Lua, C++ and plugins |
| O6 | The editor and MCP, protocol 1.48.0 |
| O7 | `Sprite`, for 2D games: drawn through the scene's `SpriteBatcher`, sorted among the objects |
| O8 | `Networked`: from a server to its clients, wire version 10 (section 11) |

## 11. From a server to its clients (O8)

`docs/netcode.html#entities` has the rules and the wire. The choices behind them:

- **Opt-in for each entity** (`Networked`), and for each component of a game (`Network.SendComponent`, on the server alone: it
  tells the clients). What clients simulate by themselves, `Velocity` and `Lifetime`, cannot be sent.
- **Apart from the objects' replication.** That keeps bytes and counts for each field, client and object, and sends reliable
  messages for what comes, goes and is hidden. For thousands of entities that is too much memory and an ordered queue that one
  lost packet blocks. Here a client's state is a bit for each component, and coming and going are entries like any other.
- **Loss is found by later acknowledgements**, since the channel never delivers an older message after a newer one. Resending
  every tick until acknowledged, as the objects do, would double the traffic of a crowd that moves.
- **`Parent` is sent, not the place that comes of it**, so that a turret stays on its tank between updates. The price is that a
  child waits for its parent's confirmation.
- **A client's own copies are removed**, rather than matched with the server's: entities have no identity that both scenes know.
