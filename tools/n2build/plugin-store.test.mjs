// n2build plugins add, remove and list (lib/plugin-store.mjs), on real git repositories in temporary folders
//   node --test tools/n2build/plugin-store.test.mjs
import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { pathToFileURL } from 'node:url';

import { PLUGIN_REPOSITORY, withPluginList } from './lib/plugin-store.mjs';
import { systemProbe } from './lib/toolchains.mjs';
import { UsageError, main, parseArguments } from './n2build.mjs';

const root = fs.mkdtempSync(path.join(os.tmpdir(), 'n2build-store-'));
process.on('exit', () => fs.rmSync(root, { recursive: true, force: true }));
let count = 0;
const tmp = () => {
  const dir = path.join(root, String(++count));
  fs.mkdirSync(dir);
  return dir;
};

function write(dir, files) {
  for (const [name, text] of Object.entries(files)) {
    const file = path.join(dir, ...name.split('/'));
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, typeof text === 'string' || Buffer.isBuffer(text) ? text : JSON.stringify(text));
  }
}

const git = (dir, ...args) => execFileSync('git', ['-C', dir, '-c', 'user.name=t', '-c', 'user.email=t@example.invalid', '-c', 'commit.gpgsign=false', '-c', 'core.autocrlf=false', ...args],
  { encoding: 'utf8' }).trim();

/** A repository with these files committed */
function repository(files) {
  const dir = tmp();
  git(dir, 'init', '-q');
  commit(dir, files);
  return { dir, url: pathToFileURL(dir).href };
}

function commit(dir, files, tag) {
  write(dir, files);
  git(dir, 'add', '-A');
  git(dir, 'commit', '-q', '-m', 'x');
  if (tag) git(dir, 'tag', tag);
  return git(dir, 'rev-parse', 'HEAD');
}

const plugin = (name, extra = {}, more = {}) => ({ 'CMakeLists.txt': `project(${name})\n`, 'src/a.c': 'int a;\n', 'n2plugin.json': { name, licence: 'MIT', ...extra }, ...more });

const PROJECT = '{\n    "name": "G",\n    "settings": { "gravity": -10.0, "text": "a } \\" ]" },\n    "startupScene": ""\n}\n';
function project(text = PROJECT) {
  const dir = tmp();
  write(dir, { 'project.n2proj': text, 'assets/scene.lua': '' });
  return dir;
}

async function n2build(dir, action, ...args) {
  return n2buildWith(systemProbe(), dir, action, ...args);
}

async function n2buildWith(ctx, dir, action, ...args) {
  const lines = [];
  const reporter = { result: (result) => lines.push(result), log: (_, text) => lines.push(text), step() {}, warning() {}, out() {}, targets() {}, doctor() {} };
  const code = await main(['plugins', action, ...args, '--project', dir], { ctx, reporter });
  const result = lines.at(-1);
  return { code, result, error: result.error, lines };
}

const read = (dir, file) => fs.readFileSync(path.join(dir, ...file.split('/')), 'utf8');
const lock = (dir) => JSON.parse(read(dir, 'plugins/n2plugins.lock.json')).plugins;

test('adding a plugin says which settings the game gives it', async () => {
  const { dir, url } = repository(plugin('ads', { settings: { appId: { description: 'The app id', platforms: ['android'] }, note: { optional: true } } }));
  assert.ok(dir);
  const added = await n2build(project(), 'add', url);
  assert.equal(added.code, 0, added.error);
  assert.ok(added.lines.includes('Setting build.pluginSettings.ads.appId (android): The app id'), added.lines.join('\n'));
  assert.ok(added.lines.includes('Setting (optional) build.pluginSettings.ads.note'));
  // A manifest that no build would take: nothing is added
  const dir2 = project();
  const refused = await n2build(dir2, 'add', repository(plugin('ads', { settings: { clientToken: {} } })).url);
  assert.equal(refused.code, 1);
  assert.match(refused.error, /The plugin 'ads'.*n2plugin\.json: settings\.clientToken/);
  assert.ok(!fs.existsSync(path.join(dir2, 'plugins')));
  assert.equal(read(dir2, 'project.n2proj'), PROJECT);
});

