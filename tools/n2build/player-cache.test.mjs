// The player cache (lib/player-cache.mjs; docs/build-targets.html#player-cache). Run: node --test tools/n2build/player-cache.test.mjs
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';

import { planBuild, readMarker, readProject } from './lib/build.mjs';
import { loadDescriptors } from './lib/descriptors.mjs';
import {
  MAX_PLAYER_ENTRIES, PLAYER_MANIFEST, buildReads, engineState, findPlayer, iconHash, playerCacheDir, playerInputs, playerKey, prunePlayers, storePlayer,
} from './lib/player-cache.mjs';
import { Reporter } from './lib/report.mjs';
import { ENGINE_ROOT, main, parseArguments, playerCacheFor } from './n2build.mjs';

const tmp = (prefix) => fs.mkdtempSync(path.join(os.tmpdir(), prefix));

function write(file, content) {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, typeof content === 'string' ? content : JSON.stringify(content, null, 2));
}

function makeProject(project = { name: 'Game', projectId: '00000000-0000-0000-0000-000000000001' }, files = {}) {
  const dir = tmp('n2build-project-');
  write(path.join(dir, 'project.n2proj'), project);
  write(path.join(dir, 'assets', 'scene.lua'), '-- scene');
  for (const [relative, content] of Object.entries(files)) write(path.join(dir, relative), content);
  return dir;
}

function capture() {
  const lines = [];
  const reporter = new Reporter({ json: true, out: (line) => lines.push(JSON.parse(line)), err: () => {} });
  return { reporter, lines };
}

const CLEAN = { commit: '0123456789abcdef0123456789abcdef01234567', changes: null };

/** A Linux machine with or without the compiler, a cache folder of its own, and a fixed engine state */
function probe({ compiler = true, cache = tmp('n2build-cache-'), engine = CLEAN } = {}) {
  const files = compiler ? ['/usr/bin/cmake', '/usr/bin/ninja', '/usr/bin/c++'] : [];
  const commands = compiler ? { cmake: 'cmake version 3.30.0', ninja: '1.12', 'c++': 'g++ 14.2.0' } : {};
  const fileSet = new Set(files);
  return {
    platform: 'linux',
    env: { PATH: '/usr/bin', HOME: tmp('n2build-home-'), N2BUILD_PLAYER_CACHE: cache },
    exists: (file) => fileSet.has(file),
    readFile: () => null,
    listDir: () => [],
    run(command) {
      const answer = commands[command.split(/[\\/]/).pop()];
      return answer === undefined ? null : { status: 0, stdout: answer, stderr: '' };
    },
    engineState: () => engine,
  };
}

/** A build tree's player folder, as players/desktop leaves it */
function playerFolder(files = { 'n2player-files.txt': 'n2player\nlibopenal.so.1\n', n2player: 'player', 'libopenal.so.1': 'openal' }) {
  const dir = tmp('n2build-bin-');
  for (const [name, content] of Object.entries(files)) write(path.join(dir, name), content);
  return dir;
}

const descriptors = loadDescriptors(ENGINE_ROOT);

function keyFor(projectDir, { target = 'linux', config = 'release', engine = CLEAN, icon = null, present = new Set() } = {}) {
  const descriptor = descriptors.get(target);
  const project = readProject(projectDir, target);
  const plan = planBuild({ engineRoot: ENGINE_ROOT, projectDir, descriptor, config, modules: project.modules, present, gameName: project.name, toolchainFile: null });
  const ctx = probe({ engine });
  return playerCacheFor({ descriptor, config, project, plan, icon, options: {}, ctx }).key;
}

// --- the key -----------------------------------------------------------------------------------------------------

test('the key leaves out what does not change the player: the project\'s folder, name, scripts and pack format', () => {
  const a = makeProject({ name: 'Alpha', build: { targets: { linux: { pack: 'zip' } } } });
  const b = makeProject({ name: 'Beta', build: { targets: { linux: { pack: '7z', displayName: 'Beta!' } } } }, { 'assets/other.lua': 'print(1)' });
  assert.match(keyFor(a), /^linux-release-[0-9a-f]{16}$/);
  assert.equal(keyFor(a), keyFor(b));
});

