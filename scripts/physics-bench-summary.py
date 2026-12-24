#!/usr/bin/env python3
"""Turns the "[BENCH]" lines of tests/engine/physics/PhysicsBackendBenchTests.cpp (issue #381 item 7) and of
tests/engine/particles/ParticleCollisionBenchTests.cpp (issue #478), tests/engine/sceneManagement/SceneBenchTests.cpp and
tests/engine/ecs/EntitiesBenchTests.cpp (issue #563), tests/engine/animation/SkinnedMeshTests.cpp and
tests/engine/scripting/LuaCallbackTests.cpp (issue #604) into Markdown tables.

Usage: physics-bench-summary.py --leg NAME LOG [LOG ...]

Reads every log, keeps the lines that start with "[BENCH]" (key=value pairs), prints the tables and appends them to the
file $GITHUB_STEP_SUMMARY names, when it is set. Timings from shared CI runners are noise: the tables are for reading and
comparing legs, nothing here judges a number. Exit 1 only when no "[BENCH]" line was found (the bench did not run).
Standard library only.
"""

import argparse
import os
import sys


def parse(line):
    """{key: value} of one "[BENCH] k=v k=v" line, or None."""
    text = line.strip()
    marker = text.find("[BENCH]")
    if marker < 0:
        return None
    fields = {}
    for part in text[marker + len("[BENCH]"):].split():
        if "=" in part:
            key, value = part.split("=", 1)
            fields[key] = value
    return fields if "kind" in fields else None


def table(rows, columns):
    lines = ["| " + " | ".join(title for title, _ in columns) + " |",
             "|" + "|".join("---:" if index > 1 else "---" for index in range(len(columns))) + "|"]
    for row in rows:
        lines.append("| " + " | ".join(row.get(key, "") for _, key in columns) + " |")
    return lines


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--leg", required=True)
    parser.add_argument("logs", nargs="+")
    args = parser.parse_args(argv)

    rows = []
    for path in args.logs:
        try:
            with open(path, "r", encoding="utf-8", errors="replace") as handle:
                for line in handle:
                    fields = parse(line)
                    if fields is not None:
                        rows.append(fields)
        except OSError as error:
            print("cannot read %s: %s" % (path, error))

    out = ["### Physics bench (%s)" % args.leg, "",
           "One run on a shared runner, both backends single-threaded (physics.deterministic) except in the worker table. "
           "Microseconds; read as an order of magnitude, compare legs and backends, not runs.", ""]
    steps = [row for row in rows if row.get("kind") == "step"]
    snapshots = [row for row in rows if row.get("kind") == "snapshot"]
    rays = [row for row in rows if row.get("kind") == "raycast"]
    if steps:
        out.append("**Step** (median and worst of 300 ticks after 120 warm-up ticks)")
        out.append("")
        out += table(steps, [("backend", "backend"), ("scene", "scene"), ("bodies", "bodies"), ("joints", "joints"),
                             ("median", "median_us"), ("worst", "worst_us"), ("skipped", "skipped")])
        out.append("")
    if snapshots:
        out.append("**Jolt snapshot** (medians of 200 repeats, after the step measurement)")
        out.append("")
        out += table(snapshots, [("backend", "backend"), ("scene", "scene"), ("bodies", "bodies"), ("joints", "joints"),
                                 ("bytes", "bytes"), ("SaveState", "save_median_us"), ("RestoreState", "restore_median_us"),
                                 ("HashState", "hash_median_us")])
        out.append("")
    if rays:
        out.append("**Raycasts** (one batch, median of 5 batches)")
        out.append("")
        out += table(rays, [("backend", "backend"), ("scene", "scene"), ("bodies", "bodies"), ("rays", "rays"),
                            ("hits", "hits"), ("median", "median_us")])
        out.append("")
    threads = [row for row in rows if row.get("kind") == "threads"]
    if threads:
        out.append("**Jolt worker scaling** (not deterministic; workers beside the calling thread, on a machine with `cores` "
                   "hardware threads; median and worst step of 300 ticks)")
        out.append("")
        out += table(threads, [("backend", "backend"), ("scene", "scene"), ("bodies", "bodies"), ("workers", "workers"),
                               ("cores", "cores"), ("median", "median_us"), ("worst", "worst_us")])
        out.append("")
    particles = [row for row in rows if row.get("kind") == "particles"]
    if particles:
        out.append("**Particle collision** (one whole tick of a scene with one particle system lying on a floor; median and "
                   "worst of 60 ticks; \"none\" is the same system with collision off; hits is the most in one tick)")
        out.append("")
        out += table(particles, [("colliders", "colliders"), ("particles", "particles"), ("hits", "hits"),
                                 ("median", "median_us"), ("worst", "worst_us")])
        out.append("")
    scene = [row for row in rows if row.get("kind") == "scene"]
    if scene:
        out.append("**Scene bookkeeping** (no physics, scripts or drawing; root objects with three components each; median and "
                   "worst of 60 frames, or of 3 rounds for attach and destroy)")
        out.append("")
        out += table(scene, [("case", "case"), ("objects", "objects"), ("median", "median_us"), ("worst", "worst_us")])
        out.append("")
    entities = [row for row in rows if row.get("kind") == "entities"]
    if entities:
        out.append("**Entities** (light: the engine's move and lifetime systems; heavy: a system with three trigonometric "
                   "functions an entity; median and worst of 100 runs, create and destroy once)")
        out.append("")
        out += table(entities, [("case", "case"), ("entities", "entities"), ("workers", "workers"), ("median", "median_us"),
                                ("worst", "worst_us")])
        out.append("")
    skinning = [row for row in rows if row.get("kind") == "skinning"]
    if skinning:
        out.append("**Skinned characters** (60 bones and 6,000 vertices each, all moving; animate: sampling the clip and moving "
                   "the bones; skin: bending the meshes, without the upload; median and worst of 60 frames)")
        out.append("")
        out += table(skinning, [("case", "case"), ("characters", "characters"), ("workers", "workers"), ("median", "median_us"),
                                ("worst", "worst_us")])
        out.append("")
    callbacks = [row for row in rows if row.get("kind") == "lua-callback"]
    if callbacks:
        out.append("**Lua callbacks** (an empty OnUpdate of so many components, median of 60 frames; index-function: the class's "
                   "__index is a function; budget-only and bare-pcall: parts of it for comparison)")
        out.append("")
        out += table(callbacks, [("case", "case"), ("scripts", "scripts"), ("median", "median_us"), ("each (ns)", "each_ns")])
        out.append("")
    if not rows:
        out.append("No [BENCH] line was found: the bench did not run.")

    print("\n".join(out))
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        try:
            with open(summary, "a", encoding="utf-8") as handle:
                handle.write("\n".join(out) + "\n")
        except OSError as error:
            print("cannot write the step summary: %s" % error)
    return 0 if rows else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
