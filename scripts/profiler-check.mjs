// CI's check that someone with only a shell finds a slow script, fixes it and shows the gain (issue #644;
// docs/testing.html#ci-profiler), through n2build as a person would:
//
//   node scripts/profiler-check.mjs --work DIR [--build-dir DIR] [--window]
//
//   1. n2build profile of samples/profiler, copied into --work, must name Radar.lua and its OnUpdate as the slowest scope.
//   2. With the script replaced by samples/profiler/fixed/Radar.lua, it is profiled again.
//   3. n2build profile compare must say that the script and the frame got faster (exit 0), and the other way round that they
//      got slower (exit 4).
//   4. The runs get their input from a file, and a script sees the key held in exactly those frames.
//   5. A game that fails has an exit code of its own (3), and a wrong command 2.
//
// It checks which script it was and which way it went, not milliseconds: CI machines differ. Headless unless --window.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const sample = path.join(root, 'samples', 'profiler');
const option = (name) => {
  const at = process.argv.indexOf(name);
  return at < 0 ? null : process.argv[at + 1];
};
const work = option('--work');
if (!work) throw new Error('--work DIR is needed');
const project = path.join(path.resolve(work), 'game');
fs.rmSync(project, { recursive: true, force: true });
fs.cpSync(sample, project, { recursive: true, filter: (from) => !path.relative(sample, from).split(path.sep).some((part) => part === '.n2' || part === 'fixed') });

/** n2build with --json: its exit code and the one document it may print */
function n2build(args, expected = 0) {
  console.log(`> n2build ${args.join(' ')}`);
  const result = spawnSync(process.execPath, [path.join(root, 'tools', 'n2build', 'n2build.mjs'), ...args, '--json'], { encoding: 'utf8', maxBuffer: 1 << 28 });
  if (result.status !== expected) console.log(`${result.stderr.slice(-20000)}\n${result.stdout.slice(-4000)}`);
  assert.equal(result.status, expected, `n2build ${args.slice(0, 2).join(' ')} exited with ${result.status}`);
  return JSON.parse(result.stdout);
}

// A script of the copy that counts the frames Space is held in, and a file that holds it for 50 of the 200 recorded frames,
// which begin after 60 of warm-up
fs.writeFileSync(path.join(project, 'assets', 'scripts', 'Keys.lua'), `local Keys = {}
Keys.__index = Keys
function Keys:OnUpdate() Profiler.Counter("Space held", Input.GetKey("Space") and 1 or 0) end
return Keys
`);
fs.appendFileSync(path.join(project, 'assets', 'scene.lua'), `
local keys = GameObject.Create("Keys")
keys:AddComponent("LuaComponent"):SetScript("res://scripts/Keys.lua")
scene:AddRootGameObject(keys)
`);
const space = (down) => ({ input: { events: [{ type: 'key', key: 'Space', down }] } });
const input = path.join(path.resolve(work), 'keys.json');
fs.writeFileSync(input, JSON.stringify([{ step: { frames: 100 } }, space(true), { step: { frames: 50 } }, space(false)]));

const how = process.argv.includes('--window') ? [] : ['--headless'];
const buildDir = option('--build-dir') ? ['--build-dir', path.resolve(option('--build-dir'))] : [];
const profile = (name, expected) => n2build(['profile', '--project', project, '--out', path.join(work, `${name}.n2prof`), '--frames', '200', '--input', input, ...how, ...buildDir], expected);
const isRadar = (scope) => scope.source === 'res://scripts/Radar.lua' && scope.scope === 'OnUpdate';
const scripts = (report) => report.scopes.filter((scope) => scope.category === 'script');

const before = profile('before');
console.log(`Slowest: ${before.scopes[0].name} (${before.scopes[0].source}), ${before.scopes[0].selfMs} ms of ${before.frames.workMs.avg} ms a frame`);
assert.ok(isRadar(scripts(before)[0]), `the slowest script is ${scripts(before)[0]?.name}`);
assert.equal(before.frames.count, 200);
assert.ok(before.scopes.find(isRadar).allocatedBytes > 100000, 'its allocations are counted');
assert.ok(before.counters.some((counter) => counter.name === 'Pairs near'));
assert.equal(before.counters.find((counter) => counter.name === 'Space held')?.avg, 0.25, 'Space is held for 50 of the 200 frames');
assert.ok(scripts(before).some((scope) => scope.source === 'res://scripts/Drone.lua' && scope.callsPerFrame === 240));

fs.copyFileSync(path.join(sample, 'fixed', 'Radar.lua'), path.join(project, 'assets', 'scripts', 'Radar.lua'));
const after = profile('after');
// The same work in both: a fixed step
assert.equal(after.counters.find((counter) => counter.name === 'Pairs near').avg, before.counters.find((counter) => counter.name === 'Pairs near').avg);

const files = ['before', 'after'].map((name) => path.join(work, `${name}.n2prof`));
const better = n2build(['profile', 'compare', ...files, '--fail-over', '50']);
const row = better.scopes.find(isRadar);
assert.ok(row.self.significant && row.self.changeMs < 0, 'the script got faster');
console.log(`Fixed: ${row.self.beforeMs} ms to ${row.self.afterMs} ms`);
const worse = n2build(['profile', 'compare', files[1], files[0], '--fail-over', '50'], 4);
assert.ok(worse.failed.some((failed) => failed.source === 'res://scripts/Radar.lua'));

fs.rmSync(path.join(project, 'assets', 'scene.lua'));
profile('none', 3);
assert.equal(spawnSync(process.execPath, [path.join(root, 'tools', 'n2build', 'n2build.mjs'), 'profile'], { encoding: 'utf8' }).status, 2);
console.log('The profiler check passed');