test('the key covers what does: configuration, modules, strict FP, toolchains present, the engine, the Windows icon', () => {
  const plain = makeProject();
  const base = keyFor(plain);
  const different = [
    keyFor(plain, { config: 'debug' }),
    keyFor(makeProject({ name: 'G', build: { modules: { particles: false } } })),
    keyFor(makeProject({ name: 'G', build: { targets: { linux: { modules: { audio: false } } } } })),
    keyFor(makeProject({ name: 'G', build: { strictFp: false } })),
    keyFor(plain, { present: new Set(['vulkan-sdk']) }),
    keyFor(plain, { engine: { ...CLEAN, commit: 'f'.repeat(40) } }),
    keyFor(plain, { engine: { ...CLEAN, changes: '0011223344556677' } }),
    keyFor(plain, { target: 'windows' }),
  ];
  for (const [i, key] of different.entries()) assert.notEqual(key, base, `change ${i}`);
  assert.equal(new Set(different).size, different.length);
  // The icon is compiled into the Windows player only; Linux reads it from the pack
  const image = { width: 1, height: 1, rgba: Buffer.from([1, 2, 3, 255]) };
  assert.notEqual(keyFor(plain, { target: 'windows', icon: { image } }), keyFor(plain, { target: 'windows' }));
  assert.equal(keyFor(plain, { icon: { image } }), base);
  assert.equal(iconHash(null), null);
  assert.notEqual(iconHash(image), iconHash({ ...image, rgba: Buffer.from([1, 2, 3, 254]) }));
});

test('every configure argument of a desktop build is covered by the key, or is the project folder', () => {
  // A new configure argument must be added to playerInputs (or here, with the reason it does not change the player)
  const projectDir = makeProject();
  for (const target of ['windows', 'linux', 'macos']) {
    const descriptor = descriptors.get(target);
    const plan = planBuild({ engineRoot: ENGINE_ROOT, projectDir, descriptor, config: 'release', modules: null, present: new Set(), gameName: 'G', toolchainFile: null, strictFp: true, icon: true });
    const inputs = playerInputs({ descriptor, config: 'release', options: plan.options, modules: null, strictFp: null, engine: CLEAN, icon: null });
    for (const arg of plan.configureArgs) {
      if (['-S', '-B', '-G', ENGINE_ROOT, plan.treeDir, descriptor.cmake.generator].includes(arg)) continue;
      const name = arg.match(/^-D([A-Za-z0-9_]+)=/)?.[1];
      assert.ok(name, `${target}: ${arg}`);
      const covered = name in inputs.options
        || name === 'N2ENGINE_PROJECT' // read only for the module list and build.strictFp, which are inputs
        || name === 'N2ENGINE_TARGET' // the target, an input
        || name === 'N2ENGINE_ICON_RC'; // the icon's pixels, an input on Windows
      assert.ok(covered, `${target}: ${arg} is not covered by the player cache key`);
    }
    assert.equal(inputs.options.N2ENGINE_STRICT_FP, 'ON');
  }
});

test('engineState: the commit, and a hash of local changes; null outside a git checkout', () => {
  const root = tmp('n2build-engine-');
  write(path.join(root, 'new.cpp'), 'int x;');
  const answers = (diff, others) => (args) => {
    if (args[0] === 'rev-parse') return { status: 0, stdout: Buffer.from('abc\n') };
    if (args[0] === 'diff') return { status: 0, stdout: Buffer.from(diff) };
    return { status: 0, stdout: Buffer.from(others) };
  };
  assert.deepEqual(engineState(root, answers('', '')), { commit: 'abc', changes: null });
  const edited = engineState(root, answers('diff --git a/x b/x', ''));
  assert.match(edited.changes, /^[0-9a-f]{16}$/);
  assert.notEqual(engineState(root, answers('diff --git a/x b/y', '')).changes, edited.changes);
  assert.match(engineState(root, answers('', 'new.cpp\0')).changes, /^[0-9a-f]{16}$/);
  // A log or note left in the checkout is not something a build reads
  assert.deepEqual(engineState(root, answers('', 'pack.txt\0notes/todo.md\0')), { commit: 'abc', changes: null });
  assert.ok(buildReads('engine/src/CMakeLists.txt') && buildReads('a/b.HPP') && buildReads('cmake/x.cmake') && !buildReads('ldd.txt'));
  assert.equal(engineState(root, () => ({ status: 128, stdout: Buffer.from('') })), null);
  assert.equal(engineState(root, () => null), null);
});

