// CI's check that a packaged game runs its native plugin (issue #480 stage P2; docs/testing.html#ci-native-plugins),
// through n2build as a person would, with samples/native-plugin as the project's plugin:
//
//   node scripts/native-plugin-package-check.mjs --target windows|linux --project DIR --build-dir DIR --out DIR [--sample csharp-plugin]
//
// --sample csharp-plugin takes the sample written in C# instead, as plugins/n2samplecs; it needs the .NET SDK, and step 5 does
// not concern it.
// --project is changed while this runs (build.plugins, plugins/n2sample, assets/scene.lua) and put back afterwards.
// Giving the folder and --build-dir of a build made before reuses its tree, so the engine is not compiled again.
//
//   0. Without --allow-plugins, n2build refuses to build the project.
//   1. The plugin is built from its sources; the package holds the library and lists it; the packaged game calls it.
//   2. The build tree's player, given the project folder, loads it from plugins/n2sample/bin/<system>-<arch>/ only.
//   3. Without sources, that prebuilt library is packaged, with the game as a folder; the game calls it.
//   4. With the library gone from beside the executable, the game starts, says why, and never takes the one that is in
//      its game folder.
//   5. Windows: a library built against the MSVC debug runtime is refused.
//
// With the C# sample, the packaged game also runs its entity system on the engine's worker threads:
// tests/projects/csharp_plugin/assets/scripts/Flock.lua.
//
// With the C sample, tests/plugins/n2vendored is a second plugin, which needs a shared library of its own beside it (issue
// #613): put there by its build in steps 1 and 2, and listed by its n2plugin.json in step 3. The game calls into it each time.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import { loadDescriptors } from '../tools/n2build/lib/descriptors.mjs';
import { pluginLibraryName, pluginPlatform } from '../tools/n2build/lib/plugins.mjs';
import { checkToolchains, findOnPath, systemProbe } from '../tools/n2build/lib/toolchains.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const options = {};
for (let i = 2; i + 1 < process.argv.length; i += 2) options[process.argv[i].replace(/^--/, '')] = process.argv[i + 1];
for (const name of ['target', 'project', 'build-dir', 'out']) assert.ok(options[name], `--${name} is needed`);

const project = path.resolve(options.project);
const buildDir = path.resolve(options['build-dir']);
const out = path.resolve(options.out);
const descriptor = loadDescriptors(root).get(options.target);
assert.ok(descriptor, `no target ${options.target}`);
const platform = pluginPlatform(descriptor);
const sample = options.sample ?? 'native-plugin';
const name = { 'native-plugin': 'n2sample', 'csharp-plugin': 'n2samplecs' }[sample];
assert.ok(name, `no sample ${sample}`);
const library = pluginLibraryName(platform.system, name);
const plugin = path.join(project, 'plugins', name);
const prebuilt = path.join(plugin, 'bin', platform.folder, library);
// The plugin with a dependency, and that dependency
const vendored = sample === 'native-plugin' ? path.join(project, 'plugins', 'n2vendored') : null;
const vendoredFiles = vendored ? [pluginLibraryName(platform.system, 'n2vendored'), pluginLibraryName(platform.system, 'n2vendor')] : [];

// The game with an entity system written in C#
const flock = sample === 'csharp-plugin' ? path.join(root, 'tests', 'projects', 'csharp_plugin', 'assets', 'scripts', 'Flock.lua') : null;
const flockInProject = path.join(project, 'assets', 'scripts', 'NativePluginCheckFlock.lua');
const FLOCK = 'csharp_plugin: the flock turned';

const SCENE = `local sample = Plugins.Get("${name}")
if sample then
    local values = Buffer.New("f32", 4)
    values:Fill(1.5)
    Debug.Log("native plugin check: ${name}.sum = " .. sample.sum(values))
else
    Debug.Log("native plugin check: ${name} is not loaded")
end
local vendored = Plugins.Get("n2vendored")
if vendored then
    Debug.Log("native plugin check: the other library says " .. vendored.answer())
end
${flock ? `if sample then
    local flock = GameObject.Create("Flock")
    flock:CreatePositionable()
    SceneManager.GetCurrentScene():AddRootGameObject(flock)
    flock:AddComponent("LuaComponent"):SetScript("res://scripts/NativePluginCheckFlock.lua")
end` : ''}
`;
const VENDORED = 'native plugin check: the other library says 42';
const CALLED = `native plugin check: ${name}.sum = 6.0`;
const NOT_LOADED = `native plugin check: ${name} is not loaded`;

