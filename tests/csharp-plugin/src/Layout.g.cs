// Written by plugins/csharp/generate-native.mjs from plugins/include/n2plugin.h. Do not edit.
using N2.Native;

static unsafe partial class Layout
{
    private struct Aligned<T> where T : unmanaged { public byte First; public T Value; }

    private static void All()
    {
        {
            n2_buffer s = default;
            byte* at = (byte*)&s;
            Aligned<n2_buffer> a = default;
            Add("n2_buffer", (byte*)&a.Value - (byte*)&a, sizeof(n2_buffer));
            Add("n2_buffer.data", (byte*)&s.data - at, sizeof(void*));
            Add("n2_buffer.count", (byte*)&s.count - at, sizeof(ulong));
            Add("n2_buffer.element", (byte*)&s.element - at, sizeof(uint));
            Add("n2_buffer.reserved", (byte*)&s.reserved - at, sizeof(uint));
        }
        {
            n2_value_as s = default;
            byte* at = (byte*)&s;
            Add("n2_value.as.boolean", (byte*)&s.boolean - at, sizeof(int));
            Add("n2_value.as.integer", (byte*)&s.integer - at, sizeof(long));
            Add("n2_value.as.number", (byte*)&s.number - at, sizeof(double));
            Add("n2_value.as.buffer", (byte*)&s.buffer - at, sizeof(n2_buffer));
        }
        {
            n2_value s = default;
            byte* at = (byte*)&s;
            Aligned<n2_value> a = default;
            Add("n2_value", (byte*)&a.Value - (byte*)&a, sizeof(n2_value));
            Add("n2_value.type", (byte*)&s.type - at, sizeof(uint));
            Add("n2_value.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_value.as", (byte*)&s.@as - at, sizeof(n2_value_as));
        }
        {
            n2_text s = default;
            byte* at = (byte*)&s;
            Aligned<n2_text> a = default;
            Add("n2_text", (byte*)&a.Value - (byte*)&a, sizeof(n2_text));
            Add("n2_text.data", (byte*)&s.data - at, sizeof(byte*));
            Add("n2_text.length", (byte*)&s.length - at, sizeof(uint));
            Add("n2_text.capacity", (byte*)&s.capacity - at, sizeof(uint));
        }
        {
            n2_field_value s = default;
            byte* at = (byte*)&s;
            Aligned<n2_field_value> a = default;
            Add("n2_field_value", (byte*)&a.Value - (byte*)&a, sizeof(n2_field_value));
            Add("n2_field_value.integer", (byte*)&s.integer - at, sizeof(long));
            Add("n2_field_value.number", (byte*)s.number - at, sizeof(double) * 4);
            Add("n2_field_value.text", (byte*)&s.text - at, sizeof(n2_text));
        }
        {
            n2_field s = default;
            byte* at = (byte*)&s;
            Aligned<n2_field> a = default;
            Add("n2_field", (byte*)&a.Value - (byte*)&a, sizeof(n2_field));
            Add("n2_field.name", (byte*)&s.name - at, sizeof(byte*));
            Add("n2_field.kind", (byte*)&s.kind - at, sizeof(uint));
            Add("n2_field.flags", (byte*)&s.flags - at, sizeof(uint));
            Add("n2_field.default_value", (byte*)&s.default_value - at, sizeof(n2_field_value));
            Add("n2_field.minimum", (byte*)&s.minimum - at, sizeof(double));
            Add("n2_field.maximum", (byte*)&s.maximum - at, sizeof(double));
            Add("n2_field.replication_step", (byte*)&s.replication_step - at, sizeof(double));
            Add("n2_field.options", (byte*)&s.options - at, sizeof(byte**));
            Add("n2_field.option_count", (byte*)&s.option_count - at, sizeof(uint));
            Add("n2_field.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_field.tooltip", (byte*)&s.tooltip - at, sizeof(byte*));
        }
        {
            n2_query s = default;
            byte* at = (byte*)&s;
            Aligned<n2_query> a = default;
            Add("n2_query", (byte*)&a.Value - (byte*)&a, sizeof(n2_query));
            Add("n2_query.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_query.hit_size", (byte*)&s.hit_size - at, sizeof(uint));
            Add("n2_query.dimensions", (byte*)&s.dimensions - at, sizeof(uint));
            Add("n2_query.shape", (byte*)&s.shape - at, sizeof(uint));
            Add("n2_query.flags", (byte*)&s.flags - at, sizeof(uint));
            Add("n2_query.layer_mask", (byte*)&s.layer_mask - at, sizeof(uint));
            Add("n2_query.origin", (byte*)s.origin - at, sizeof(double) * 3);
            Add("n2_query.direction", (byte*)s.direction - at, sizeof(double) * 3);
            Add("n2_query.max_distance", (byte*)&s.max_distance - at, sizeof(double));
            Add("n2_query.radius", (byte*)&s.radius - at, sizeof(double));
            Add("n2_query.end", (byte*)s.end - at, sizeof(double) * 3);
            Add("n2_query.half_extents", (byte*)s.half_extents - at, sizeof(double) * 3);
            Add("n2_query.rotation", (byte*)s.rotation - at, sizeof(double) * 4);
            Add("n2_query.angle", (byte*)&s.angle - at, sizeof(double));
        }
        {
            n2_hit s = default;
            byte* at = (byte*)&s;
            Aligned<n2_hit> a = default;
            Add("n2_hit", (byte*)&a.Value - (byte*)&a, sizeof(n2_hit));
            Add("n2_hit.object", (byte*)&s.@object - at, sizeof(ulong));
            Add("n2_hit.collider", (byte*)&s.collider - at, sizeof(ulong));
            Add("n2_hit.point", (byte*)s.point - at, sizeof(double) * 3);
            Add("n2_hit.normal", (byte*)s.normal - at, sizeof(double) * 3);
            Add("n2_hit.distance", (byte*)&s.distance - at, sizeof(double));
        }
        {
            n2_action s = default;
            byte* at = (byte*)&s;
            Aligned<n2_action> a = default;
            Add("n2_action", (byte*)&a.Value - (byte*)&a, sizeof(n2_action));
            Add("n2_action.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_action.phase", (byte*)&s.phase - at, sizeof(uint));
            Add("n2_action.flags", (byte*)&s.flags - at, sizeof(uint));
            Add("n2_action.pressed", (byte*)&s.pressed - at, sizeof(int));
            Add("n2_action.number", (byte*)&s.number - at, sizeof(double));
            Add("n2_action.x", (byte*)&s.x - at, sizeof(double));
            Add("n2_action.y", (byte*)&s.y - at, sizeof(double));
        }
        {
            n2_entity s = default;
            byte* at = (byte*)&s;
            Aligned<n2_entity> a = default;
            Add("n2_entity", (byte*)&a.Value - (byte*)&a, sizeof(n2_entity));
            Add("n2_entity.slot", (byte*)&s.slot - at, sizeof(uint));
            Add("n2_entity.generation", (byte*)&s.generation - at, sizeof(uint));
        }
        {
            n2_position s = default;
            byte* at = (byte*)&s;
            Aligned<n2_position> a = default;
            Add("n2_position", (byte*)&a.Value - (byte*)&a, sizeof(n2_position));
            Add("n2_position.x", (byte*)&s.x - at, sizeof(float));
            Add("n2_position.y", (byte*)&s.y - at, sizeof(float));
            Add("n2_position.z", (byte*)&s.z - at, sizeof(float));
        }
        {
            n2_rotation s = default;
            byte* at = (byte*)&s;
            Aligned<n2_rotation> a = default;
            Add("n2_rotation", (byte*)&a.Value - (byte*)&a, sizeof(n2_rotation));
            Add("n2_rotation.x", (byte*)&s.x - at, sizeof(float));
            Add("n2_rotation.y", (byte*)&s.y - at, sizeof(float));
            Add("n2_rotation.z", (byte*)&s.z - at, sizeof(float));
            Add("n2_rotation.w", (byte*)&s.w - at, sizeof(float));
        }
        {
            n2_scale s = default;
            byte* at = (byte*)&s;
            Aligned<n2_scale> a = default;
            Add("n2_scale", (byte*)&a.Value - (byte*)&a, sizeof(n2_scale));
            Add("n2_scale.x", (byte*)&s.x - at, sizeof(float));
            Add("n2_scale.y", (byte*)&s.y - at, sizeof(float));
            Add("n2_scale.z", (byte*)&s.z - at, sizeof(float));
        }
        {
            n2_velocity s = default;
            byte* at = (byte*)&s;
            Aligned<n2_velocity> a = default;
            Add("n2_velocity", (byte*)&a.Value - (byte*)&a, sizeof(n2_velocity));
            Add("n2_velocity.x", (byte*)&s.x - at, sizeof(float));
            Add("n2_velocity.y", (byte*)&s.y - at, sizeof(float));
            Add("n2_velocity.z", (byte*)&s.z - at, sizeof(float));
        }
        {
            n2_lifetime s = default;
            byte* at = (byte*)&s;
            Aligned<n2_lifetime> a = default;
            Add("n2_lifetime", (byte*)&a.Value - (byte*)&a, sizeof(n2_lifetime));
            Add("n2_lifetime.seconds", (byte*)&s.seconds - at, sizeof(float));
        }
        {
            n2_tint s = default;
            byte* at = (byte*)&s;
            Aligned<n2_tint> a = default;
            Add("n2_tint", (byte*)&a.Value - (byte*)&a, sizeof(n2_tint));
            Add("n2_tint.r", (byte*)&s.r - at, sizeof(float));
            Add("n2_tint.g", (byte*)&s.g - at, sizeof(float));
            Add("n2_tint.b", (byte*)&s.b - at, sizeof(float));
            Add("n2_tint.a", (byte*)&s.a - at, sizeof(float));
        }
        {
            n2_parent s = default;
            byte* at = (byte*)&s;
            Aligned<n2_parent> a = default;
            Add("n2_parent", (byte*)&a.Value - (byte*)&a, sizeof(n2_parent));
            Add("n2_parent.entity", (byte*)&s.entity - at, sizeof(n2_entity));
            Add("n2_parent.position", (byte*)&s.position - at, sizeof(n2_position));
            Add("n2_parent.rotation", (byte*)&s.rotation - at, sizeof(n2_rotation));
            Add("n2_parent.scale", (byte*)&s.scale - at, sizeof(n2_scale));
        }
        {
            n2_asset_id s = default;
            byte* at = (byte*)&s;
            Aligned<n2_asset_id> a = default;
            Add("n2_asset_id", (byte*)&a.Value - (byte*)&a, sizeof(n2_asset_id));
            Add("n2_asset_id.bytes", (byte*)s.bytes - at, sizeof(byte) * 16);
        }
        {
            n2_look s = default;
            byte* at = (byte*)&s;
            Aligned<n2_look> a = default;
            Add("n2_look", (byte*)&a.Value - (byte*)&a, sizeof(n2_look));
            Add("n2_look.mesh", (byte*)&s.mesh - at, sizeof(n2_asset_id));
            Add("n2_look.materials", (byte*)&s.materials - at, sizeof(n2_look.materials_array));
        }
        {
            n2_sprite s = default;
            byte* at = (byte*)&s;
            Aligned<n2_sprite> a = default;
            Add("n2_sprite", (byte*)&a.Value - (byte*)&a, sizeof(n2_sprite));
            Add("n2_sprite.texture", (byte*)&s.texture - at, sizeof(n2_asset_id));
            Add("n2_sprite.size", (byte*)s.size - at, sizeof(float) * 2);
            Add("n2_sprite.pivot", (byte*)s.pivot - at, sizeof(float) * 2);
            Add("n2_sprite.region_offset", (byte*)s.region_offset - at, sizeof(float) * 2);
            Add("n2_sprite.region_size", (byte*)s.region_size - at, sizeof(float) * 2);
            Add("n2_sprite.sorting_order", (byte*)&s.sorting_order - at, sizeof(int));
            Add("n2_sprite.flip_x", (byte*)&s.flip_x - at, sizeof(byte));
            Add("n2_sprite.flip_y", (byte*)&s.flip_y - at, sizeof(byte));
            Add("n2_sprite.additive", (byte*)&s.additive - at, sizeof(byte));
            Add("n2_sprite.circle", (byte*)&s.circle - at, sizeof(byte));
        }
        {
            n2_networked s = default;
            byte* at = (byte*)&s;
            Aligned<n2_networked> a = default;
            Add("n2_networked", (byte*)&a.Value - (byte*)&a, sizeof(n2_networked));
            Add("n2_networked.id", (byte*)&s.id - at, sizeof(int));
            Add("n2_networked.radius", (byte*)&s.radius - at, sizeof(float));
            Add("n2_networked.priority", (byte*)&s.priority - at, sizeof(float));
            Add("n2_networked.jump", (byte*)&s.jump - at, sizeof(int));
        }
        {
            n2_body s = default;
            byte* at = (byte*)&s;
            Aligned<n2_body> a = default;
            Add("n2_body", (byte*)&a.Value - (byte*)&a, sizeof(n2_body));
            Add("n2_body.radius", (byte*)&s.radius - at, sizeof(float));
        }
        {
            n2_body_shape s = default;
            byte* at = (byte*)&s;
            Aligned<n2_body_shape> a = default;
            Add("n2_body_shape", (byte*)&a.Value - (byte*)&a, sizeof(n2_body_shape));
            Add("n2_body_shape.kind", (byte*)&s.kind - at, sizeof(int));
            Add("n2_body_shape.half_extents", (byte*)s.half_extents - at, sizeof(float) * 3);
            Add("n2_body_shape.radius", (byte*)&s.radius - at, sizeof(float));
            Add("n2_body_shape.height", (byte*)&s.height - at, sizeof(float));
            Add("n2_body_shape.offset", (byte*)s.offset - at, sizeof(float) * 3);
        }
        {
            n2_steering s = default;
            byte* at = (byte*)&s;
            Aligned<n2_steering> a = default;
            Add("n2_steering", (byte*)&a.Value - (byte*)&a, sizeof(n2_steering));
            Add("n2_steering.speed", (byte*)&s.speed - at, sizeof(float));
            Add("n2_steering.acceleration", (byte*)&s.acceleration - at, sizeof(float));
            Add("n2_steering.spacing", (byte*)&s.spacing - at, sizeof(float));
            Add("n2_steering.look_ahead", (byte*)&s.look_ahead - at, sizeof(float));
            Add("n2_steering.turn_speed", (byte*)&s.turn_speed - at, sizeof(float));
            Add("n2_steering.plane", (byte*)&s.plane - at, sizeof(int));
        }
        {
            n2_seek s = default;
            byte* at = (byte*)&s;
            Aligned<n2_seek> a = default;
            Add("n2_seek", (byte*)&a.Value - (byte*)&a, sizeof(n2_seek));
            Add("n2_seek.target", (byte*)s.target - at, sizeof(float) * 3);
            Add("n2_seek.entity", (byte*)&s.entity - at, sizeof(n2_entity));
            Add("n2_seek.slowing_distance", (byte*)&s.slowing_distance - at, sizeof(float));
            Add("n2_seek.stopping_distance", (byte*)&s.stopping_distance - at, sizeof(float));
        }
        {
            n2_flee s = default;
            byte* at = (byte*)&s;
            Aligned<n2_flee> a = default;
            Add("n2_flee", (byte*)&a.Value - (byte*)&a, sizeof(n2_flee));
            Add("n2_flee.from", (byte*)s.from - at, sizeof(float) * 3);
            Add("n2_flee.entity", (byte*)&s.entity - at, sizeof(n2_entity));
            Add("n2_flee.distance", (byte*)&s.distance - at, sizeof(float));
        }
        {
            n2_near_entity s = default;
            byte* at = (byte*)&s;
            Aligned<n2_near_entity> a = default;
            Add("n2_near_entity", (byte*)&a.Value - (byte*)&a, sizeof(n2_near_entity));
            Add("n2_near_entity.entity", (byte*)&s.entity - at, sizeof(n2_entity));
            Add("n2_near_entity.distance", (byte*)&s.distance - at, sizeof(float));
        }
        {
            n2_entity_value s = default;
            byte* at = (byte*)&s;
            Aligned<n2_entity_value> a = default;
            Add("n2_entity_value", (byte*)&a.Value - (byte*)&a, sizeof(n2_entity_value));
            Add("n2_entity_value.type", (byte*)&s.type - at, sizeof(uint));
            Add("n2_entity_value.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_entity_value.value", (byte*)&s.value - at, sizeof(void*));
        }
        {
            n2_entity_field s = default;
            byte* at = (byte*)&s;
            Aligned<n2_entity_field> a = default;
            Add("n2_entity_field", (byte*)&a.Value - (byte*)&a, sizeof(n2_entity_field));
            Add("n2_entity_field.name", (byte*)&s.name - at, sizeof(byte*));
            Add("n2_entity_field.kind", (byte*)&s.kind - at, sizeof(uint));
            Add("n2_entity_field.offset", (byte*)&s.offset - at, sizeof(uint));
        }
        {
            n2_entity_component s = default;
            byte* at = (byte*)&s;
            Aligned<n2_entity_component> a = default;
            Add("n2_entity_component", (byte*)&a.Value - (byte*)&a, sizeof(n2_entity_component));
            Add("n2_entity_component.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_entity_component.field_size", (byte*)&s.field_size - at, sizeof(uint));
            Add("n2_entity_component.name", (byte*)&s.name - at, sizeof(byte*));
            Add("n2_entity_component.size", (byte*)&s.size - at, sizeof(uint));
            Add("n2_entity_component.alignment", (byte*)&s.alignment - at, sizeof(uint));
            Add("n2_entity_component.fields", (byte*)&s.fields - at, sizeof(n2_entity_field*));
            Add("n2_entity_component.field_count", (byte*)&s.field_count - at, sizeof(uint));
            Add("n2_entity_component.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_entity_component.defaults", (byte*)&s.defaults - at, sizeof(void*));
            Add("n2_entity_component.type", (byte*)&s.type - at, sizeof(uint*));
        }
        {
            n2_entity_commands s = default;
            byte* at = (byte*)&s;
            Aligned<n2_entity_commands> a = default;
            Add("n2_entity_commands", (byte*)&a.Value - (byte*)&a, sizeof(n2_entity_commands));
            Add("n2_entity_commands.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_entity_commands.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_entity_commands.create", (byte*)&s.create - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_entity_value*, uint, uint, int>));
            Add("n2_entity_commands.destroy", (byte*)&s.destroy - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_entity, int>));
            Add("n2_entity_commands.set", (byte*)&s.set - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_entity, uint, void*, int>));
            Add("n2_entity_commands.remove", (byte*)&s.remove - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_entity, uint, int>));
        }
        {
            n2_chunk s = default;
            byte* at = (byte*)&s;
            Aligned<n2_chunk> a = default;
            Add("n2_chunk", (byte*)&a.Value - (byte*)&a, sizeof(n2_chunk));
            Add("n2_chunk.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_chunk.count", (byte*)&s.count - at, sizeof(uint));
            Add("n2_chunk.entities", (byte*)&s.entities - at, sizeof(n2_entity*));
            Add("n2_chunk.columns", (byte*)&s.columns - at, sizeof(void**));
            Add("n2_chunk.delta_time", (byte*)&s.delta_time - at, sizeof(double));
            Add("n2_chunk.worker", (byte*)&s.worker - at, sizeof(uint));
            Add("n2_chunk.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_chunk.commands", (byte*)&s.commands - at, sizeof(n2_entity_commands*));
            Add("n2_chunk.commands_context", (byte*)&s.commands_context - at, sizeof(void*));
        }
        {
            n2_system s = default;
            byte* at = (byte*)&s;
            Aligned<n2_system> a = default;
            Add("n2_system", (byte*)&a.Value - (byte*)&a, sizeof(n2_system));
            Add("n2_system.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_system.flags", (byte*)&s.flags - at, sizeof(uint));
            Add("n2_system.name", (byte*)&s.name - at, sizeof(byte*));
            Add("n2_system.stage", (byte*)&s.stage - at, sizeof(uint));
            Add("n2_system.order", (byte*)&s.order - at, sizeof(int));
            Add("n2_system.writes", (byte*)&s.writes - at, sizeof(byte**));
            Add("n2_system.reads", (byte*)&s.reads - at, sizeof(byte**));
            Add("n2_system.without", (byte*)&s.without - at, sizeof(byte**));
            Add("n2_system.write_count", (byte*)&s.write_count - at, sizeof(uint));
            Add("n2_system.read_count", (byte*)&s.read_count - at, sizeof(uint));
            Add("n2_system.without_count", (byte*)&s.without_count - at, sizeof(uint));
            Add("n2_system.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_system.update", (byte*)&s.update - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_chunk*, byte*, uint, int>));
            Add("n2_system.user", (byte*)&s.user - at, sizeof(void*));
        }
        {
            n2_world s = default;
            byte* at = (byte*)&s;
            Aligned<n2_world> a = default;
            Add("n2_world", (byte*)&a.Value - (byte*)&a, sizeof(n2_world));
            Add("n2_world.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_world.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_world.context", (byte*)&s.context - at, sizeof(void*));
            Add("n2_world.get_name", (byte*)&s.get_name - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, uint*, int>));
            Add("n2_world.get_tag", (byte*)&s.get_tag - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, uint*, int>));
            Add("n2_world.get_active", (byte*)&s.get_active - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int*, int*, int>));
            Add("n2_world.set_active", (byte*)&s.set_active - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int, int>));
            Add("n2_world.get_parent", (byte*)&s.get_parent - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, ulong*, int>));
            Add("n2_world.get_child_count", (byte*)&s.get_child_count - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint*, int>));
            Add("n2_world.get_child", (byte*)&s.get_child - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, ulong*, int>));
            Add("n2_world.find_child", (byte*)&s.find_child - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, int, ulong*, int>));
            Add("n2_world.find_object", (byte*)&s.find_object - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int>));
            Add("n2_world.find_object_with_tag", (byte*)&s.find_object_with_tag - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int>));
            Add("n2_world.destroy", (byte*)&s.destroy - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int>));
            Add("n2_world.get_position", (byte*)&s.get_position - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int>));
            Add("n2_world.set_position", (byte*)&s.set_position - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int>));
            Add("n2_world.get_rotation", (byte*)&s.get_rotation - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int>));
            Add("n2_world.set_rotation", (byte*)&s.set_rotation - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int>));
            Add("n2_world.get_scale", (byte*)&s.get_scale - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int>));
            Add("n2_world.set_scale", (byte*)&s.set_scale - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, int>));
            Add("n2_world.find_component", (byte*)&s.find_component - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int>));
            Add("n2_world.get_field", (byte*)&s.get_field - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint*, n2_field_value*, int>));
            Add("n2_world.set_field", (byte*)&s.set_field - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, n2_field_value*, int>));
            Add("n2_world.get_component_at", (byte*)&s.get_component_at - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, ulong*, int>));
            Add("n2_world.get_component_type", (byte*)&s.get_component_type - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, uint*, int>));
            Add("n2_world.get_component_object", (byte*)&s.get_component_object - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, ulong*, int>));
            Add("n2_world.get_component_active", (byte*)&s.get_component_active - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int*, int>));
            Add("n2_world.set_component_active", (byte*)&s.set_component_active - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int, int>));
            Add("n2_world.get_field_option", (byte*)&s.get_field_option - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, uint, byte*, uint, uint*, int>));
            Add("n2_world.add_component", (byte*)&s.add_component - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, ulong*, int>));
            Add("n2_world.create_object", (byte*)&s.create_object - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, ulong, byte*, ulong*, int>));
            Add("n2_world.instantiate_prefab", (byte*)&s.instantiate_prefab - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, ulong, byte*, double*, double*, ulong*, int>));
            Add("n2_world.set_parent", (byte*)&s.set_parent - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, ulong, int, int>));
            Add("n2_world.set_name", (byte*)&s.set_name - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, int>));
            Add("n2_world.set_tag", (byte*)&s.set_tag - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, int>));
            Add("n2_world.get_layer", (byte*)&s.get_layer - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int*, int>));
            Add("n2_world.set_layer", (byte*)&s.set_layer - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int, int, int>));
            Add("n2_world.push_body", (byte*)&s.push_body - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, uint, double*, int>));
            Add("n2_world.get_velocity", (byte*)&s.get_velocity - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, double*, int>));
            Add("n2_world.set_velocity", (byte*)&s.set_velocity - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, double*, int>));
            Add("n2_world.cast", (byte*)&s.cast - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_query*, n2_hit*, uint, uint*, int>));
            Add("n2_world.overlap", (byte*)&s.overlap - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_query*, n2_hit*, uint, uint*, int>));
            Add("n2_world.get_layer_mask", (byte*)&s.get_layer_mask - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, uint*, int>));
            Add("n2_world.get_action", (byte*)&s.get_action - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, byte*, n2_action*, int>));
            Add("n2_world.create_entities", (byte*)&s.create_entities - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, n2_entity_value*, uint, uint, n2_entity*, int>));
            Add("n2_world.destroy_entity", (byte*)&s.destroy_entity - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, int>));
            Add("n2_world.get_entity_value", (byte*)&s.get_entity_value - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, uint, void*, int>));
            Add("n2_world.set_entity_value", (byte*)&s.set_entity_value - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, uint, void*, int>));
            Add("n2_world.remove_entity_value", (byte*)&s.remove_entity_value - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, n2_entity, uint, int>));
            Add("n2_world.count_entities", (byte*)&s.count_entities - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint*, uint, ulong*, int>));
            Add("n2_world.crowd_spawn", (byte*)&s.crowd_spawn - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, double*, uint*, int>));
            Add("n2_world.crowd_clear", (byte*)&s.crowd_clear - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, int>));
            Add("n2_world.crowd_count", (byte*)&s.crowd_count - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, ulong*, int>));
            Add("n2_world.crowd_set_value", (byte*)&s.crowd_set_value - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint, void*, int>));
            Add("n2_world.find_asset", (byte*)&s.find_asset - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, n2_asset_id*, int>));
            Add("n2_world.find_entities", (byte*)&s.find_entities - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, uint*, uint, n2_entity*, ulong, ulong*, int>));
            Add("n2_world.spawn_entities", (byte*)&s.spawn_entities - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, byte*, n2_entity_value*, uint, uint, n2_entity*, int>));
            Add("n2_world.find_entities_near", (byte*)&s.find_entities_near - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, double*, double, uint*, uint, n2_near_entity*, ulong, ulong*, int>));
            Add("n2_world.raycast_entities", (byte*)&s.raycast_entities - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong, double*, double*, double, uint*, uint, n2_entity*, double*, double*, int>));
        }
        {
            n2_component_call s = default;
            byte* at = (byte*)&s;
            Aligned<n2_component_call> a = default;
            Add("n2_component_call", (byte*)&a.Value - (byte*)&a, sizeof(n2_component_call));
            Add("n2_component_call.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_component_call.field_count", (byte*)&s.field_count - at, sizeof(uint));
            Add("n2_component_call.fields", (byte*)&s.fields - at, sizeof(n2_field_value*));
            Add("n2_component_call.user", (byte*)&s.user - at, sizeof(void*));
            Add("n2_component_call.delta_time", (byte*)&s.delta_time - at, sizeof(double));
            Add("n2_component_call.self", (byte*)&s.self - at, sizeof(ulong));
            Add("n2_component_call.world", (byte*)&s.world - at, sizeof(n2_world*));
        }
        {
            n2_contact s = default;
            byte* at = (byte*)&s;
            Aligned<n2_contact> a = default;
            Add("n2_contact", (byte*)&a.Value - (byte*)&a, sizeof(n2_contact));
            Add("n2_contact.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_contact.point_count", (byte*)&s.point_count - at, sizeof(uint));
            Add("n2_contact.other", (byte*)&s.other - at, sizeof(ulong));
            Add("n2_contact.point", (byte*)s.point - at, sizeof(double) * 3);
            Add("n2_contact.normal", (byte*)s.normal - at, sizeof(double) * 3);
            Add("n2_contact.relative_velocity", (byte*)s.relative_velocity - at, sizeof(double) * 3);
        }
        {
            n2_component s = default;
            byte* at = (byte*)&s;
            Aligned<n2_component> a = default;
            Add("n2_component", (byte*)&a.Value - (byte*)&a, sizeof(n2_component));
            Add("n2_component.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_component.field_size", (byte*)&s.field_size - at, sizeof(uint));
            Add("n2_component.name", (byte*)&s.name - at, sizeof(byte*));
            Add("n2_component.fields", (byte*)&s.fields - at, sizeof(n2_field*));
            Add("n2_component.field_count", (byte*)&s.field_count - at, sizeof(uint));
            Add("n2_component.flags", (byte*)&s.flags - at, sizeof(uint));
            Add("n2_component.user", (byte*)&s.user - at, sizeof(void*));
            Add("n2_component.create_instance", (byte*)&s.create_instance - at, sizeof(delegate* unmanaged[Cdecl]<void*, void*>));
            Add("n2_component.free_instance", (byte*)&s.free_instance - at, sizeof(delegate* unmanaged[Cdecl]<void*, void*, void>));
            Add("n2_component.on_attach", (byte*)&s.on_attach - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_enable", (byte*)&s.on_enable - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_update", (byte*)&s.on_update - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_fixed_update", (byte*)&s.on_fixed_update - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_late_update", (byte*)&s.on_late_update - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_disable", (byte*)&s.on_disable - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_destroy", (byte*)&s.on_destroy - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_collision_enter", (byte*)&s.on_collision_enter - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_collision_stay", (byte*)&s.on_collision_stay - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_collision_exit", (byte*)&s.on_collision_exit - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_trigger_enter", (byte*)&s.on_trigger_enter - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_trigger_stay", (byte*)&s.on_trigger_stay - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_trigger_exit", (byte*)&s.on_trigger_exit - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_collision_enter_2d", (byte*)&s.on_collision_enter_2d - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_collision_stay_2d", (byte*)&s.on_collision_stay_2d - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_collision_exit_2d", (byte*)&s.on_collision_exit_2d - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_trigger_enter_2d", (byte*)&s.on_trigger_enter_2d - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_trigger_stay_2d", (byte*)&s.on_trigger_stay_2d - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_trigger_exit_2d", (byte*)&s.on_trigger_exit_2d - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, n2_contact*, byte*, uint, int>));
            Add("n2_component.on_mouse_enter", (byte*)&s.on_mouse_enter - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_mouse_exit", (byte*)&s.on_mouse_exit - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_mouse_down", (byte*)&s.on_mouse_down - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_mouse_up", (byte*)&s.on_mouse_up - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.on_mouse_up_as_button", (byte*)&s.on_mouse_up_as_button - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component_call*, byte*, uint, int>));
            Add("n2_component.save_instance", (byte*)&s.save_instance - at, sizeof(delegate* unmanaged[Cdecl]<void*, void*, delegate* unmanaged[Cdecl]<void*, void*, ulong, int>, void*, byte*, uint, int>));
            Add("n2_component.load_instance", (byte*)&s.load_instance - at, sizeof(delegate* unmanaged[Cdecl]<void*, void*, void*, ulong, byte*, uint, int>));
            Add("n2_component.hash_instance", (byte*)&s.hash_instance - at, sizeof(delegate* unmanaged[Cdecl]<void*, void*, ulong*, byte*, uint, int>));
        }
        {
            n2_state_hooks s = default;
            byte* at = (byte*)&s;
            Aligned<n2_state_hooks> a = default;
            Add("n2_state_hooks", (byte*)&a.Value - (byte*)&a, sizeof(n2_state_hooks));
            Add("n2_state_hooks.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_state_hooks.reserved", (byte*)&s.reserved - at, sizeof(uint));
            Add("n2_state_hooks.user", (byte*)&s.user - at, sizeof(void*));
            Add("n2_state_hooks.save", (byte*)&s.save - at, sizeof(delegate* unmanaged[Cdecl]<void*, delegate* unmanaged[Cdecl]<void*, void*, ulong, int>, void*, byte*, uint, int>));
            Add("n2_state_hooks.load", (byte*)&s.load - at, sizeof(delegate* unmanaged[Cdecl]<void*, void*, ulong, byte*, uint, int>));
            Add("n2_state_hooks.hash", (byte*)&s.hash - at, sizeof(delegate* unmanaged[Cdecl]<void*, ulong*, byte*, uint, int>));
        }
        {
            n2_platform s = default;
            byte* at = (byte*)&s;
            Aligned<n2_platform> a = default;
            Add("n2_platform", (byte*)&a.Value - (byte*)&a, sizeof(n2_platform));
            Add("n2_platform.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_platform.kind", (byte*)&s.kind - at, sizeof(uint));
            Add("n2_platform.java_vm", (byte*)&s.java_vm - at, sizeof(void*));
            Add("n2_platform.activity", (byte*)&s.activity - at, sizeof(void*));
            Add("n2_platform.window", (byte*)&s.window - at, sizeof(void*));
            Add("n2_platform.view_controller", (byte*)&s.view_controller - at, sizeof(void*));
        }
        {
            n2_host s = default;
            byte* at = (byte*)&s;
            Aligned<n2_host> a = default;
            Add("n2_host", (byte*)&a.Value - (byte*)&a, sizeof(n2_host));
            Add("n2_host.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_host.abi", (byte*)&s.abi - at, sizeof(uint));
            Add("n2_host.context", (byte*)&s.context - at, sizeof(void*));
            Add("n2_host.log", (byte*)&s.log - at, sizeof(delegate* unmanaged[Cdecl]<void*, int, byte*, void>));
            Add("n2_host.register_function", (byte*)&s.register_function - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, delegate* unmanaged[Cdecl]<void*, n2_value*, uint, n2_value*, byte*, uint, int>, void*, int>));
            Add("n2_host.register_component", (byte*)&s.register_component - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_component*, int>));
            Add("n2_host.register_state", (byte*)&s.register_state - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_state_hooks*, int>));
            Add("n2_host.engine_features", (byte*)&s.engine_features - at, sizeof(ulong));
            Add("n2_host.register_entity_component", (byte*)&s.register_entity_component - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_entity_component*, int>));
            Add("n2_host.register_system", (byte*)&s.register_system - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_system*, int>));
            Add("n2_host.find_entity_type", (byte*)&s.find_entity_type - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, uint>));
            Add("n2_host.get_setting", (byte*)&s.get_setting - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, byte*>));
            Add("n2_host.post_event", (byte*)&s.post_event - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, void*, uint, int>));
            Add("n2_host.get_platform", (byte*)&s.get_platform - at, sizeof(delegate* unmanaged[Cdecl]<void*, n2_platform*, int>));
            Add("n2_host.profile_name", (byte*)&s.profile_name - at, sizeof(delegate* unmanaged[Cdecl]<void*, byte*, uint>));
            Add("n2_host.profile_begin", (byte*)&s.profile_begin - at, sizeof(delegate* unmanaged[Cdecl]<void*, uint, void>));
            Add("n2_host.profile_end", (byte*)&s.profile_end - at, sizeof(delegate* unmanaged[Cdecl]<void*, void>));
            Add("n2_host.profile_counter", (byte*)&s.profile_counter - at, sizeof(delegate* unmanaged[Cdecl]<void*, uint, double, void>));
        }
        {
            n2_plugin_info s = default;
            byte* at = (byte*)&s;
            Aligned<n2_plugin_info> a = default;
            Add("n2_plugin_info", (byte*)&a.Value - (byte*)&a, sizeof(n2_plugin_info));
            Add("n2_plugin_info.struct_size", (byte*)&s.struct_size - at, sizeof(uint));
            Add("n2_plugin_info.abi", (byte*)&s.abi - at, sizeof(uint));
            Add("n2_plugin_info.name", (byte*)&s.name - at, sizeof(byte*));
            Add("n2_plugin_info.version", (byte*)&s.version - at, sizeof(byte*));
        }
    }
}