test('the cache folder: N2BUILD_PLAYER_CACHE, else the machine\'s local cache', () => {
  assert.equal(playerCacheDir({ N2BUILD_PLAYER_CACHE: '/c', LOCALAPPDATA: 'C:\\L' }, 'win32'), '/c');
  assert.equal(playerCacheDir({ LOCALAPPDATA: 'C:\\L', APPDATA: 'C:\\R' }, 'win32'), path.join('C:\\L', 'N2Engine', 'players'));
  assert.equal(playerCacheDir({ APPDATA: 'C:\\R' }, 'win32'), path.join('C:\\R', 'N2Engine', 'players'));
  assert.equal(playerCacheDir({}, 'win32'), null);
  assert.equal(playerCacheDir({ XDG_CACHE_HOME: '/x', HOME: '/h' }, 'linux'), path.join('/x', 'n2engine', 'players'));
  assert.equal(playerCacheDir({ XDG_CACHE_HOME: 'relative', HOME: '/h' }, 'linux'), path.join('/h', '.cache', 'n2engine', 'players'));
  assert.equal(playerCacheDir({ N2BUILD_PLAYER_CACHE: 'relative', HOME: '/h' }, 'darwin'), path.join('/h', '.cache', 'n2engine', 'players'));
});

// --- entries -----------------------------------------------------------------------------------------------------

const KEY = 'linux-release-0123456789abcdef';

test('a stored entry is found whole, and one with a missing or changed file is not', () => {
  const root = tmp('n2build-cache-');
  const dir = storePlayer({ root, key: KEY, inputs: { a: 1 }, binDir: playerFolder(), listName: 'n2player-files.txt' });
  assert.equal(dir, path.join(root, KEY));
  assert.deepEqual(fs.readdirSync(dir).sort(), ['libopenal.so.1', 'n2player', 'n2player-files.txt', PLAYER_MANIFEST]);
  const found = findPlayer(root, KEY);
  assert.equal(found.dir, dir);
  assert.deepEqual(found.manifest.inputs, { a: 1 });
  assert.equal(findPlayer(root, 'linux-release-ffffffffffffffff'), null);
  assert.equal(findPlayer(null, KEY), null);
  fs.writeFileSync(path.join(dir, 'n2player'), 'a different size');
  assert.equal(findPlayer(root, KEY), null);
  fs.rmSync(path.join(dir, 'n2player'));
  assert.equal(findPlayer(root, KEY), null);
  // No staging folder is left behind
  assert.deepEqual(fs.readdirSync(root), [KEY]);
});

test('a store refuses a list naming a path, and leaves nothing behind when it fails', () => {
  const root = tmp('n2build-cache-');
  const bin = playerFolder({ 'n2player-files.txt': 'n2player\n../evil\n', n2player: 'p' });
  assert.throws(() => storePlayer({ root, key: KEY, inputs: {}, binDir: bin, listName: 'n2player-files.txt' }), /cannot be cached/);
  const missing = playerFolder({ 'n2player-files.txt': 'n2player\nlibgone.so\n', n2player: 'p' });
  assert.throws(() => storePlayer({ root, key: KEY, inputs: {}, binDir: missing, listName: 'n2player-files.txt' }), /ENOENT/);
  assert.deepEqual(fs.readdirSync(root), []);
});