test('the plugin list is edited in place: nothing else of project.n2proj changes', () => {
  assert.equal(withPluginList(PROJECT, ['a']), PROJECT.replace('{\n', '{\n    "build": {\n        "plugins": ["a"]\n    },\n'));
  assert.equal(withPluginList('{}', ['a']), '{\n  "build": {\n    "plugins": ["a"]\n  }\n}');
  assert.equal(withPluginList('{\n  "x": 1.0,\n  "build": {\n    "icon": "i"\n  }\n}', ['a', 'b']), '{\n  "x": 1.0,\n  "build": {\n    "plugins": ["a", "b"],\n    "icon": "i"\n  }\n}');
  assert.equal(withPluginList('{\r\n\t"build": {}\r\n}', ['a']), '{\r\n\t"build": {\r\n\t\t"plugins": ["a"]\r\n\t}\r\n}');
  assert.equal(withPluginList('{"plugins": [1], "build": {"x": {"plugins": [2]}, "plugins": [ "a",\n "b" ], "y": 1e3}}', ['b']), '{"plugins": [1], "build": {"x": {"plugins": [2]}, "plugins": ["b"], "y": 1e3}}');
  assert.throws(() => withPluginList('{"build": 3}', ['a']), /not an object/);
});

test('a plugin by its git address: copied at a commit, listed, recorded, and nothing of it run', async () => {
  const { dir: source, url } = repository(plugin('mine', {}, { 'data.bin': Buffer.from([0, 13, 10]), 'bin/linux-x86_64/libmine.so': 'old build' }));
  git(source, 'tag', '1.0');
  const head = git(source, 'rev-parse', 'HEAD');
  const dir = project();
  const added = await n2build(dir, 'add', url, '--version', '1.0');
  assert.equal(added.code, 0, added.error);
  assert.deepEqual([added.result.plugin, added.result.version, added.result.commit], ['mine', '1.0', head]);
  assert.ok(added.lines.some((line) => /licence MIT/.test(line)));
  assert.ok(added.lines.some((line) => /Nothing was built/.test(line)));
  assert.deepEqual(JSON.parse(read(dir, 'project.n2proj')).build, { plugins: ['mine'] });
  assert.ok(read(dir, 'project.n2proj').includes('"gravity": -10.0'));
  assert.deepEqual(fs.readdirSync(path.join(dir, 'plugins', 'mine')).sort(), ['CMakeLists.txt', 'data.bin', 'n2plugin.json', 'src'], 'no .git, and no builds of a plugin that has its sources');
  assert.deepEqual(Object.keys(lock(dir).mine), ['source', 'version', 'commit', 'files']);
  assert.deepEqual(Object.keys(lock(dir).mine.files), ['CMakeLists.txt', 'data.bin', 'n2plugin.json', 'src/a.c']);

  // Again: nothing to do. The project's own git may have changed the line ends, and n2build plugins writes into bin
  write(dir, { 'plugins/mine/src/a.c': 'int a;\r\n', 'plugins/mine/bin/linux-x86_64/libmine.so': 'built' });
  assert.ok((await n2build(dir, 'add', url, '--version', '1.0')).lines.some((line) => /in the project already/.test(line)));
  assert.deepEqual((await n2build(dir, 'list')).result.plugins.map(({ name, state, version, listed }) => [name, state, version, listed]), [['mine', 'as-added', '1.0', true]]);

  // An update takes away what the new version no longer has, and keeps what the developer put there
  write(dir, { 'plugins/mine/redist/vendor64.dll': 'sdk' });
  fs.rmSync(path.join(source, 'src', 'a.c'));
  const second = commit(source, { 'lib/b.c': 'int b;\n' });
  const updated = await n2build(dir, 'add', url);
  assert.equal(updated.code, 0, updated.error);
  assert.equal(updated.result.version, second, 'without a version: the newest commit, by its hash');
  assert.ok(updated.lines.some((line) => /Updated mine from 1\.0/.test(line)));
  assert.deepEqual(fs.readdirSync(path.join(dir, 'plugins', 'mine')).sort(), ['CMakeLists.txt', 'bin', 'data.bin', 'lib', 'n2plugin.json', 'redist']);

  // A version that is no longer what it was
  assert.equal((await n2build(dir, 'add', url, '--version', '1.0')).code, 0);
  git(source, 'tag', '-f', '1.0');
  assert.match((await n2build(dir, 'add', url, '--version', '1.0')).error, /Version 1\.0 of 'mine' is not what it was/);
  // Changes of the developer's are not written over
  write(dir, { 'plugins/mine/src/a.c': 'int mine;\n' });
  assert.match((await n2build(dir, 'add', url)).error, /was changed since it was added \(src\/a\.c\)/);
  assert.equal((await n2build(dir, 'list')).result.plugins[0].state, 'changed');
  assert.match((await n2build(dir, 'remove', 'mine')).error, /\(src\/a\.c, redist\/vendor64\.dll\).*--force/);
  assert.ok(fs.existsSync(path.join(dir, 'plugins', 'mine')));
  const removed = await n2build(dir, 'remove', 'mine', '--force');
  assert.equal(removed.code, 0, removed.error);
  assert.deepEqual(fs.readdirSync(path.join(dir, 'plugins')), []);
  assert.deepEqual(JSON.parse(read(dir, 'project.n2proj')).build, { plugins: [] });
});