function run(command, args, { cwd, env = process.env } = {}) {
  console.log(`> ${command} ${args.join(' ')}`);
  const result = spawnSync(command, args, { cwd, env, encoding: 'utf8', windowsHide: true, timeout: 20 * 60 * 1000, maxBuffer: 256 * 1024 * 1024 });
  const output = `${result.stdout ?? ''}${result.stderr ?? ''}`;
  console.log(output);
  if (result.error) throw result.error;
  return { status: result.status, output };
}

/** n2build build into `folder`; the result's status and output */
function n2build(folder, ...extra) {
  return run(process.execPath, [path.join(root, 'tools', 'n2build', 'n2build.mjs'), 'build', '--target', options.target, '--project', project,
    '--build-dir', buildDir, '--out', folder, '--allow-plugins', ...extra]);
}

/** The game, headless, started from a folder that is neither the package nor the project */
function play(executable, ...args) {
  const cwd = fs.mkdtempSync(path.join(os.tmpdir(), 'n2-plugin-cwd-'));
  // The flock needs a fixed tick to have passed
  const result = run(executable, [...args, '--headless', '--console-log', '--frames', flock ? '90' : '5'], { cwd, env: { ...process.env, ALSOFT_DRIVERS: 'null' } });
  assert.equal(result.status, 0, `the player exited with ${result.status}`);
  return result.output;
}

const packagedExecutable = (folder) => path.join(folder, JSON.parse(fs.readFileSync(path.join(folder, '.n2build-package.json'), 'utf8')).entry);

/** The package holds the library beside the executable, lists it, and the game calls it */
function checkPackage(folder) {
  assert.ok(fs.statSync(path.join(folder, library)).size > 0, `${library} is not in ${folder}`);
  const listed = fs.readFileSync(path.join(folder, 'n2player-files.txt'), 'utf8').split('\n');
  for (const file of [library, ...vendoredFiles]) assert.ok(listed.includes(file), `n2player-files.txt does not list ${file}: ${listed.join(', ')}`);
  assert.ok(listed.includes(path.basename(packagedExecutable(folder))), 'n2player-files.txt does not list the executable');
  const output = play(packagedExecutable(folder));
  assert.ok(output.includes(CALLED), 'the packaged game did not call its plugin');
  if (vendored) assert.ok(output.includes(VENDORED), 'the packaged game did not reach the library its plugin needs');
  if (flock) assert.ok(output.includes(FLOCK), 'the C# entity system did not turn the flock');
}