test('pruning keeps the most recently used entries and never touches a folder that is not an entry', () => {
  const root = tmp('n2build-cache-');
  const keys = Array.from({ length: MAX_PLAYER_ENTRIES + 2 }, (_, i) => `linux-release-${String(i).padStart(16, '0')}`);
  keys.forEach((key, i) => storePlayer({ root, key, inputs: {}, binDir: playerFolder(), listName: 'n2player-files.txt', now: new Date(Date.UTC(2026, 0, 1 + i)) }));
  // The oldest is used again, so it stays
  findPlayer(root, keys[0], { now: new Date(Date.UTC(2027, 0, 1)) });
  write(path.join(root, 'my-notes', 'keep.txt'), 'not the cache\'s');
  write(path.join(root, 'linux-release-aaaaaaaaaaaaaaaa', 'other.txt'), 'named like an entry, but has no manifest');
  const removed = prunePlayers(root);
  assert.deepEqual(removed.sort(), [keys[1], keys[2]]);
  assert.ok(fs.existsSync(path.join(root, keys[0])));
  assert.ok(fs.existsSync(path.join(root, 'my-notes', 'keep.txt')));
  assert.ok(fs.existsSync(path.join(root, 'linux-release-aaaaaaaaaaaaaaaa', 'other.txt')));
  assert.deepEqual(prunePlayers(path.join(root, 'none')), []);
});

test('a dry run looks an entry up without marking it used', () => {
  const root = tmp('n2build-cache-');
  storePlayer({ root, key: KEY, inputs: {}, binDir: playerFolder(), listName: 'n2player-files.txt', now: new Date(Date.UTC(2026, 0, 1)) });
  findPlayer(root, KEY, { touch: false });
  assert.equal(JSON.parse(fs.readFileSync(path.join(root, KEY, PLAYER_MANIFEST), 'utf8')).usedAt, '2026-01-01T00:00:00.000Z');
});

// --- builds ------------------------------------------------------------------------------------------------------

async function build(projectDir, ctx, ...args) {
  const { reporter, lines } = capture();
  const code = await main(['build', '--target', 'linux', '--project', projectDir, '--json', ...args], { ctx, reporter });
  return { code, lines, result: lines.at(-1), logs: lines.filter((l) => l.type === 'log').map((l) => l.text) };
}

/** A cache holding the player a project's build would use, stored as a compiled build stores it */
async function cacheFor(projectDir, ctx) {
  const planned = await build(projectDir, ctx, '--dry-run');
  assert.equal(planned.result.player, 'compiled', JSON.stringify(planned.result));
  storePlayer({ root: ctx.env.N2BUILD_PLAYER_CACHE, key: planned.result.playerKey, inputs: {}, binDir: playerFolder(), listName: 'n2player-files.txt' });
  return planned.result.playerKey;
}

test('a build whose player is cached compiles nothing, needs no compiler, and packages the cached player', async () => {
  const cache = tmp('n2build-cache-');
  const first = makeProject({ name: 'First' });
  const key = await cacheFor(first, probe({ cache }));
  // Another project, on a machine with no compiler at all
  const other = makeProject({ name: 'Other Game' });
  const built = await build(other, probe({ compiler: false, cache }));
  assert.equal(built.code, 0, JSON.stringify(built.result));
  assert.equal(built.result.player, 'cached');
  assert.equal(built.result.playerKey, key);
  assert.ok(built.lines.some((l) => l.type === 'warning' && /cannot compile the linux target, but the player cache has its player/.test(l.text)), JSON.stringify(built.lines));
  assert.ok(!built.lines.some((l) => l.type === 'step' && ['configure', 'compile'].includes(l.id)), 'nothing compiled');
  assert.ok(!fs.existsSync(path.join(other, '.n2', 'build')), 'no build tree');
  const out = built.result.output;
  assert.deepEqual(fs.readdirSync(out).sort(), ['.n2build-package.json', 'Other Game', 'game.n2pack', 'game.n2pack.manifest.json', 'libopenal.so.1']);
  assert.equal(fs.readFileSync(path.join(out, 'Other Game'), 'utf8'), 'player');
  assert.equal(readMarker(out).playerKey, key);
});

test('a dry run says whether the player is cached', async () => {
  const ctx = probe();
  const projectDir = makeProject();
  await cacheFor(projectDir, ctx);
  const planned = await build(projectDir, ctx, '--dry-run');
  assert.equal(planned.result.player, 'cached');
  assert.ok(planned.logs.some((t) => t.startsWith('player: cached ')), planned.logs.join('\n'));
  assert.ok(!planned.logs.some((t) => t.startsWith('cmake ')), 'no CMake commands');
  const rebuilt = await build(projectDir, ctx, '--dry-run', '--rebuild-engine');
  assert.equal(rebuilt.result.player, 'compiled');
  assert.ok(rebuilt.logs.some((t) => t.startsWith('player: compiled, then cached as ')), rebuilt.logs.join('\n'));
});

