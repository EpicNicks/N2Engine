#!/usr/bin/env python3
"""Cuts skeleton_minion.glb, the rigged test model, out of the original file.

    python cut_skeleton_minion.py Skeleton_Minion.glb [skeleton_minion.glb]

The original is addons/kaykit_character_pack_skeletons/Characters/gltf/Skeleton_Minion.glb of "KayKit Character Pack: Skeletons
(1.0)" by Kay Lousberg (www.kaylousberg.com), CC0: https://github.com/KayKit-Game-Assets/KayKit-Character-Pack-Skeletons-1.0
(commit 15b62b9bad122f72926c10fb14d622c73819fa54). Of its 95 animations only CLIPS stay. Meshes, skin, nodes, materials and the texture stay as they are; accessors with the same bytes are stored once.
Needs only Python's standard library.
"""
import hashlib
import json
import os
import struct
import sys

SOURCE_SHA256 = "6ffc003f895bed0b074791e0e490846210a2e2f8fc7da300aba53cc185f95968"
CLIPS = ("Idle", "Walking_A", "1H_Melee_Attack_Chop")


def read_glb(data):
    magic, version, _ = struct.unpack_from("<4sII", data)
    assert magic == b"glTF" and version == 2, "not a glTF 2.0 binary"
    size, kind = struct.unpack_from("<I4s", data, 12)
    assert kind == b"JSON"
    document = json.loads(data[20:20 + size])
    start = 20 + size
    size, kind = struct.unpack_from("<I4s", data, start)
    assert kind == b"BIN\0"
    return document, data[start + 8:start + 8 + size]


def write_glb(document, binary):
    text = json.dumps(document, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    binary += b"\0" * (-len(binary) % 4)
    total = 12 + 8 + len(text) + 8 + len(binary)
    return (struct.pack("<4sII", b"glTF", 2, total) + struct.pack("<I4s", len(text), b"JSON") + text
            + struct.pack("<I4s", len(binary), b"BIN\0") + binary)


def cut(document, binary):
    kept = [a for a in document["animations"] if a["name"] in CLIPS]
    assert len(kept) == len(CLIPS), "a clip is missing"
    document["animations"] = kept

    old_views, old_accessors = document["bufferViews"], document["accessors"]
    views, accessors, out = [], [], bytearray()
    view_at, accessor_at = {}, {}

    def view(index):
        entry = dict(old_views[index])
        start = entry.pop("byteOffset", 0)
        data = binary[start:start + entry["byteLength"]]
        key = (data, json.dumps(entry, sort_keys=True))
        if key not in view_at:
            out.extend(b"\0" * (-len(out) % 4))
            entry["byteOffset"] = len(out)
            out.extend(data)
            view_at[key] = len(views)
            views.append(entry)
        return view_at[key]

    def accessor(index):
        entry = dict(old_accessors[index])
        assert "sparse" not in entry
        entry["bufferView"] = view(entry["bufferView"])
        key = json.dumps(entry, sort_keys=True)
        if key not in accessor_at:
            accessor_at[key] = len(accessors)
            accessors.append(entry)
        return accessor_at[key]

    for mesh in document["meshes"]:
        for primitive in mesh["primitives"]:
            primitive["attributes"] = {name: accessor(i) for name, i in primitive["attributes"].items()}
            primitive["indices"] = accessor(primitive["indices"])
    for skin in document["skins"]:
        skin["inverseBindMatrices"] = accessor(skin["inverseBindMatrices"])
    for image in document["images"]:
        image["bufferView"] = view(image["bufferView"])
    for animation in kept:
        for sampler in animation["samplers"]:
            sampler["input"], sampler["output"] = accessor(sampler["input"]), accessor(sampler["output"])

    document["bufferViews"], document["accessors"] = views, accessors
    document["buffers"] = [{"byteLength": len(out)}]
    document["asset"]["copyright"] = "Kay Lousberg (www.kaylousberg.com), CC0 1.0"
    return document, bytes(out)


def main():
    if len(sys.argv) not in (2, 3):
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as file:
        data = file.read()
    if hashlib.sha256(data).hexdigest() != SOURCE_SHA256:
        sys.exit("not the file the test model was cut from")
    target = sys.argv[2] if len(sys.argv) == 3 else os.path.join(os.path.dirname(os.path.abspath(__file__)), "skeleton_minion.glb")
    with open(target, "wb") as file:
        file.write(write_glb(*cut(*read_glb(data))))
    print(target, os.path.getsize(target), "bytes")


if __name__ == "__main__":
    main()