test('a plugin by its name: the repository\'s index pins each version to a commit', async () => {
  const { dir: source, url } = repository(Object.fromEntries(Object.entries(plugin('steam')).map(([file, text]) => [`plugins/steam/${file}`, text])));
  const first = git(source, 'rev-parse', 'HEAD');
  const second = commit(source, { 'plugins/steam/src/a.c': 'int two;\n' });
  commit(source, { 'n2plugins.json': { format: 1, plugins: {
    steam: { latest: '1.1', versions: { '1.0': first, 1.1: second }, licence: 'MIT', platforms: ['windows'], description: 'Achievements' },
    broken: { latest: '1.0', versions: { '1.0': 'main' } } } } });
  const dir = project('{"build": {"plugins": ["own"]}}');
  write(dir, { 'plugins/own/CMakeLists.txt': '' });
  assert.equal((await n2build(dir, 'add', 'steam', '--version', '1.0', '--repository', url)).code, 0);
  assert.equal(read(dir, 'plugins/steam/src/a.c'), 'int a;\n');
  const { source: from, folder, version, commit: at } = lock(dir).steam;
  assert.deepEqual([from, folder, version, at], [url, 'plugins/steam', '1.0', first]);
  assert.equal((await n2build(dir, 'add', 'steam', '--repository', url)).result.version, '1.1');
  assert.equal(read(dir, 'plugins/steam/src/a.c'), 'int two;\n');
  assert.equal(read(dir, 'project.n2proj'), '{"build": {"plugins": ["own", "steam"]}}');
  assert.match((await n2build(dir, 'add', 'steam', '--version', '2.0', '--repository', url)).error, /no version 2\.0 of 'steam' \(it has 1\.0, 1\.1\)/);
  assert.match((await n2build(dir, 'add', 'broken', '--repository', url)).error, /no version 1\.0 of 'broken'/, 'a branch is no version');
  assert.match((await n2build(dir, 'add', 'toString', '--repository', url)).error, /has no plugin 'toString' \(it has broken, steam\)/);
  assert.match((await n2build(dir, 'add', 'steam', '--folder', 'x', '--repository', url)).error, /--folder and --name are for/);
  const available = await n2build(dir, 'list', '--available', '--repository', url);
  assert.deepEqual(available.result.plugins[0], { name: 'steam', latest: '1.1', versions: ['1.0', '1.1'], platforms: ['windows'], licence: 'MIT', description: 'Achievements' });
  assert.deepEqual((await n2build(dir, 'list')).result.plugins.map(({ name, state }) => [name, state]), [['own', 'by-hand'], ['steam', 'as-added']]);
  const probe = systemProbe();
  const ctx = { ...probe, env: { ...probe.env, N2BUILD_PLUGIN_REPOSITORY: url } };
  assert.equal((await n2buildWith(ctx, dir, 'list', '--available')).result.plugins.length, 2);
  assert.match((await n2build(dir, 'remove', 'own')).error, /did not add a plugin 'own'.*yourself/);
  assert.equal((await n2build(dir, 'remove', 'steam')).code, 0);
  assert.equal(read(dir, 'project.n2proj'), '{"build": {"plugins": ["own"]}}');
});

