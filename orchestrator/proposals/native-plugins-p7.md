# #480 stage P7: plugin components reach the world, and Lua reads their fields (design, for approval)

Status (2026-11-30): **approved by the owner, nothing built.** Owner decision 9 of that day asked for it in place of
the backlog: "P4 components reach transforms, objects, events; Lua reads their fields", with a short design note first.
The approval takes the recommendations of section 5, the third included: Lua writes plugin fields as well as reading
them. Read against master `426310c0`.

## 1. What is missing today

A component callback gets its own fields and the delta time (`n2_component_call`, `plugins/include/n2plugin.h`) and may
only call the host's `log`. It cannot see its object, a transform, another component or an event, and a script's
`GameObject:GetComponent` takes only the engine's type names.

## 2. Proposal

All of it is appended to ABI 1. `N2_PLUGIN_ABI` stays 1; a plugin reads a new member only when the `struct_size` that
holds it covers it.

### 2.1 The world table and handles

- `n2_component_call` gets two appended members: `n2_object self` and `const n2_world *world`. `n2_world` is a table of
  host functions that starts with `struct_size`.
- It is usable **only during a component callback, on the main thread**. A call at another time returns an error and is
  logged once. Lua functions a plugin registers get no world table in this stage.
- `n2_object` and `n2_component_handle` are opaque 64-bit numbers, 0 meaning none. A handle stays usable across
  callbacks and is **checked on every use**: once its object or component is destroyed, or its scene unloaded, every
  function answers `N2_GONE`. A handle is never reused within a process.
- Each function returns `N2_OK` or a code (`N2_GONE`, `N2_NO_TRANSFORM`, `N2_NO_FIELD`, `N2_BAD_VALUE`,
  `N2_NOT_NOW`). No callback is reentered by a call through the table.

### 2.2 Objects and transforms (P7a)

| Group | Functions |
|---|---|
| Objects | name and tag (copied into the caller's buffer), active (get, set), parent, child count, child by index, find child by name, find by name and by tag in the object's scene, destroy (deferred, as from Lua) |
| Transforms | local and world position, rotation and scale (get, set), as doubles; `N2_NO_TRANSFORM` for an object without one |

A value that is not finite, or out of a float's range, is refused (`N2_BAD_VALUE`). Not offered: creating objects,
instantiating prefabs, adding or removing components, reparenting (each interacts with network ids and rollback pools).

### 2.3 Events (P7b)

`n2_component` gets appended callbacks, each optional and called where the engine calls a component's own:

- 3D and 2D physics: collision enter, stay and exit; trigger enter, stay and exit.
- Pointer: mouse enter, exit, down, up and up-as-button.

A physics callback gets, besides the call, an `n2_contact` (starts with `struct_size`): the other object's handle, the
number of contact points, the first point and normal, and the relative velocity. An older engine reads only the
description it knows, so it **silently never calls** the new callbacks: a plugin that needs them checks that
`n2_host.struct_size` covers a new, appended `engine_features` number and refuses to start otherwise.

Not offered: raising events to scripts (the design's rule of no calls back into Lua stands), RPCs, joint-break and UI
selection callbacks.

### 2.4 Fields of other components (P7c)

- `find_component(object, "n2sample.Spinner")` gives a handle to a **plugin** component, the calling plugin's or
  another's. `get_field` and `set_field` take a field name and an `n2_field_value` (a string in the caller's buffer), by
  the field's declared kind. A write is checked and clamped as the editor's is.
- A component's own fields stay in `call->fields`: `set_field` on the calling component is refused (`N2_NOT_NOW`), since
  the array is written back after the callback and would overwrite it.
- Engine components are **not** reachable in this stage, apart from the transform. Their fields are only available as
  JSON through the editor's path, which is too slow and too loose to freeze into a C interface.

### 2.5 Lua reads plugin fields (P7c)

- `gameObject:GetComponent("n2sample.Spinner")`, `GetComponents` and the list of an object's components give a
  reference like an engine component's (weak: `IsValid()`; an error after destruction).
- `spinner.angle` reads a field: bool, integer, number, string, the engine's `Vector2/3/4`, `Quaternion` and `Color`,
  and an enum as its option's name. An unknown field name is an error naming the component's fields.
- A missing plugin's component gives nil from `GetComponent`, as an absent one does.
- **Writing** (`spinner.speed = 90`) is checked and clamped as an editor's write is, and follows the replication rules of
  the field (see decision 3 below).
- `AddComponent` with a plugin type stays an editor operation in this stage.

## 3. Determinism, rollback, network and the editor

- A change made through the table is a change like a script's. Under rollback it is restored only where a snapshot holds
  it: replicated fields, bodies, random streams, the object set. A transform that nothing replicates is not rewound; the
  documentation says so beside the transform functions.
- Handles are process-local numbers. They are never saved, hashed or sent, and a plugin must not put one into its
  `register_state` bytes.
- A destroy goes through the same path as a script's, so rollback parks the object as it does today.
- Edit mode runs no component callback, so the editor host calls none of this. No protocol change.
- Join fingerprint: no change (callbacks are not hashed, as now).

## 4. Stages

| Stage | Contents | Accepted when |
|---|---|---|
| P7a | the world table, handles, objects, transforms | a sample component moves its object and finds a child, on desktop, web and Android; a stale handle answers `N2_GONE` |
| P7b | physics and pointer callbacks, `engine_features` | the sample counts collisions and triggers in 3D and 2D; a plugin needing them refuses an older engine |
| P7c | field access between plugin components; Lua reads and writes fields | a script and a second plugin read and write the sample's fields; clamping and errors match the editor's |

Each is one pull request with its docs, in that order.

## 5. Decisions (the owner approved each recommendation, 2026-11-30)

| # | Question | Decision |
|---|---|---|
| 1 | Handles that live across callbacks (checked on use), or valid only during the callback that gave them? | Across callbacks: a component that follows a target would otherwise search for it every frame. |
| 2 | Engine components' fields (Rigidbody velocity and the like) in P7? | No. Design typed functions for the few that are needed as a later stage. |
| 3 | May Lua write plugin fields, or only read them (the words of decision 9)? | Read and write: an engine component's fields are both, and a script has no other way to steer a plugin component. |
| 4 | Object creation and prefab instantiation from a plugin? | Not in P7. |
| 5 | Are the pointer callbacks wanted, or physics only? | Both: they cost little beside the physics ones. |
