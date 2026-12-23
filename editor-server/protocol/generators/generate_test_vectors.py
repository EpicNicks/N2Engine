#!/usr/bin/env python3
# editor-server/protocol/generators/generate_test_vectors.py
#
# Writes the golden vectors: for every request with fields and every response, deterministic sample field values and
# the payload bytes protocol.json says they encode to, from an encoder written here, independently of the server's
# hand-written C++ codecs and the generated TypeScript ones. The C++ tests decode each request payload with the
# server's deserializer and build each response with the server's builder; the TypeScript tests encode and decode
# every vector with the generated codecs. Agreeing with these bytes keeps the three implementations in step.
#
# Sample values come from each field's type and position, so a new command gets vectors without editing this script.
# Strings are non-ASCII (their byte count differs from their length), int32s negative, floats exact in float32, and
# the uint32 0x12345678 + n shows the byte order.
#
# Usage: generate_test_vectors.py [--out <path>] [--protocol <protocol.json>]   (default: editor-server/protocol/test-vectors.json)

import argparse
import json
import struct
from pathlib import Path

import sys

# Importing protocol_spec would otherwise leave a __pycache__ folder in the source tree
sys.dont_write_bytecode = True
import protocol_spec  # noqa: E402

PROTOCOL_PATH = protocol_spec.PROTOCOL_PATH
OUTPUT_PATH = Path(__file__).parent.parent / "test-vectors.json"

# The array length of every sample array
ARRAY_LENGTH = 2

# Extra response vectors for a response whose layout has a second shape, or whose json field has a shape worth pinning:
# (response, the sample fields to replace).
# FrameUpdate with modified false carries no pixels (the "not modified" answer, 13 bytes of payload).
# LuaFields with a PrefabRef field (since 1.25.0): the schema GetLuaFields answers for a script that declares
# `enemy = { type = "Prefab" }` once the field names res://prefabs/enemy.prefab. editor_project_tests checks that the host
# answers exactly this schema (EditorLuaDeclarationTest.TheSchemaOfAPrefabFieldIsTheGoldenVector).
LUA_FIELDS_PREFAB_SCHEMA = {
    "typeName": "LuaComponent",
    "singleton": False,
    "fields": [
        {"name": "scriptUUID", "displayName": "Script", "kind": "AssetRef", "typeName": "LuaScript",
         "hidden": False, "readOnly": False, "assetType": "LuaScript"},
        {"name": "enemy", "displayName": "Enemy", "kind": "PrefabRef", "typeName": "Prefab",
         "hidden": False, "readOnly": False, "assetType": "Prefab", "assetPath": "res://prefabs/enemy.prefab",
         "container": "scriptData"},
    ],
}
# EngineStats of a play host (since 1.28.0) with every block: what GetEngineStats answers after a frame and a RenderFrame, on
# a host with a physics backend and a platform memory query. editor_project_tests checks that a play host's answer has no
# other block and, in each block it has, these keys (EditorEngineStatsTest.APlayHostsAnswerHasTheShapeOfTheGoldenVector).
ENGINE_STATS_PLAY_HOST = {
    "host": {"kind": "play", "state": "Playing", "renderer": "OpenGL", "timersEnabled": True, "timeScale": 1},
    "frame": 18234,
    "frames": [
        {"frame": 18234, "intervalMs": 16.75, "tickMs": 2.125, "fixedMs": 0.875, "fixedTicks": 1, "physicsMs": 0.5,
         "updateMs": 0.75, "audioMs": 0.125, "renderMs": 0, "commandsMs": 4.25, "renderRequestMs": 3.125,
         "readbackMs": 0.75},
    ],
    "summary": {"windowFrames": 240, "fps": 59.75, "tickMs": {"avg": 2, "p95": 3.5, "max": 9.25}},
    "render": {"counters": True, "drawCalls": 412, "triangles": 183220, "vertices": 120004, "framesRendered": 5120,
               "width": 1280, "height": 720},
    "scene": {"objects": 1530, "activeObjects": 1490, "components": 4120, "luaComponents": 61},
    "lua": {"memoryBytes": 3145728, "memoryCapBytes": 268435456},
    "physics": {"backend": "physx", "bodies": 820, "staticBodies": 400, "activeBodies": 37},
    "process": {"workingSetBytes": 412000000, "peakWorkingSetBytes": 430000000},
}
RESPONSE_VARIANTS = [
    ("FrameUpdate", {"modified": False, "pixels": ""}),
    ("LuaFields", {"schema": LUA_FIELDS_PREFAB_SCHEMA}),
    ("EngineStats", {"stats": ENGINE_STATS_PLAY_HOST}),
]