const projectFile = path.join(project, 'project.n2proj');
const sceneFile = path.join(project, 'assets', 'scene.lua');
const originals = [projectFile, sceneFile].map((file) => [file, fs.readFileSync(file)]);
assert.ok(!fs.existsSync(path.join(project, 'plugins')), `${project} already has a plugins folder`);
try {
  const settings = JSON.parse(fs.readFileSync(projectFile, 'utf8'));
  settings.build = { ...settings.build, plugins: [name, ...(vendored ? ['n2vendored'] : [])] };
  fs.writeFileSync(projectFile, JSON.stringify(settings, null, 2));
  fs.writeFileSync(sceneFile, SCENE);
  if (flock) fs.copyFileSync(flock, flockInProject);
  fs.mkdirSync(plugin, { recursive: true });
  const sources = fs.readdirSync(path.join(root, 'samples', sample)).filter((part) => !['README.md', 'bin', 'obj'].includes(part));
  for (const part of sources) fs.cpSync(path.join(root, 'samples', sample, part), path.join(plugin, part), { recursive: true });
  if (vendored) fs.cpSync(path.join(root, 'tests', 'plugins', 'n2vendored'), vendored, { recursive: true });

  console.log('== 0. not built without --allow-plugins');
  const refusedConsent = run(process.execPath, [path.join(root, 'tools', 'n2build', 'n2build.mjs'), 'build', '--target', options.target, '--project', project,
    '--build-dir', buildDir, '--out', path.join(out, 'refused')]);
  assert.equal(refusedConsent.status, 1, 'n2build built a project with plugins without --allow-plugins');
  assert.match(refusedConsent.output, /--allow-plugins/);

  console.log('== 1. built from its sources, packaged with a pack');
  const built = path.join(out, 'built');
  assert.equal(n2build(built).status, 0, 'n2build failed');
  assert.ok(fs.existsSync(path.join(built, 'game.n2pack')), 'no pack');
  assert.ok(!fs.readFileSync(path.join(built, 'game.n2pack.manifest.json'), 'utf8').includes(library), 'the library is in the pack');
  checkPackage(built);

  console.log('== 2. the project folder as it is, in the build tree\'s player');
  const planned = run(process.execPath, [path.join(root, 'tools', 'n2build', 'n2build.mjs'), 'build', '--target', options.target, '--project', project,
    '--build-dir', buildDir, '--dry-run', '--json']);
  assert.equal(planned.status, 0);
  const { treeDir } = JSON.parse(planned.output.trim().split(/\r?\n/).filter((line) => line.startsWith('{"type":"result"')).at(-1));
  const treePlayer = path.join(treeDir, descriptor.package.from, platform.system === 'windows' ? 'n2player.exe' : 'n2player');
  assert.ok(play(treePlayer, project).includes(NOT_LOADED), 'loaded with nothing in the project\'s bin folder');
  const intoProject = run(process.execPath, [path.join(root, 'tools', 'n2build', 'n2build.mjs'), 'plugins', '--target', options.target, '--project', project,
    '--build-dir', buildDir, '--allow-plugins']);
  assert.equal(intoProject.status, 0, 'n2build plugins failed');
  assert.ok(fs.statSync(prebuilt).size > 0, `n2build plugins wrote no ${prebuilt}`);
  const fromProject = play(treePlayer, project);
  assert.ok(fromProject.includes(CALLED), 'the project folder\'s plugin was not called');
  if (vendored) assert.ok(fromProject.includes(VENDORED), 'the project folder\'s plugin did not reach the library it needs');

  console.log('== 3. the prebuilt library, the game as a folder');
  for (const part of sources) fs.rmSync(path.join(plugin, part), { recursive: true });
  if (vendored) {
    for (const part of ['CMakeLists.txt', 'src', 'vendor']) fs.rmSync(path.join(vendored, part), { recursive: true });
    const [, dependency] = vendoredFiles;
    fs.mkdirSync(path.join(vendored, 'redist'));
    fs.renameSync(path.join(vendored, 'bin', platform.folder, dependency), path.join(vendored, 'redist', dependency));
    fs.writeFileSync(path.join(vendored, 'n2plugin.json'), JSON.stringify({ runtimeFiles: { [platform.folder]: [`redist/${dependency}`] } }));
  }
  const folder = path.join(out, 'prebuilt');
  assert.equal(n2build(folder, '--pack', 'folder').status, 0, 'n2build failed');
  assert.ok(!fs.existsSync(path.join(folder, 'game', 'plugins')), 'the plugins folder went into the game folder');
  checkPackage(folder);

  console.log('== 4. only from beside the executable');
  const hidden = path.join(folder, 'game', 'plugins', name, 'bin', platform.folder, library);
  fs.mkdirSync(path.dirname(hidden), { recursive: true });
  fs.renameSync(path.join(folder, library), hidden);
  const without = play(packagedExecutable(folder));
  assert.ok(without.includes(NOT_LOADED), 'a packaged game loaded a library from its game folder');
  assert.ok(without.includes(`The native plugin '${name}' is not loaded`), 'the player did not say why');

  if (platform.system === 'windows' && sample === 'native-plugin') {
    console.log('== 5. the MSVC debug runtime is refused');
    const ctx = systemProbe();
    const toolchains = checkToolchains(descriptor, ctx);
    const cmake = findOnPath('cmake', toolchains.env, ctx) ?? 'cmake';
    const tree = fs.mkdtempSync(path.join(os.tmpdir(), 'n2-debug-plugin-'));
    fs.rmSync(prebuilt);
    assert.equal(run(cmake, ['-S', path.join(root, 'samples', 'native-plugin'), '-B', tree, '-G', 'Ninja', '-DCMAKE_C_COMPILER=cl', '-DCMAKE_BUILD_TYPE=Debug',
      `-DCMAKE_LIBRARY_OUTPUT_DIRECTORY=${path.dirname(prebuilt).replaceAll('\\', '/')}`], { env: toolchains.env }).status, 0);
    assert.equal(run(cmake, ['--build', tree], { env: toolchains.env }).status, 0);
    assert.ok(fs.existsSync(prebuilt), 'the debug build made no library');
    const refused = n2build(path.join(out, 'debug'));
    assert.equal(refused.status, 1, 'n2build packaged a debug runtime library');
    assert.match(refused.output, /uses the MSVC debug runtime/);
  }
  console.log('Native plugin packaging: ok');
} finally {
  for (const [file, content] of originals) fs.writeFileSync(file, content);
  fs.rmSync(flockInProject, { force: true });
  fs.rmSync(path.join(project, 'plugins'), { recursive: true, force: true });
}
