// Written by plugins/csharp/generate-native.mjs from plugins/include/n2plugin.h. Do not edit.
#nullable enable
#pragma warning disable CS8981 // the C names
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace N2.Native;

/// <summary>The constants of n2plugin.h</summary>
public static class C
{
    public const uint N2_PLUGIN_ABI = 1u;
    public const uint N2_PLUGIN_ERROR_CAPACITY = 512u;
    public const uint N2_PLUGIN_MAX_ARGUMENTS = 16u;
    public const uint N2_TYPE_NIL = 0u;
    public const uint N2_TYPE_BOOL = 1u;
    public const uint N2_TYPE_INT = 2u;
    public const uint N2_TYPE_NUMBER = 3u;
    public const uint N2_TYPE_BUFFER = 4u;
    public const uint N2_ELEMENT_F32 = 0u;
    public const uint N2_ELEMENT_F64 = 1u;
    public const uint N2_ELEMENT_I32 = 2u;
    public const uint N2_ELEMENT_U8 = 3u;
    public const int N2_LOG_INFO = 0;
    public const int N2_LOG_WARN = 1;
    public const int N2_LOG_ERROR = 2;
    public const uint N2_FIELD_BOOL = 1u;
    public const uint N2_FIELD_INT = 2u;
    public const uint N2_FIELD_FLOAT = 3u;
    public const uint N2_FIELD_STRING = 4u;
    public const uint N2_FIELD_VECTOR2 = 5u;
    public const uint N2_FIELD_VECTOR3 = 6u;
    public const uint N2_FIELD_VECTOR4 = 7u;
    public const uint N2_FIELD_QUATERNION = 8u;
    public const uint N2_FIELD_COLOR = 9u;
    public const uint N2_FIELD_ENUM = 10u;
    public const uint N2_FIELD_OBJECT = 11u;
    public const uint N2_FIELD_COMPONENT = 12u;
    public const uint N2_FIELD_ASSET = 13u;
    public const uint N2_FIELD_JSON = 14u;
    public const uint N2_FIELD_RANGE = 1u;
    public const uint N2_FIELD_REPLICATED = 2u;
    public const uint N2_FIELD_READ_ONLY = 4u;
    public const uint N2_FIELD_HIDDEN = 8u;
    public const uint N2_COMPONENT_SINGLETON = 1u;
    public const uint N2_PLUGIN_MAX_COMPONENTS = 256u;
    public const uint N2_PLUGIN_MAX_FIELDS = 64u;
    public const uint N2_PLUGIN_MAX_OPTIONS = 256u;
    public const uint N2_PLUGIN_MAX_TEXT = 4096u;
    public const uint N2_PLUGIN_DEFAULT_TEXT = 256u;
    public const uint N2_PLUGIN_MAX_TOOLTIP = 1024u;
    public const int N2_OK = 0;
    public const int N2_GONE = 1;
    public const int N2_NO_TRANSFORM = 2;
    public const int N2_NO_FIELD = 3;
    public const int N2_BAD_VALUE = 4;
    public const int N2_NOT_NOW = 5;
    public const int N2_NO_BODY = 6;
    public const int N2_NO_ACTION = 7;
    public const int N2_REFUSED = 8;
    public const uint N2_SPACE_LOCAL = 0u;
    public const uint N2_SPACE_WORLD = 1u;
    public const uint N2_WORLD_MAX_NAME = 4096u;
    public const uint N2_PHYSICS_2D = 2u;
    public const uint N2_PHYSICS_3D = 3u;
    public const uint N2_PUSH_FORCE = 0u;
    public const uint N2_PUSH_IMPULSE = 1u;
    public const uint N2_PUSH_TORQUE = 2u;
    public const uint N2_PUSH_ANGULAR_IMPULSE = 3u;
    public const uint N2_SHAPE_RAY = 0u;
    public const uint N2_SHAPE_SPHERE = 1u;
    public const uint N2_SHAPE_BOX = 2u;
    public const uint N2_SHAPE_CAPSULE = 3u;
    public const uint N2_QUERY_ALL = 1u;
    public const uint N2_QUERY_IGNORE_TRIGGERS = 2u;
    public const uint N2_PHASE_WAITING = 0u;
    public const uint N2_PHASE_STARTED = 1u;
    public const uint N2_PHASE_PERFORMED = 2u;
    public const uint N2_PHASE_CANCELLED = 3u;
    public const uint N2_ACTION_STARTED = 1u;
    public const uint N2_ACTION_PERFORMED = 2u;
    public const uint N2_ACTION_ENDED = 4u;
    public const uint N2_ACTION_ACTIVE = 8u;
    public const uint N2_NO_ENTITY_TYPE = 0xFFFFFFFFu;
    public const int N2_BODY_BOX = 0;
    public const int N2_BODY_CAPSULE = 1;
    public const int N2_STEER_GROUND = 0;
    public const int N2_STEER_PICTURE = 1;
    public const int N2_STEER_SPACE = 2;
    public const uint N2_FIELD_ENTITY = 15u;
    public const uint N2_FIELD_ASSET_ID = 16u;
    public const uint N2_STAGE_FIXED = 0u;
    public const uint N2_STAGE_FRAME = 1u;
    public const uint N2_SYSTEM_SERIAL = 1u;
    public const uint N2_PLUGIN_MAX_ENTITY_TYPES = 256u;
    public const uint N2_PLUGIN_MAX_SYSTEMS = 256u;
    public const uint N2_SYSTEM_MAX_COMPONENTS = 64u;
    public const uint N2_PLUGIN_MAX_STATE_BYTES = (4u * 1024u * 1024u);
    public const uint N2_PLUGIN_MAX_INSTANCE_STATE_BYTES = N2_PLUGIN_MAX_STATE_BYTES;
    public const uint N2_PLATFORM_ANDROID = 1u;
    public const uint N2_PLATFORM_IOS = 2u;
    public const uint N2_FEATURE_WORLD = 1u;
    public const uint N2_FEATURE_EVENTS = 2u;
    public const uint N2_FEATURE_FIELDS = 4u;
    public const uint N2_FEATURE_COMPONENT_STATE = 8u;
    public const uint N2_FEATURE_ENGINE_COMPONENTS = 16u;
    public const uint N2_FEATURE_SPAWN = 32u;
    public const uint N2_FEATURE_PHYSICS = 64u;
    public const uint N2_FEATURE_INPUT = 128u;
    public const uint N2_FEATURE_ENTITIES = 256u;
    public const uint N2_FEATURE_SETTINGS = 512u;
    public const uint N2_FEATURE_POST_EVENT = 1024u;
    public const uint N2_FEATURE_PLATFORM = 2048u;
    public const uint N2_FEATURE_PROFILER = 4096u;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_buffer
{
    public void* data;
    public ulong count;
    public uint element;
    public uint reserved;
}

[StructLayout(LayoutKind.Explicit)]
public unsafe struct n2_value_as
{
    [FieldOffset(0)] public int boolean;
    [FieldOffset(0)] public long integer;
    [FieldOffset(0)] public double number;
    [FieldOffset(0)] public n2_buffer buffer;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_value
{
    public uint type;
    public uint reserved;
    public n2_value_as @as;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_text
{
    public byte* data;
    public uint length;
    public uint capacity;
}

[StructLayout(LayoutKind.Explicit)]
public unsafe struct n2_field_value
{
    [FieldOffset(0)] public long integer;
    [FieldOffset(0)] public fixed double number[4];
    [FieldOffset(0)] public n2_text text;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_field
{
    public byte* name;
    public uint kind;
    public uint flags;
    public n2_field_value default_value;
    public double minimum;
    public double maximum;
    public double replication_step;
    public byte** options;
    public uint option_count;
    public uint reserved;
    public byte* tooltip;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_query
{
    public uint struct_size;
    public uint hit_size;
    public uint dimensions;
    public uint shape;
    public uint flags;
    public uint layer_mask;
    public fixed double origin[3];
    public fixed double direction[3];
    public double max_distance;
    public double radius;
    public fixed double end[3];
    public fixed double half_extents[3];
    public fixed double rotation[4];
    public double angle;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_hit
{
    public ulong @object;
    public ulong collider;
    public fixed double point[3];
    public fixed double normal[3];
    public double distance;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_action
{
    public uint struct_size;
    public uint phase;
    public uint flags;
    public int pressed;
    public double number;
    public double x;
    public double y;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_entity
{
    public uint slot;
    public uint generation;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_position
{
    public float x;
    public float y;
    public float z;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_rotation
{
    public float x;
    public float y;
    public float z;
    public float w;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_scale
{
    public float x;
    public float y;
    public float z;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_velocity
{
    public float x;
    public float y;
    public float z;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_lifetime
{
    public float seconds;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_tint
{
    public float r;
    public float g;
    public float b;
    public float a;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_parent
{
    public n2_entity entity;
    public n2_position position;
    public n2_rotation rotation;
    public n2_scale scale;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_asset_id
{
    public fixed byte bytes[16];
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_look
{
    public n2_asset_id mesh;
    public materials_array materials;

    [InlineArray(4)]
    public struct materials_array
    {
        private n2_asset_id _first;
    }
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_sprite
{
    public n2_asset_id texture;
    public fixed float size[2];
    public fixed float pivot[2];
    public fixed float region_offset[2];
    public fixed float region_size[2];
    public int sorting_order;
    public byte flip_x;
    public byte flip_y;
    public byte additive;
    public byte circle;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_networked
{
    public int id;
    public float radius;
    public float priority;
    public int jump;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_body
{
    public float radius;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_body_shape
{
    public int kind;
    public fixed float half_extents[3];
    public float radius;
    public float height;
    public fixed float offset[3];
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_steering
{
    public float speed;
    public float acceleration;
    public float spacing;
    public float look_ahead;
    public float turn_speed;
    public int plane;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_seek
{
    public fixed float target[3];
    public n2_entity entity;
    public float slowing_distance;
    public float stopping_distance;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_flee
{
    public fixed float from[3];
    public n2_entity entity;
    public float distance;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_near_entity
{
    public n2_entity entity;
    public float distance;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_entity_value
{
    public uint type;
    public uint reserved;
    public void* value;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_entity_field
{
    public byte* name;
    public uint kind;
    public uint offset;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_entity_component
{
    public uint struct_size;
    public uint field_size;
    public byte* name;
    public uint size;
    public uint alignment;
    public n2_entity_field* fields;
    public uint field_count;
    public uint reserved;
    public void* defaults;
    public uint* type;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_entity_commands
{
    public uint struct_size;
    public uint reserved;
    public delegate* unmanaged[Cdecl]<void*, n2_entity_value*, uint, uint, int> create;
    public delegate* unmanaged[Cdecl]<void*, n2_entity, int> destroy;
    public delegate* unmanaged[Cdecl]<void*, n2_entity, uint, void*, int> set;
    public delegate* unmanaged[Cdecl]<void*, n2_entity, uint, int> remove;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_chunk
{
    public uint struct_size;
    public uint count;
    public n2_entity* entities;
    public void** columns;
    public double delta_time;
    public uint worker;
    public uint reserved;
    public n2_entity_commands* commands;
    public void* commands_context;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_system
{
    public uint struct_size;
    public uint flags;
    public byte* name;
    public uint stage;
    public int order;
    public byte** writes;
    public byte** reads;
    public byte** without;
    public uint write_count;
    public uint read_count;
    public uint without_count;
    public uint reserved;
    public delegate* unmanaged[Cdecl]<void*, n2_chunk*, byte*, uint, int> update;
    public void* user;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_world
{
    public uint struct_size;
    public uint reserved;
    public void* context;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, uint*, int> get_name;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, uint*, int> get_tag;
    public delegate* unmanaged[Cdecl]<void*, ulong, int*, int*, int> get_active;
    public delegate* unmanaged[Cdecl]<void*, ulong, int, int> set_active;
    public delegate* unmanaged[Cdecl]<void*, ulong, ulong*, int> get_parent;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint*, int> get_child_count;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, ulong*, int> get_child;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, int, ulong*, int> find_child;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int> find_object;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int> find_object_with_tag;
    public delegate* unmanaged[Cdecl]<void*, ulong, int> destroy;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int> get_position;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int> set_position;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int> get_rotation;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int> set_rotation;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int> get_scale;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int> set_scale;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int> find_component;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint*, n2_field_value*, int> get_field;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, n2_field_value*, int> set_field;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, ulong*, int> get_component_at;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, uint*, int> get_component_type;
    public delegate* unmanaged[Cdecl]<void*, ulong, ulong*, int> get_component_object;
    public delegate* unmanaged[Cdecl]<void*, ulong, int*, int> get_component_active;
    public delegate* unmanaged[Cdecl]<void*, ulong, int, int> set_component_active;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, byte*, uint, uint*, int> get_field_option;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int> add_component;
    public delegate* unmanaged[Cdecl]<void*, ulong, ulong, byte*, ulong*, int> create_object;
    public delegate* unmanaged[Cdecl]<void*, ulong, ulong, byte*, double*, double*, ulong*, int> instantiate_prefab;
    public delegate* unmanaged[Cdecl]<void*, ulong, ulong, int, int> set_parent;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, int> set_name;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, int> set_tag;
    public delegate* unmanaged[Cdecl]<void*, ulong, int*, int> get_layer;
    public delegate* unmanaged[Cdecl]<void*, ulong, int, int, int> set_layer;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, uint, double*, int> push_body;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, double*, int> get_velocity;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, double*, int> set_velocity;
    public delegate* unmanaged[Cdecl]<void*, n2_query*, n2_hit*, uint, uint*, int> cast;
    public delegate* unmanaged[Cdecl]<void*, n2_query*, n2_hit*, uint, uint*, int> overlap;
    public delegate* unmanaged[Cdecl]<void*, byte*, uint*, int> get_layer_mask;
    public delegate* unmanaged[Cdecl]<void*, byte*, byte*, n2_action*, int> get_action;
    public delegate* unmanaged[Cdecl]<void*, ulong, n2_entity_value*, uint, uint, n2_entity*, int> create_entities;
    public delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, int> destroy_entity;
    public delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, uint, void*, int> get_entity_value;
    public delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, uint, void*, int> set_entity_value;
    public delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, uint, int> remove_entity_value;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint*, uint, ulong*, int> count_entities;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, uint*, int> crowd_spawn;
    public delegate* unmanaged[Cdecl]<void*, ulong, int> crowd_clear;
    public delegate* unmanaged[Cdecl]<void*, ulong, ulong*, int> crowd_count;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint, void*, int> crowd_set_value;
    public delegate* unmanaged[Cdecl]<void*, byte*, n2_asset_id*, int> find_asset;
    public delegate* unmanaged[Cdecl]<void*, ulong, uint*, uint, n2_entity*, ulong, ulong*, int> find_entities;
    public delegate* unmanaged[Cdecl]<void*, ulong, byte*, n2_entity_value*, uint, uint, n2_entity*, int> spawn_entities;
    public delegate* unmanaged[Cdecl]<void*, ulong, double*, double, uint*, uint, n2_near_entity*, ulong, ulong*, int> find_entities_near;
    public delegate* unmanaged[Cdecl]<void*, ulong, double*, double*, double, uint*, uint, n2_entity*, double*, double*, int> raycast_entities;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_component_call
{
    public uint struct_size;
    public uint field_count;
    public n2_field_value* fields;
    public void* user;
    public double delta_time;
    public ulong self;
    public n2_world* world;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_contact
{
    public uint struct_size;
    public uint point_count;
    public ulong other;
    public fixed double point[3];
    public fixed double normal[3];
    public fixed double relative_velocity[3];
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_component
{
    public uint struct_size;
    public uint field_size;
    public byte* name;
    public n2_field* fields;
    public uint field_count;
    public uint flags;
    public void* user;
    public delegate* unmanaged[Cdecl]<void*, void*> create_instance;
    public delegate* unmanaged[Cdecl]<void*, void*, void> free_instance;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_attach;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_enable;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_update;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_fixed_update;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_late_update;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_disable;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_destroy;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_collision_enter;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_collision_stay;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_collision_exit;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_trigger_enter;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_trigger_stay;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_trigger_exit;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_collision_enter_2d;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_collision_stay_2d;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_collision_exit_2d;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_trigger_enter_2d;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_trigger_stay_2d;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int> on_trigger_exit_2d;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_mouse_enter;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_mouse_exit;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_mouse_down;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_mouse_up;
    public delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int> on_mouse_up_as_button;
    public delegate* unmanaged[Cdecl]<void*, void*, delegate* unmanaged[Cdecl]<void*, void*, ulong, int>, void*, byte*, uint, int> save_instance;
    public delegate* unmanaged[Cdecl]<void*, void*, void*, ulong, byte*, uint, int> load_instance;
    public delegate* unmanaged[Cdecl]<void*, void*, ulong*, byte*, uint, int> hash_instance;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_state_hooks
{
    public uint struct_size;
    public uint reserved;
    public void* user;
    public delegate* unmanaged[Cdecl]<void*, delegate* unmanaged[Cdecl]<void*, void*, ulong, int>, void*, byte*, uint, int> save;
    public delegate* unmanaged[Cdecl]<void*, void*, ulong, byte*, uint, int> load;
    public delegate* unmanaged[Cdecl]<void*, ulong*, byte*, uint, int> hash;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_platform
{
    public uint struct_size;
    public uint kind;
    public void* java_vm;
    public void* activity;
    public void* window;
    public void* view_controller;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_host
{
    public uint struct_size;
    public uint abi;
    public void* context;
    public delegate* unmanaged[Cdecl]<void*, int, byte*, void> log;
    public delegate* unmanaged[Cdecl]<void*, byte*, delegate* unmanaged[Cdecl]<void*, n2_value*, uint, n2_value*, byte*, uint, int>, void*, int> register_function;
    public delegate* unmanaged[Cdecl]<void*, n2_component*, int> register_component;
    public delegate* unmanaged[Cdecl]<void*, n2_state_hooks*, int> register_state;
    public ulong engine_features;
    public delegate* unmanaged[Cdecl]<void*, n2_entity_component*, int> register_entity_component;
    public delegate* unmanaged[Cdecl]<void*, n2_system*, int> register_system;
    public delegate* unmanaged[Cdecl]<void*, byte*, uint> find_entity_type;
    public delegate* unmanaged[Cdecl]<void*, byte*, byte*> get_setting;
    public delegate* unmanaged[Cdecl]<void*, byte*, void*, uint, int> post_event;
    public delegate* unmanaged[Cdecl]<void*, n2_platform*, int> get_platform;
    public delegate* unmanaged[Cdecl]<void*, byte*, uint> profile_name;
    public delegate* unmanaged[Cdecl]<void*, uint, void> profile_begin;
    public delegate* unmanaged[Cdecl]<void*, void> profile_end;
    public delegate* unmanaged[Cdecl]<void*, uint, double, void> profile_counter;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct n2_plugin_info
{
    public uint struct_size;
    public uint abi;
    public byte* name;
    public byte* version;
}

#if N2_CSHARP_MONO
// Mono's interpreter calls C through a function made for the call's shape. The build makes one for each delegate marked this way,
// so there is one here for each shape in the tables above (N2CSharpMono.targets keeps them). Nothing uses the delegates.
internal static class MonoSignatures
{
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S0(int a0);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S1(int a0, int a1);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S2(int a0, int a1, int a2);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S3(int a0, int a1, int a2, int a3);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S4(int a0, int a1, int a2, int a3, int a4);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S5(int a0, int a1, int a2, int a3, int a4, int a5);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S6(int a0, int a1, int a2, long a3, int a4, int a5);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S7(int a0, int a1, long a2);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S8(int a0, int a1, long a2, int a3, int a4);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S9(int a0, long a1);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S10(int a0, long a1, int a2);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S11(int a0, long a1, int a2, double a3, int a4, int a5, int a6, long a7, int a8);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S12(int a0, long a1, int a2, int a3);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S13(int a0, long a1, int a2, int a3, double a4, int a5, int a6, int a7, int a8, int a9);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S14(int a0, long a1, int a2, int a3, int a4);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S15(int a0, long a1, int a2, int a3, int a4, int a5);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S16(int a0, long a1, int a2, int a3, int a4, int a5, int a6);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S17(int a0, long a1, int a2, int a3, int a4, long a5, int a6);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S18(int a0, long a1, long a2, int a3);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S19(int a0, long a1, long a2, int a3, int a4);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S20(int a0, long a1, long a2, int a3, int a4, int a5, int a6);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S21(int a0, long a1, n2_entity a2);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S22(int a0, long a1, n2_entity a2, int a3);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S23(int a0, long a1, n2_entity a2, int a3, int a4);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S24(int a0, n2_entity a1);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S25(int a0, n2_entity a1, int a2);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate int S26(int a0, n2_entity a1, int a2, int a3);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate void S27(int a0);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate void S28(int a0, int a1);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate void S29(int a0, int a1, double a2);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate void S30(int a0, int a1, int a2);
}
#endif