def json_text(value) -> str:
    """Canonical JSON text: compact, keys sorted (as nlohmann::json writes them), UTF-8 rather than \\u escapes"""
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"), sort_keys=True)


def sample_shape(shape: str, protocol: dict, label: str, index: int, within: tuple[str, ...] = ()):
    element, depth = protocol_spec.split_json_shape(shape)
    if depth > 0:
        inner = element + "[]" * (depth - 1)
        return [sample_shape(inner, protocol, label, index + i, within) for i in range(ARRAY_LENGTH)]
    if element == "string":
        return f"{label} {index} ✓"
    if element == "number":
        return 2.5 + index
    if element == "bool":
        return index % 2 == 0
    if element == "json":
        return {"list": [index, "two ✓", True, None], "nested": {"value": 1.5}}
    shape_fields = protocol["jsonTypes"][element]
    value = {}
    for offset, (key, inner) in enumerate(shape_fields.items()):
        name, optional = protocol_spec.json_key(key)
        # A shape that can hold itself (DecisionInfo) does so in an optional key: the sample ends there
        if optional and protocol_spec.split_json_shape(inner)[0] in (*within, element):
            continue
        value[name] = sample_shape(inner, protocol, name, index + offset, (*within, element))
    return dict(sorted(value.items()))


def sample(raw: str, protocol: dict, label: str, index: int):
    """A deterministic value for a field of type raw; index varies it by position"""
    field_type = protocol_spec.parse_type(raw, protocol)
    if field_type.kind == "array":
        return [sample(field_type.base, protocol, label, index + i) for i in range(ARRAY_LENGTH)]
    if field_type.kind == "struct":
        fields = protocol["types"][field_type.base]
        return {name: sample(inner, protocol, name, index + offset)
                for offset, (name, inner) in enumerate(fields.items())}
    if field_type.kind == "json":
        return sample_shape(field_type.json_shape or "json", protocol, label, index)
    base = field_type.base
    if base == "uint8":
        return 0x80 + index
    if base == "uint32":
        return 0x12345678 + index
    if base == "int32":
        return -123456 - index
    if base == "float32":
        # Multiples of 0.25 are exact in float32
        return (1.25 + 0.25 * index) * (-1 if index % 2 else 1)
    if base == "bool":
        return index % 2 == 0
    if base == "string":
        return f"{label} {index} ✓ é"
    if base == "bytes":
        return bytes((index + i * 37) % 256 for i in range(8)).hex()
    if base == "mat4":
        return [(i + 1) * 0.5 * (-1 if i % 3 == 0 else 1) for i in range(16)]
    raise ValueError(f"no sample for {raw}")


def sample_fields(fields: dict, protocol: dict) -> dict:
    counts = protocol_spec.array_count_fields(fields, protocol)
    values = {name: sample(raw, protocol, name, index) for index, (name, raw) in enumerate(fields.items())}
    for count, array in counts.items():
        values[count] = len(values[array])
    return values


def encode(raw: str, value, protocol: dict) -> bytes:
    field_type = protocol_spec.parse_type(raw, protocol)
    if field_type.kind == "array":
        return b"".join(encode(field_type.base, element, protocol) for element in value)
    if field_type.kind == "struct":
        return b"".join(encode(inner, value[name], protocol) for name, inner in protocol["types"][field_type.base].items())
    if field_type.kind == "json":
        return encode("string", json_text(value), protocol)
    base = field_type.base
    if base == "uint8":
        return struct.pack("<B", value)
    if base == "uint32":
        return struct.pack("<I", value)
    if base == "int32":
        return struct.pack("<i", value)
    if base == "float32":
        return struct.pack("<f", value)
    if base == "bool":
        return struct.pack("<B", 1 if value else 0)
    if base == "string":
        data = value.encode("utf-8")
        return struct.pack("<I", len(data)) + data
    if base == "bytes":
        return bytes.fromhex(value)
    if base == "mat4":
        return struct.pack("<16f", *value)
    raise ValueError(f"can't encode {raw}")


def encode_fields(fields: dict, values: dict, protocol: dict) -> bytes:
    return b"".join(encode(raw, values[name], protocol) for name, raw in fields.items())