test('without another repository, a name is looked up in the engine\'s own', async () => {
  // Nothing goes over the network here: git's fetch is answered with a failure
  for (const variable of [undefined, '']) {
    const fetched = [];
    const probe = systemProbe();
    const ctx = { ...probe, env: { ...probe.env, N2BUILD_PLUGIN_REPOSITORY: variable }, run: (command, args, options) => {
      if (!args.includes('fetch')) return probe.run(command, args, options);
      fetched.push(args.at(-2));
      return { status: 1, stdout: '', stderr: 'offline' };
    } };
    assert.match((await n2buildWith(ctx, project(), 'add', 'steam')).error, /offline/);
    assert.match((await n2buildWith(ctx, project(), 'list', '--available')).error, /offline/);
    assert.deepEqual(fetched, [PLUGIN_REPOSITORY, PLUGIN_REPOSITORY]);
  }
});

test('what is not added, and that the project is then as it was', async () => {
  const dir = project();
  write(dir, { 'plugins/taken/CMakeLists.txt': 'mine' });
  const refused = async (files, message, ...args) => {
    const { url } = repository(files);
    const { code, error } = await n2build(dir, 'add', url, ...args);
    assert.equal(code, 1);
    assert.match(error, message);
  };
  await refused({ 'README.md': 'x' }, /does not say what the plugin is called/);
  await refused({ 'README.md': 'x' }, /neither a CMakeLists\.txt nor a bin folder/, '--name', 'a');
  await refused(plugin('../up'), /can't be added.*not a plugin name/);
  await refused(plugin('kernel32'), /can't be added.*system or engine library/);
  await refused(plugin('taken'), /plugins\/taken folder that n2build did not add/);
  await refused(plugin('newer', { abi: 99 }), /needs N2_PLUGIN_ABI 99/);
  await refused(plugin('a'), /has no tag 9\.9/, '--version', '9.9');
  await refused(plugin('a'), /is no tag or commit/, '--version', '--upload-pack=x');
  await refused(plugin('a'), /is no folder of a repository/, '--folder', '../x');
  await refused(plugin('a'), /has no folder gone/, '--folder', 'gone');
  // A symbolic link could lead anywhere once it is in the project
  const { dir: linked, url } = repository(plugin('linked'));
  const blob = execFileSync('git', ['-C', linked, 'hash-object', '-w', '--stdin'], { input: '../../secret', encoding: 'utf8' }).trim();
  git(linked, 'update-index', '--add', '--cacheinfo', `120000,${blob},src/link`);
  git(linked, 'commit', '-q', '-m', 'link');
  assert.match((await n2build(dir, 'add', url)).error, /src\/link is a symbolic link/);
  for (const [address, message] of [['http://example.invalid/x', /is not a git address/], ['ext::sh', /neither a plugin's name nor a git address/], ['../x', /neither a plugin's name nor a git address/], ['https://me:secret@example.invalid/x', /user name or a password/]]) {
    assert.match((await n2build(dir, 'add', address)).error, message, address);
  }
  assert.equal(read(dir, 'project.n2proj'), PROJECT);
  assert.deepEqual(fs.readdirSync(path.join(dir, 'plugins')), ['taken']);
});

test('the command line of plugins add, remove and list', () => {
  assert.deepEqual(parseArguments(['plugins', 'add', 'steam', '--project', 'p', '--version', '1.0']).options, { targetsDir: [], action: 'add', plugin: 'steam', project: 'p', version: '1.0' });
  assert.equal(parseArguments(['plugins', '--project', 'p']).options.action, undefined, 'without one of them, the plugins are built');
  for (const args of [['add'], ['add', '--project', 'p'], ['remove', '--project', 'p'], ['add', 'a'], ['list'], ['update', 'a', '--project', 'p']]) {
    assert.throws(() => parseArguments(['plugins', ...args]), UsageError, args.join(' '));
  }
});

test('a dry run says what would be added and leaves the project as it is; --expect-commit takes only the commit that was shown', async () => {
  const repo = repository(plugin('ads', { settings: { appId: { description: 'The app\'s id' } } }));
  const dir = project();
  const shown = await n2build(dir, 'add', repo.url, '--dry-run');
  assert.equal(shown.code, 0, shown.error);
  const first = git(repo.dir, 'rev-parse', 'HEAD');
  assert.deepEqual([shown.result.dryRun, shown.result.name, shown.result.commit, shown.result.source, shown.result.licence, shown.result.settings.appId.description],
    [true, 'ads', first, repo.url, 'MIT', 'The app\'s id']);
  assert.equal(read(dir, 'project.n2proj'), PROJECT);
  assert.equal(fs.existsSync(path.join(dir, 'plugins')), false);

  const second = commit(repo.dir, { 'src/a.c': 'int b;\n' });
  const moved = await n2build(dir, 'add', repo.url, '--expect-commit', first);
  assert.equal(moved.code, 1);
  assert.ok(moved.error.includes(second) && moved.error.includes(first), moved.error);
  assert.equal(fs.existsSync(path.join(dir, 'plugins')), false);
  // The commit itself still can be named, however far the branch went on
  const added = await n2build(dir, 'add', repo.url, '--version', first, '--expect-commit', first);
  assert.equal(added.code, 0, added.error);
  assert.equal(lock(dir).ads.commit, first);

  const update = await n2build(dir, 'add', repo.url, '--version', second, '--dry-run');
  assert.deepEqual([update.result.updatedFrom, lock(dir).ads.commit], [first, first]);
  assert.throws(() => parseArguments(['plugins', 'add', 'x', '--project', dir, '--expect-commit', 'abc']), UsageError);
  assert.throws(() => parseArguments(['plugins', 'remove', 'x', '--project', dir, '--dry-run']), UsageError);
});

test('the same plugin from another place is named as a replacement; an unlisted one is listed again', async () => {
  const [mine, other] = [repository(plugin('ads')), repository(plugin('ads', { note: 'x' }))];
  const dir = project();
  await n2build(dir, 'add', mine.url);
  const shown = await n2build(dir, 'add', other.url, '--dry-run');
  assert.deepEqual([shown.result.replaces.source, shown.result.unchanged], [mine.url, false]);
  assert.ok(shown.lines.some((line) => typeof line === 'string' && line.includes(`from ${mine.url}`)));
  assert.equal((await n2build(dir, 'add', mine.url, '--dry-run')).result.replaces, undefined);

  write(dir, { 'project.n2proj': PROJECT });
  assert.equal((await n2build(dir, 'add', mine.url, '--dry-run')).result.unchanged, false);
  await n2build(dir, 'add', mine.url);
  assert.deepEqual(JSON.parse(read(dir, 'project.n2proj')).build.plugins, ['ads']);
  assert.equal((await n2build(dir, 'add', mine.url, '--dry-run')).result.unchanged, true);
});

test('a project setting saved while the plugin was fetched stays', async () => {
  const repo = repository(plugin('ads'));
  const dir = project();
  const probe = systemProbe();
  let saved = false;
  // The first program n2build starts is git: by then it has read the project
  const ctx = new Proxy(probe, {
    get(target, key) {
      const value = target[key];
      if (typeof value !== 'function') return value;
      return (...args) => {
        if (!saved && args.some((arg) => Array.isArray(arg) && arg.includes('fetch'))) {
          saved = true;
          write(dir, { 'project.n2proj': PROJECT.replace('-10.0', '-3.5') });
        }
        return value.apply(target, args);
      };
    },
  });
  const added = await n2buildWith(ctx, dir, 'add', repo.url);
  assert.equal(added.code, 0, added.error);
  assert.ok(saved);
  assert.deepEqual([JSON.parse(read(dir, 'project.n2proj')).settings.gravity, JSON.parse(read(dir, 'project.n2proj')).build.plugins], [-3.5, ['ads']]);
});

test('--same-source: a plugin from another repository is not replaced, one from this repository is updated', async () => {
  const mine = repository(plugin('ads'));
  const theirs = repository(plugin('ads', { licence: 'other' }));
  const dir = project();
  assert.equal((await n2build(dir, 'add', mine.url, '--same-source')).code, 0);
  const before = read(dir, 'plugins/n2plugins.lock.json');
  for (const more of [['--dry-run'], []]) {
    const refused = await n2build(dir, 'add', theirs.url, '--same-source', ...more);
    assert.notEqual(refused.code, 0);
    assert.match(refused.error, /has 'ads' from .*, not from /);
  }
  assert.equal(read(dir, 'plugins/n2plugins.lock.json'), before);
  commit(mine.dir, { 'src/a.c': 'int b;\n' });
  assert.equal((await n2build(dir, 'add', mine.url, '--same-source')).code, 0);
  assert.throws(() => parseArguments(['plugins', 'remove', 'x', '--project', dir, '--same-source']), UsageError);
});

test('an index that names another folder meanwhile: --expect-folder refuses it', async () => {
  const repo = repository(Object.fromEntries(['a', 'b'].flatMap((folder) => Object.entries(plugin('ads')).map(([file, text]) => [`${folder}/${file}`, text]))));
  const pinned = git(repo.dir, 'rev-parse', 'HEAD');
  const index = (folder) => commit(repo.dir, { 'n2plugins.json': { format: 1, plugins: { ads: { folder, latest: '1.0', versions: { '1.0': pinned } } } } });
  const dir = project();
  index('a');
  assert.equal((await n2build(dir, 'add', 'ads', '--repository', repo.url, '--dry-run')).result.folder, 'a');
  index('b');
  const refused = await n2build(dir, 'add', 'ads', '--repository', repo.url, '--expect-commit', pinned, '--expect-folder', 'a');
  assert.match(refused.error, /ads is in b now, not in a/);
  assert.equal(fs.existsSync(path.join(dir, 'plugins')), false);
  assert.equal((await n2build(dir, 'add', 'ads', '--repository', repo.url, '--expect-commit', pinned, '--expect-folder', 'b')).code, 0);
  assert.equal(parseArguments(['plugins', 'add', 'x', '--project', dir, '--expect-folder=']).options.expectFolder, '');
});

// Another process has the plugin's library loaded, as an editor's host has
test('a file in use can be updated and removed', { skip: process.platform !== 'win32' && 'only Windows keeps a file that is in use' }, async () => {
  const library = fs.readFileSync(path.join(process.env.SystemRoot, 'System32', 'version.dll'));
  const repo = repository({ 'n2plugin.json': { name: 'ads' }, 'bin/windows-x86_64/ads.dll': library });
  const dir = project();
  const first = await n2build(dir, 'add', repo.url);
  assert.equal(first.code, 0, first.error);
  const loaded = path.join(dir, 'plugins', 'ads', 'bin', 'windows-x86_64', 'ads.dll');
  const child = spawn('powershell.exe', ['-NoProfile', '-Command', `Add-Type -Name K -Namespace N -MemberDefinition '[DllImport("kernel32", CharSet=CharSet.Unicode)] public static extern System.IntPtr LoadLibrary(string p);';`
    + ` [N.K]::LoadLibrary('${loaded}') -ne 0; [Console]::In.ReadLine()`], { stdio: ['pipe', 'pipe', 'ignore'] });
  try {
    const said = await new Promise((resolve, reject) => { child.once('error', reject).once('exit', reject).stdout.once('data', (data) => resolve(String(data).trim())); });
    assert.equal(said, 'True');
    commit(repo.dir, { 'bin/windows-x86_64/ads.dll': 'new' });
    const updated = await n2build(dir, 'add', repo.url);
    assert.equal(updated.code, 0, updated.error);
    assert.equal(fs.readFileSync(loaded, 'utf8'), 'new');
    assert.equal(fs.readdirSync(path.join(dir, '.n2', 'plugins-in-use')).length, 1);
    fs.writeFileSync(loaded, 'new');
    const removed = await n2build(dir, 'remove', 'ads');
    assert.equal(removed.code, 0, removed.error);
    assert.equal(fs.existsSync(path.join(dir, 'plugins', 'ads')), false);
  } finally {
    const gone = child.exitCode === null ? new Promise((resolve) => { child.once('exit', resolve); }) : null;
    child.kill();
    await gone;
  }
  await n2build(dir, 'add', repo.url);
  assert.deepEqual(fs.readdirSync(path.join(dir, '.n2', 'plugins-in-use')), []);
});

/** Runs n2build with a disk that is full at the count-th file that is moved into place */
async function cutOff(count, dir, ...args) {
  const rename = fs.renameSync;
  let left = count;
  fs.renameSync = (from, to) => {
    if (String(to).includes(`${path.sep}ads${path.sep}`) && --left === 0) throw Object.assign(new Error('no space left'), { code: 'ENOSPC' });
    rename(from, to);
  };
  try {
    return await n2build(dir, ...args);
  } finally {
    fs.renameSync = rename;
  }
}

test('a change that is cut off can be repaired: by adding again, by the older version, or by removing', async () => {
  const repo = repository(plugin('ads', {}, { 'src/b.c': 'int b;\n' }));
  const first = git(repo.dir, 'rev-parse', 'HEAD');
  commit(repo.dir, { 'src/a.c': 'int a2;\n', 'src/b.c': 'int b2;\n', 'src/c.c': 'int c2;\n' });
  const second = git(repo.dir, 'rev-parse', 'HEAD');
  const other = repository(plugin('other'));
  const files = (dir) => ['a', 'b', 'c'].map((name) => (fs.existsSync(path.join(dir, `plugins/ads/src/${name}.c`)) ? read(dir, `plugins/ads/src/${name}.c`) : null));
  const states = async (dir) => (await n2build(dir, 'list')).result.plugins.map(({ name, state }) => `${name} ${state}`);

  // A new plugin
  for (const repair of ['add', 'remove']) {
    const dir = project();
    assert.notEqual((await cutOff(2, dir, 'add', repo.url)).code, 0);
    assert.deepEqual(await states(dir), ['ads interrupted']);
    assert.match((await n2build(dir, 'add', other.url)).error, /plugins\/ads was cut off/);
    assert.equal((await n2build(dir, 'add', repo.url, '--same-source', '--dry-run')).code, 0);
    const repaired = await n2build(dir, repair, repair === 'add' ? repo.url : 'ads');
    assert.equal(repaired.code, 0, repaired.error);
    assert.deepEqual(await states(dir), repair === 'add' ? ['ads as-added'] : []);
    assert.equal(fs.existsSync(path.join(dir, 'plugins', 'ads')), repair === 'add');
    assert.equal(fs.existsSync(path.join(dir, '.n2', 'plugin-change.json')), false);
  }

  // An update, cut off twice, then finished, undone or removed; a file of the user's own and a changed one are still theirs
  for (const repair of [second, first, 'remove']) {
    const dir = project();
    assert.equal((await n2build(dir, 'add', repo.url, '--version', first)).code, 0);
    assert.notEqual((await cutOff(1, dir, 'add', repo.url)).code, 0);
    assert.notEqual((await cutOff(4, dir, 'add', repo.url)).code, 0);
    assert.deepEqual(await states(dir), ['ads interrupted']);
    const half = read(dir, 'plugins/ads/src/a.c');
    fs.writeFileSync(path.join(dir, 'plugins/ads/src/a.c'), 'int mine;\n');
    assert.match((await n2build(dir, 'add', repo.url)).error, /was changed since it was added \(src\/a\.c\)/);
    assert.match((await n2build(dir, 'remove', 'ads')).error, /src\/a\.c/);
    fs.writeFileSync(path.join(dir, 'plugins/ads/src/a.c'), half);
    const repaired = repair === 'remove' ? await n2build(dir, 'remove', 'ads') : await n2build(dir, 'add', repo.url, '--version', repair);
    assert.equal(repaired.code, 0, repaired.error);
    assert.deepEqual(files(dir), repair === second ? ['int a2;\n', 'int b2;\n', 'int c2;\n'] : repair === first ? ['int a;\n', 'int b;\n', null] : [null, null, null]);
    assert.deepEqual(await states(dir), repair === 'remove' ? [] : ['ads as-added']);
  }
});

test('--keep-project-file leaves project.n2proj to the caller', async () => {
  const repo = repository(plugin('ads'));
  const dir = project();
  const before = read(dir, 'project.n2proj');
  assert.equal((await n2build(dir, 'add', repo.url, '--keep-project-file')).code, 0);
  assert.equal((await n2build(dir, 'add', repo.url, '--keep-project-file')).code, 0);
  assert.equal((await n2build(dir, 'remove', 'ads', '--keep-project-file')).code, 0);
  assert.equal(read(dir, 'project.n2proj'), before);
  assert.throws(() => parseArguments(['plugins', 'list', '--project', dir, '--keep-project-file']), UsageError);
});

test('a refused address is shown without its password', async () => {
  const refused = await n2build(project(), 'add', 'ads', '--repository', 'http://user:hunter2@host.example/x.git');
  assert.match(refused.error, /http:\/\/host\.example\/x\.git/);
  assert.doesNotMatch(refused.error, /hunter2|user:/);
});

test('cut off again and again, with other versions each time: every file is still known', async () => {
  const repo = repository({ ...plugin('ads'), x: 'one', 'src/b.c': 'int b1;\n' });
  const versions = [git(repo.dir, 'rev-parse', 'HEAD')];
  // A file that becomes a folder, and back
  fs.rmSync(path.join(repo.dir, 'x'));
  commit(repo.dir, { 'x/y': 'two', 'src/a.c': 'int a2;\n', 'src/b.c': 'int b2;\n' });
  versions.push(git(repo.dir, 'rev-parse', 'HEAD'));
  commit(repo.dir, { 'x/y': 'three', 'src/a.c': 'int a3;\n', 'src/b.c': 'int b3;\n' });
  versions.push(git(repo.dir, 'rev-parse', 'HEAD'));
  for (const repair of [...versions, 'remove']) {
    for (let count = 1; count <= 5; count++) {
      const dir = project();
      assert.equal((await n2build(dir, 'add', repo.url, '--version', versions[0])).code, 0);
      await cutOff(count, dir, 'add', repo.url, '--version', versions[1]);
      await cutOff(6 - count, dir, 'add', repo.url, '--version', versions[2]);
      const repaired = repair === 'remove' ? await n2build(dir, 'remove', 'ads') : await n2build(dir, 'add', repo.url, '--version', repair);
      assert.equal(repaired.code, 0, `${count} ${repair}: ${repaired.error}`);
      const states = (await n2build(dir, 'list')).result.plugins.map(({ state }) => state);
      assert.deepEqual(states, repair === 'remove' ? [] : ['as-added'], `${count} ${repair}`);
      assert.equal(fs.existsSync(path.join(dir, '.n2', 'plugin-change.json')), false);
    }
  }
});

test('a half-changed plugin is not built, and adding a plugin that is there already does not hide it', async () => {
  const repo = repository(plugin('ads'));
  const other = repository(plugin('other'));
  const dir = project();
  assert.equal((await n2build(dir, 'add', other.url)).code, 0);
  await cutOff(2, dir, 'add', repo.url, '--keep-project-file');
  assert.match((await n2build(dir, 'add', other.url)).error, /plugins\/ads was cut off/);
  assert.match((await n2build(dir, 'remove', 'other')).error, /plugins\/ads was cut off/);
  assert.ok(fs.existsSync(path.join(dir, '.n2', 'plugin-change.json')));
  const file = path.join(dir, 'project.n2proj');
  fs.writeFileSync(file, JSON.stringify({ ...JSON.parse(fs.readFileSync(file, 'utf8')), build: { plugins: ['ads', 'other'] } }));
  for (const args of [['build', '--target', { win32: 'windows', linux: 'linux', darwin: 'macos' }[process.platform]], ['plugins']]) {
    const results = [];
    const reporter = { result: (result) => results.push(result), log() {}, step() {}, warning() {}, out() {}, targets() {}, doctor() {} };
    assert.notEqual(await main([...args, '--project', dir, '--allow-plugins', '--dry-run'], { reporter }), 0);
    assert.match(results[0].error, /plugins\/ads was cut off before it was done/);
  }
});

test('a removal that was cut off after the CMakeLists.txt was deleted is finished, built libraries included', async () => {
  const repo = repository(plugin('ads'));
  const dir = project();
  assert.equal((await n2build(dir, 'add', repo.url)).code, 0);
  fs.mkdirSync(path.join(dir, 'plugins', 'ads', 'bin', 'linux-x86_64'), { recursive: true });
  fs.writeFileSync(path.join(dir, 'plugins', 'ads', 'bin', 'linux-x86_64', 'libads.so'), 'built');
  const entry = JSON.parse(read(dir, 'plugins/n2plugins.lock.json')).plugins.ads;
  fs.writeFileSync(path.join(dir, '.n2', 'plugin-change.json'), JSON.stringify({ name: 'ads', before: entry, attempts: [] }));
  fs.rmSync(path.join(dir, 'plugins', 'ads', 'CMakeLists.txt'));
  const removed = await n2build(dir, 'remove', 'ads');
  assert.equal(removed.code, 0, removed.error);
  assert.equal(fs.existsSync(path.join(dir, 'plugins', 'ads')), false);
});