test('--rebuild-engine, or a cache with no player for the build, still needs the compiler', async () => {
  const cache = tmp('n2build-cache-');
  const projectDir = makeProject();
  await cacheFor(projectDir, probe({ cache }));
  const forced = await build(projectDir, probe({ compiler: false, cache }), '--rebuild-engine');
  assert.equal(forced.code, 1);
  assert.match(forced.result.error, /cannot build the linux target yet/);
  const stripped = makeProject({ name: 'G', startupScene: 'res://scenes/Main.scene', build: { modules: { particles: false } } });
  const missed = await build(stripped, probe({ compiler: false, cache }));
  assert.equal(missed.code, 1);
  assert.match(missed.result.error, /cannot build the linux target yet/);
  assert.equal(parseArguments(['build', '--target', 'linux', '--project', 'p', '--rebuild-engine']).options.rebuildEngine, true);
});

test('a cached player still checks the module list, for a pack and for the folder as it is', async () => {
  const cache = tmp('n2build-cache-');
  // No startupScene, so the player would run assets/scene.lua, which a list without scripting cannot
  const projectDir = makeProject({ name: 'G', build: { modules: { scripting: false } } });
  await cacheFor(projectDir, probe({ cache }));
  for (const pack of ['zip', 'folder']) {
    const built = await build(projectDir, probe({ compiler: false, cache }), '--pack', pack);
    assert.equal(built.code, 1, pack);
    assert.equal(built.lines.find((l) => l.type === 'step' && l.id === 'player')?.id, 'player', pack);
    assert.match(built.result.error, /engine modules do not fit the project[\s\S]*leaves scripting out/, pack);
  }
});

test('the cache is off, and says why, when the engine is not a git checkout', async () => {
  const projectDir = makeProject();
  const planned = await build(projectDir, probe({ engine: null }), '--dry-run');
  assert.equal(planned.code, 0);
  assert.equal(planned.result.player, 'compiled');
  assert.equal(planned.result.playerKey, undefined);
  assert.ok(planned.logs.some((t) => /player: compiled, not cached \(the engine is not a git checkout/.test(t)), planned.logs.join('\n'));
});

test('a private target with its own CMake folder does not use the cache: the engine\'s state cannot see that folder', async () => {
  const projectDir = makeProject();
  const { reporter, lines } = capture();
  const code = await main(['build', '--targets-dir', path.join(ENGINE_ROOT, 'samples', 'private-targets'), '--target', 'sample-console', '--project', projectDir,
    '--dry-run', '--json'], { ctx: probe(), reporter });
  assert.equal(code, 0, JSON.stringify(lines.at(-1)));
  assert.equal(lines.at(-1).player, 'compiled');
  assert.equal(lines.at(-1).playerKey, undefined);
  assert.ok(lines.some((l) => l.type === 'log' && /not cached \(the sample-console target compiles files from its own folder\)/.test(l.text)));
});

test('a cached player with native plugins to compile still needs the compiler; prebuilt ones do not', async () => {
  const cache = tmp('n2build-cache-');
  const sources = makeProject({ name: 'G', build: { plugins: ['a'] } }, { 'plugins/a/CMakeLists.txt': 'x' });
  await cacheFor(sources, probe({ cache }));
  const built = await build(sources, probe({ compiler: false, cache }), '--allow-plugins');
  assert.equal(built.code, 1);
  assert.match(built.result.error, /The player is cached, but the native plugins a are built from their sources/);
});

test('web, Android and iOS builds do not use the player cache', async () => {
  const projectDir = makeProject();
  for (const target of ['web', 'android', 'ios']) {
    const { reporter, lines } = capture();
    await main(['build', '--target', target, '--project', projectDir, '--dry-run', '--json'], { ctx: probe(), reporter });
    assert.equal(lines.at(-1).player, undefined, target);
    assert.equal(lines.at(-1).playerKey, undefined, target);
  }
});