def build(protocol: dict) -> dict:
    requests = []
    for name, request in protocol_spec.commands_with_requests(protocol):
        values = sample_fields(request, protocol)
        requests.append({
            "command": name,
            "id": protocol["commands"][name]["id"],
            "fields": values,
            "payload": encode_fields(request, values, protocol).hex(),
        })

    responses = []
    for name, response_id, fields in protocol_spec.responses(protocol):
        if name == "Ok":
            values, payload = {}, b""
        elif name == "Error":
            # The documented special case: the message's raw UTF-8 bytes, no length prefix
            values = {"message": "Something failed ✓ é"}
            payload = values["message"].encode("utf-8")
        else:
            values = sample_fields(fields, protocol)
            payload = encode_fields(fields, values, protocol)
        responses.append({
            "response": name,
            "id": protocol["responses"][name],
            "fields": values,
            "payload": payload.hex(),
        })

    variants = []
    declared = {name: fields for name, _, fields in protocol_spec.responses(protocol)}
    for name, overrides in RESPONSE_VARIANTS:
        if name not in declared:
            continue
        values = sample_fields(declared[name], protocol)
        values.update(overrides)
        variants.append({
            "response": name,
            "id": protocol["responses"][name],
            "fields": values,
            "payload": encode_fields(declared[name], values, protocol).hex(),
        })

    # The payload of a peer from before the optional trailing fields (protocol.json's optionalTrailing): it ends before
    # them, and a reader decodes them as the zero default (false, 0, the empty string or a zero vec3)
    short_payloads = []
    messages = [("request", name, request, f"{name}Request")
                for name, request in protocol_spec.commands_with_requests(protocol)]
    messages += [("response", name, fields, f"{name}Response")
                 for name, _, fields in protocol_spec.responses(protocol) if fields]
    for kind, name, fields, message in messages:
        optional = protocol_spec.optional_trailing(protocol, message)
        if not optional:
            continue
        # One vector per older minor version: the payload ends before the last `count` optional fields, so a peer that
        # knows only some of them (a 1.11 client sends errorCodes, not user) is covered too
        for count in range(len(optional), 0, -1):
            omitted = optional[len(optional) - count:]
            values = sample_fields(fields, protocol)
            for field in omitted:
                values[field] = protocol_spec.optional_default(fields[field])
            known = {field: raw for field, raw in fields.items() if field not in omitted}
            short_payloads.append({
                kind: name,
                "id": protocol["commands"][name]["id"] if kind == "request" else protocol["responses"][name],
                "omitted": omitted,
                "fields": values,
                "payload": encode_fields(known, values, protocol).hex(),
            })

    return {
        "description": "Golden vectors, generated from protocol.json by generators/generate_test_vectors.py - do not edit. "
                       "payload is the hex of the payload (no frame header) that fields encode to. "
                       "bytes fields are hex strings, mat4 16 numbers (column-major), json fields their parsed value "
                       "(encoded as compact JSON with sorted keys only so this file is deterministic: compare json "
                       "fields as parsed values, never as bytes); Error's payload is its message's raw UTF-8 bytes. "
                       "shortPayloads are what a peer from before a message's optional trailing fields sends: the "
                       "payload ends before the omitted fields (the last one to all of the message's optional ones) and "
                       "fields holds what a reader decodes (the omitted ones at their zero defaults: false, 0, the "
                       "empty string or a vec3 of zeros).",
        "protocolVersion": protocol["version"],
        "requests": requests,
        "responses": responses,
        "responseVariants": variants,
        "shortPayloads": short_payloads,
    }


def generate(output_path=None, protocol_path=None):
    output_path = Path(output_path) if output_path else OUTPUT_PATH
    protocol = protocol_spec.load(Path(protocol_path) if protocol_path else PROTOCOL_PATH)
    content = json.dumps(build(protocol), indent=2, ensure_ascii=False) + "\n"
    protocol_spec.write_if_changed(output_path, content)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Generate the protocol's golden vectors from protocol.json")
    parser.add_argument("--out", type=Path, help=f"output file (default: {OUTPUT_PATH})")
    parser.add_argument("--protocol", type=Path, help=f"the spec to read (default: {PROTOCOL_PATH})")
    args = parser.parse_args(argv)
    generate(args.out, args.protocol)


if __name__ == "__main__":
    main()
