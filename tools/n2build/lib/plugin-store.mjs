// Native plugins from elsewhere (docs/scripting-lua.html#native-plugins-add): copies a plugin at a fixed version out of a git
// repository into plugins/<name>/ and lists it in the project's build.plugins. Nothing of it is built or run here: a plugin
// is native code with the game's full rights, so building it still needs --allow-plugins.
//
//   addPlugin        by its name in a plugin repository (one with an n2plugins.json at its root), or by a git URL
//   removePlugin     takes one away again
//   listPlugins      the project's plugins, where each came from, and whether its files are as they came
//   availablePlugins what a plugin repository has
//   withPluginList   project.n2proj's text with another build.plugins, and nothing else changed
//
// plugins/n2plugins.lock.json records each plugin's source, version, commit and the SHA-256 of every file, so that an update is
// a choice someone sees, and a version that is no longer what it was is refused.
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

import { PLUGIN_MANIFEST, readManifestIn, readPluginList } from './plugins.mjs';
import { BuildError } from './report.mjs';

export const PLUGIN_INDEX = 'n2plugins.json';
export const PLUGIN_LOCK = 'n2plugins.lock.json';
/** Where a plugin given by its name comes from, unless another repository is named */
export const PLUGIN_REPOSITORY = 'https://github.com/EpicNicks/N2Engine-Plugins.git';
const FORMAT = 1;
const MAX_FILES = 5000;
const MAX_BYTES = 512 * 1024 * 1024;
const COMMIT = /^[0-9a-f]{40}([0-9a-f]{24})?$/;
// What building leaves in the folder of a plugin that has sources (n2build plugins, the .NET SDK)
const BUILD_OUTPUT = ['bin', 'obj'];

// --- the project's file ---------------------------------------------------------------------------------------------

/** Where the value of `keys` is in a JSON text: {start, end}, or {inside} with the offset after the '{' that lacks the key */
function findValue(text, keys) {
  let at = 0;
  const space = () => { while (/\s/.test(text[at] ?? '')) ++at; };
  const string = () => {
    const start = at++;
    while (text[at] !== '"') at += text[at] === '\\' ? 2 : 1;
    return JSON.parse(text.slice(start, ++at));
  };
  const skip = () => {
    space();
    if (text[at] === '"') string();
    else if (text[at] === '{' || text[at] === '[') {
      let depth = 0;
      do {
        if (text[at] === '"') { string(); continue; }
        if (text[at] === '{' || text[at] === '[') ++depth;
        if (text[at] === '}' || text[at] === ']') --depth;
        ++at;
      } while (depth > 0);
    } else while (/[^\s,\]}]/.test(text[at] ?? ' ')) ++at;
  };
  const find = ([key, ...rest]) => {
    space();
    if (key === undefined) {
      const start = at;
      skip();
      return { start, end: at };
    }
    if (text[at] !== '{') return null;
    const inside = ++at;
    for (;;) {
      space();
      if (text[at] === '}') return { inside, missing: [key, ...rest], empty: text.slice(inside, at).trim() === '' };
      const name = string();
      space();
      ++at; // the colon
      if (name === key) return find(rest);
      skip();
      space();
      if (text[at] === ',') ++at;
    }
  };
  return find(keys);
}

export function withPluginList(text, names) {
  const list = `[${names.map((name) => JSON.stringify(name)).join(', ')}]`;
  const place = findValue(text, ['build', 'plugins']);
  if (place === null) throw new Error('build: not an object');
  let changed;
  if (place.start !== undefined) {
    changed = text.slice(0, place.start) + list + text.slice(place.end);
  } else {
    const newline = text.includes('\r\n') ? '\r\n' : '\n';
    const unit = /\n([ \t]+)"/.exec(text)?.[1] ?? '  ';
    // The key goes first in its object, as deep as that object's own keys are
    const depth = place.missing.length === 2 ? 1 : 2;
    const value = place.missing.length === 2 ? `{${newline}${unit.repeat(2)}"plugins": ${list}${newline}${unit}}` : list;
    changed = `${text.slice(0, place.inside)}${newline}${unit.repeat(depth)}${JSON.stringify(place.missing[0])}: ${value}`
      + (place.empty ? `${newline}${unit.repeat(depth - 1)}${text.slice(text.indexOf('}', place.inside))}` : `,${text.slice(place.inside)}`);
  }
  // Every other key as it was, or nothing is written
  const wanted = JSON.parse(text);
  wanted.build = { ...wanted.build, plugins: names };
  if (canonical(JSON.parse(changed)) !== canonical(wanted)) throw new Error('its "build" could not be edited: add the plugin to build.plugins by hand');
  return changed;
}

function canonical(value) {
  if (Array.isArray(value)) return `[${value.map(canonical).join()}]`;
  if (value !== null && typeof value === 'object') return `{${Object.keys(value).sort().map((key) => `${JSON.stringify(key)}:${canonical(value[key])}`).join()}}`;
  return JSON.stringify(value);
}

function openProject(projectDir) {
  const file = path.join(projectDir, 'project.n2proj');
  if (!fs.existsSync(file)) throw new BuildError(`${projectDir} is not a project folder: it has no project.n2proj`);
  const text = fs.readFileSync(file, 'utf8');
  try {
    return { file, text, names: readPluginList(JSON.parse(text)) };
  } catch (error) {
    throw new BuildError(`${file}: ${error.message}`);
  }
}

/** The file as it will be: worked out before anything is written */
function editedProject(project, names) {
  try {
    return withPluginList(project.text, names);
  } catch (error) {
    throw new BuildError(`${project.file}: ${error.message}`);
  }
}

// --- the record -----------------------------------------------------------------------------------------------------

function readLock(projectDir) {
  const file = path.join(projectDir, 'plugins', PLUGIN_LOCK);
  if (!fs.existsSync(file)) return {};
  let lock;
  try {
    lock = JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch (error) {
    throw new BuildError(`${file}: not valid JSON (${error.message})`);
  }
  if (lock?.format !== FORMAT || lock.plugins === null || typeof lock.plugins !== 'object') throw new BuildError(`${file}: not a record this n2build can read`);
  for (const [name, entry] of Object.entries(lock.plugins)) {
    if (entry === null || typeof entry !== 'object' || entry.files === null || typeof entry.files !== 'object' || !Object.keys(entry.files).every(isPlainPath)) {
      throw new BuildError(`${file}: the entry of '${name}' is damaged`);
    }
  }
  return lock.plugins;
}

/** A file is written whole or not at all: beside the project's plugins first, then moved into place */
function writeWhole(projectDir, file, text) {
  const temporary = asidePath(projectDir);
  fs.writeFileSync(temporary, text);
  fs.renameSync(temporary, file);
}

/** A new name in the folder that the next plugins add or remove empties */
function asidePath(projectDir) {
  const aside = path.join(projectDir, '.n2', 'plugins-in-use');
  fs.mkdirSync(aside, { recursive: true });
  return path.join(aside, crypto.randomUUID());
}

// Written before the first file of a plugin changes and deleted after the last: {name, before, attempts}, entries of the
// record: what was there, and each version that was begun since. When it is there, a change was cut off, and every file is as
// one of them has it (or is missing).
const journalFile = (projectDir) => path.join(projectDir, '.n2', 'plugin-change.json');

function readJournal(projectDir) {
  try {
    const journal = JSON.parse(fs.readFileSync(journalFile(projectDir), 'utf8'));
    const entries = [journal.before, ...journal.attempts].filter((entry) => entry !== null);
    return typeof journal.name === 'string' && entries.length > 0 && entries.every((entry) => Object.keys(entry.files).every(isPlainPath)) ? journal : null;
  } catch {
    return null;
  }
}

/** The plugin whose adding, updating or removing was cut off, or undefined */
export function interruptedPlugin(projectDir) {
  return readJournal(projectDir)?.name;
}

/** The record, where the entry of an interrupted plugin takes each file as either version has it, so that it can be repaired */
function readRecord(projectDir) {
  const plugins = readLock(projectDir);
  const journal = readJournal(projectDir);
  if (!journal) return plugins;
  const files = {};
  for (const entry of [journal.before, ...journal.attempts]) {
    for (const [file, hash] of Object.entries(entry?.files ?? {})) files[file] = [...(Object.hasOwn(files, file) ? files[file] : []), hash];
  }
  return { ...plugins, [journal.name]: { ...(journal.before ?? journal.attempts[0]), files, interrupted: true } };
}

/** One plugin at a time may be half changed */
function refuseBesideInterrupted(projectDir, name) {
  const pending = interruptedPlugin(projectDir);
  if (pending !== undefined && pending !== name) {
    throw new BuildError(`Changing plugins/${pending} was cut off before it was done: add that plugin again, or remove it, first`);
  }
}

/** Before anything is written. after: the version that is begun, null for a removal */
function beginChange(projectDir, name, before, after) {
  refuseBesideInterrupted(projectDir, name);
  emptyAside(projectDir);
  const { before: first, attempts } = readJournal(projectDir) ?? { before, attempts: [] };
  const known = attempts.some((entry) => canonical(entry) === canonical(after));
  writeWhole(projectDir, journalFile(projectDir), JSON.stringify({ name, before: first, attempts: after === null || known ? attempts : [...attempts, after] }));
}

function writeLock(projectDir, plugins) {
  const file = path.join(projectDir, 'plugins', PLUGIN_LOCK);
  const names = Object.keys(plugins).sort();
  if (names.length === 0) fs.rmSync(file, { force: true });
  else writeWhole(projectDir, file, `${JSON.stringify({ format: FORMAT, plugins: Object.fromEntries(names.map((name) => [name, plugins[name]])) }, null, 2)}\n`);
}

const isPlainPath = (file) => !/[\\:\0]/.test(file) && file.split('/').every((part) => part !== '' && part !== '.' && part !== '..');

/** The SHA-256 of a file. Text counts with '\n' line ends, which a checkout of the game's own repository may have changed */
function hashFile(file) {
  const data = fs.readFileSync(file);
  const text = data.includes(0) ? data : Buffer.from(data.toString('latin1').replaceAll('\r\n', '\n'), 'latin1');
  return crypto.createHash('sha256').update(text).digest('hex');
}

/** Every file below `folder` by its path with '/'; git's own, and what building makes in a plugin with sources, are left out */
function filesOf(folder, built = fs.existsSync(path.join(folder, 'CMakeLists.txt'))) {
  const files = [];
  const walk = (relative) => {
    for (const entry of fs.readdirSync(path.join(folder, relative), { withFileTypes: true })) {
      const name = relative ? `${relative}/${entry.name}` : entry.name;
      if (name === '.git' || (built && BUILD_OUTPUT.includes(name))) continue;
      if (entry.isDirectory()) walk(name);
      else files.push(name);
    }
  };
  walk('');
  return files.sort();
}

/** How plugins/<name> differs from its record: files changed or missing, and files that did not come with it */
function differences(folder, entry) {
  const changed = Object.entries(entry.files).filter(([file, hash]) => {
    const local = path.join(folder, ...file.split('/'));
    if (entry.interrupted && !fs.existsSync(local)) return false;
    // One version has a file where another has a folder
    if (entry.interrupted && fs.statSync(local).isDirectory()) return !Object.keys(entry.files).some((other) => other.startsWith(`${file}/`));
    return !fs.existsSync(local) || !fs.statSync(local).isFile() || ![hash].flat().includes(hashFile(local));
  }).map(([file]) => file);
  const added = fs.existsSync(folder) ? filesOf(folder, 'CMakeLists.txt' in entry.files || undefined).filter((file) => !(file in entry.files)) : [];
  return { changed, added };
}

const some = (files) => (files.length > 5 ? `${files.slice(0, 5).join(', ')} and ${files.length - 5} more` : files.join(', '));

// --- git ------------------------------------------------------------------------------------------------------------

/** A repository's address as it may be recorded in a project: never one with a password in it */
function checkUrl(url) {
  if (/^git@[A-Za-z0-9.-]+:[^\s]+$/.test(url)) return url;
  let parsed = null;
  try {
    parsed = new URL(url);
  } catch { /* below */ }
  if (!parsed || !['https:', 'ssh:', 'file:'].includes(parsed.protocol)) throw new BuildError(`'${url.replace(/\/\/[^/]*@/, '//')}' is not a git address n2build takes: https://..., ssh://..., git@host:... or file://...`);
  if (parsed.password || (parsed.protocol === 'https:' && parsed.username)) {
    throw new BuildError('The address has a user name or a password in it, which would be recorded in the project: leave them to git\'s own credentials');
  }
  return url;
}

const isUrl = (source) => /^[a-z+]+:\/\//i.test(source) || source.startsWith('git@');

/**
 * One commit of a repository in `dir`, and its files, without checking any out: ref is a commit, refs/tags/... or HEAD. Git
 * runs without the user's hooks and templates, asks for nothing and follows no submodule.
 */
function fetchCommit({ ctx, url, ref, dir }) {
  const git = (...args) => {
    const result = ctx.run('git', ['-C', dir, '-c', 'core.hooksPath=.git/none', '-c', 'core.autocrlf=false', '-c', 'core.eol=lf', '-c', 'core.longpaths=true', ...args],
      { env: { ...ctx.env, GIT_TERMINAL_PROMPT: '0', GIT_LFS_SKIP_SMUDGE: '1', GCM_INTERACTIVE: 'never' }, timeout: 10 * 60 * 1000, maxBuffer: 64 * 1024 * 1024 });
    if (!result) throw new BuildError('git was not found, or did not answer: adding a plugin needs it');
    return result;
  };
  git('init', '-q', '--template=');
  const fetched = git('fetch', '-q', '--depth', '1', '--no-tags', '--no-recurse-submodules', url, ref);
  if (fetched.status !== 0) {
    throw new BuildError(`${url} has no ${ref === 'HEAD' ? 'commit' : ref.replace('refs/tags/', 'tag ')} that could be fetched: ${String(fetched.stderr ?? '').trim().split('\n').at(-1) || 'git failed'}`);
  }
  const commit = String(git('rev-parse', 'FETCH_HEAD^{commit}').stdout).trim();
  if (!COMMIT.test(commit)) throw new BuildError(`${url}: ${ref} is no commit`);
  return {
    commit,
    read(file) {
      const shown = git('show', `${commit}:${file}`);
      return shown.status === 0 ? String(shown.stdout) : null;
    },
    /** Writes the files below `folder` ('' for all) and returns the folder that holds them */
    checkOut(folder) {
      const tree = String(git('ls-tree', '-r', '-l', '-z', commit, ...(folder ? ['--', `${folder}/`] : [])).stdout).split('\0').filter(Boolean)
        .map((line) => /^(\d+) \w+ [0-9a-f]+ +(\S+)\t(.*)$/s.exec(line)).map(([, mode, size, file]) => ({ mode, size: Number(size), file }));
      if (tree.length === 0) throw new BuildError(`${url} has no folder ${folder || 'with files'} at ${commit}`);
      const odd = tree.find(({ mode, file }) => !mode.startsWith('100') || !isPlainPath(file));
      if (odd) throw new BuildError(`${url}: ${odd.file} is ${odd.mode === '160000' ? 'a submodule' : odd.mode === '120000' ? 'a symbolic link' : 'no ordinary file'}, which n2build does not copy into a project`);
      if (tree.length > MAX_FILES || tree.reduce((sum, { size }) => sum + size, 0) > MAX_BYTES) {
        throw new BuildError(`${url}: ${folder || 'the repository'} has more than ${MAX_FILES} files or ${MAX_BYTES / 1024 / 1024} MB: name the plugin's folder with --folder`);
      }
      const out = git('checkout', '-q', commit, '--', folder || '.');
      if (out.status !== 0) throw new BuildError(`${url}: the files could not be written: ${String(out.stderr ?? '').trim()}`);
      return path.join(dir, ...folder.split('/').filter(Boolean));
    },
  };
}

async function inTemporaryFolder(work) {
  // Those of runs that were ended meanwhile (an editor's Cancel)
  for (const entry of fs.readdirSync(os.tmpdir())) {
    if (!/^n2build-plugin-[A-Za-z0-9]{6}$/.test(entry)) continue;
    try {
      const old = path.join(os.tmpdir(), entry);
      if (fs.statSync(old).mtimeMs < Date.now() - 24 * 60 * 60 * 1000) fs.rmSync(old, { recursive: true, force: true });
    } catch { /* another run's, or not ours to delete */ }
  }
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'n2build-plugin-'));
  try {
    return await work((name) => {
      const folder = path.join(dir, name);
      fs.mkdirSync(folder);
      return folder;
    });
  } finally {
    fs.rmSync(dir, { recursive: true, force: true, maxRetries: 3 });
  }
}

// --- a plugin repository --------------------------------------------------------------------------------------------

/** The plugins of a repository's n2plugins.json: {"format": 1, "plugins": {name: {folder, latest, versions: {version: commit}, ...}}} */
function readIndex(repository, url) {
  const text = repository.read(PLUGIN_INDEX);
  if (text === null) throw new BuildError(`${url} is no plugin repository: it has no ${PLUGIN_INDEX}`);
  let index;
  try {
    index = JSON.parse(text);
  } catch (error) {
    throw new BuildError(`${url}: ${PLUGIN_INDEX} is not valid JSON (${error.message})`);
  }
  if (index?.format !== FORMAT || index.plugins === null || typeof index.plugins !== 'object') throw new BuildError(`${url}: ${PLUGIN_INDEX} is of a format this n2build does not know`);
  return index.plugins;
}

export async function availablePlugins({ repository = PLUGIN_REPOSITORY, ctx }) {
  const url = checkUrl(repository);
  return inTemporaryFolder(async (folder) => Object.entries(readIndex(fetchCommit({ ctx, url, ref: 'HEAD', dir: folder('index') }), url)).map(([name, entry]) => (
    { name, latest: entry?.latest, versions: Object.keys(entry?.versions ?? {}), platforms: entry?.platforms, licence: entry?.licence, description: entry?.description })));
}

/** Where the asked plugin is: {url, ref, folder, version, name}; a missing version means the newest */
function resolveSource({ source, options, ctx, folder }) {
  if (isUrl(source)) {
    const { version } = options;
    if (version !== undefined && !/^[A-Za-z0-9][A-Za-z0-9._/+-]*$/.test(version)) throw new BuildError(`'${version}' is no tag or commit`);
    const ref = version === undefined ? 'HEAD' : COMMIT.test(version) ? version : `refs/tags/${version}`;
    return { url: checkUrl(source), ref, folder: options.folder ?? '', version, name: options.name };
  }
  if (options.folder !== undefined || options.name !== undefined) throw new BuildError('--folder and --name are for a plugin given by its git address');
  // Said here, before anything is fetched: 'http://...' or a path was meant as an address
  if (!/^[A-Za-z0-9_-]+$/.test(source)) throw new BuildError(`'${source}' is neither a plugin's name nor a git address n2build takes (https://..., ssh://..., git@host:... or file://...)`);
  const url = checkUrl(options.repository ?? PLUGIN_REPOSITORY);
  const plugins = readIndex(fetchCommit({ ctx, url, ref: 'HEAD', dir: folder('index') }), url);
  const entry = Object.hasOwn(plugins, source) ? plugins[source] : undefined;
  if (!entry) throw new BuildError(`${url} has no plugin '${source}' (it has ${Object.keys(plugins).sort().join(', ') || 'none'})`);
  const version = options.version ?? entry.latest;
  const commit = Object.hasOwn(entry.versions ?? {}, version) ? entry.versions[version] : undefined;
  if (!COMMIT.test(commit ?? '')) throw new BuildError(`${url} has no version ${version} of '${source}' (it has ${Object.keys(entry.versions ?? {}).join(', ') || 'none'})`);
  return { url, ref: commit, folder: entry.folder ?? `plugins/${source}`, version, name: source };
}

/** plugins/<name>/n2plugin.json's own statements about the plugin; {} without one */
function describe(folder) {
  const file = path.join(folder, PLUGIN_MANIFEST);
  if (!fs.existsSync(file)) return {};
  try {
    return JSON.parse(fs.readFileSync(file, 'utf8')) ?? {};
  } catch (error) {
    throw new BuildError(`The plugin's ${PLUGIN_MANIFEST} is not valid JSON (${error.message})`);
  }
}

// --- the commands ---------------------------------------------------------------------------------------------------

/**
 * @param options {version, folder, name, repository, dryRun, expectCommit, expectFolder, sameSource, keepProjectFile}. dryRun: every check, but the project stays as it is.
 *   expectCommit, expectFolder: any other commit, or folder of it, is refused, so what is added is what someone was shown
 *   sameSource: a plugin the project has from another repository is refused and not replaced
 *   keepProjectFile: project.n2proj stays as it is, for a caller that holds that file itself (an editor's host)
 * @returns {Promise<{name, version, commit, source, folder, settings, updatedFrom, licence, unchanged}>}
 */
export async function addPlugin({ projectDir, source, options, ctx, engineAbi }) {
  const project = openProject(projectDir);
  const lock = readRecord(projectDir);
  return inTemporaryFolder(async (folder) => {
    const from = resolveSource({ source, options, ctx, folder });
    if (from.folder !== '' && !isPlainPath(from.folder)) throw new BuildError(`'${from.folder}' is no folder of a repository (its parts are separated by '/')`);
    const fetched = fetchCommit({ ctx, url: from.url, ref: from.ref, dir: folder('plugin') });
    if (options.expectCommit !== undefined && options.expectCommit !== fetched.commit) {
      throw new BuildError(`${from.url}: ${from.version ?? 'the newest commit'} is ${fetched.commit} now, not ${options.expectCommit}: nothing was added`);
    }
    if (options.expectFolder !== undefined && options.expectFolder !== from.folder) {
      throw new BuildError(`${from.url}: ${source} is in ${from.folder || 'the repository itself'} now, not in ${options.expectFolder || 'the repository itself'}: nothing was added`);
    }
    const files = fetched.checkOut(from.folder);
    const about = describe(files);
    const name = from.name ?? about.name;
    if (typeof name !== 'string') throw new BuildError(`${from.url} does not say what the plugin is called (${PLUGIN_MANIFEST}: name): give the name it registers with --name`);
    // The rules of build.plugins, and one more name in it
    const listed = project.names.find((other) => other.toLowerCase() === name.toLowerCase());
    if (listed !== undefined && listed !== name) throw new BuildError(`The project has a plugin '${listed}' already: two names must differ by more than case`);
    const namesWith = (names) => (names.includes(name) ? names : [...names, name]);
    const names = namesWith(project.names);
    try {
      readPluginList({ build: { plugins: names } });
    } catch (error) {
      throw new BuildError(`'${name}' can't be added: ${error.message}`);
    }
    if (!fs.existsSync(path.join(files, 'CMakeLists.txt')) && !fs.existsSync(path.join(files, 'bin'))) {
      throw new BuildError(`${from.url}: ${from.folder || 'the repository'} is no native plugin: it has neither a CMakeLists.txt nor a bin folder${from.folder ? '' : ' (name the plugin\'s folder with --folder)'}`);
    }
    if (about.abi !== undefined && !(Number.isInteger(about.abi) && about.abi <= engineAbi)) {
      throw new BuildError(`The plugin '${name}' needs N2_PLUGIN_ABI ${about.abi}, and this engine has ${engineAbi}: update the engine, or take an older version`);
    }
    const { settings } = readManifestIn(files, `The plugin '${name}': ${from.folder || '.'}`); // one that no build would take is not added

    const paths = filesOf(files);
    const entry = {
      source: from.url, ...(from.folder ? { folder: from.folder } : {}), version: from.version ?? fetched.commit, commit: fetched.commit,
      files: Object.fromEntries(paths.map((file) => [file, hashFile(path.join(files, ...file.split('/')))])),
    };
    refuseBesideInterrupted(projectDir, name);
    const target = path.join(projectDir, 'plugins', name);
    const old = Object.hasOwn(lock, name) ? lock[name] : undefined;
    let unchanged = false;
    if (old && options.sameSource && old.source !== entry.source) {
      throw new BuildError(`The project has '${name}' from ${old.source}, not from ${entry.source}: remove it first, to take that one`);
    }
    if (old) {
      const sameVersion = old.source === entry.source && old.folder === entry.folder && old.version === entry.version;
      if (sameVersion && (old.commit !== entry.commit || (!old.interrupted && canonical(old.files) !== canonical(entry.files)))) {
        throw new BuildError(`Version ${entry.version} of '${name}' is not what it was when it was added (commit ${old.commit}, now ${entry.commit}). A version should never change: `
          + 'ask its author, and remove the plugin first if you want this one');
      }
      const { changed, added } = differences(target, old);
      if (changed.length && fs.existsSync(target)) throw new BuildError(`plugins/${name} was changed since it was added (${some(changed)}): undo that, or remove the plugin first`);
      const inTheWay = added.filter((file) => file in entry.files);
      if (inTheWay.length) throw new BuildError(`plugins/${name} has files of its own that this version brings too (${some(inTheWay)}): move them away first`);
      unchanged = sameVersion && !old.interrupted && !changed.length && (listed !== undefined || options.keepProjectFile === true);
    } else if (fs.existsSync(target)) {
      throw new BuildError(`The project has a plugins/${name} folder that n2build did not add: move it away first`);
    }
    if (!listed && !options.keepProjectFile) editedProject(project, names); // whether it can be edited, before anything is written

    const result = { name, version: entry.version, commit: entry.commit, source: entry.source, ...(entry.folder ? { folder: entry.folder } : {}), settings, unchanged,
      ...(old && old.version !== entry.version ? { updatedFrom: old.version } : {}),
      ...(old && (old.source !== entry.source || old.folder !== entry.folder) ? { replaces: { source: old.source, ...(old.folder ? { folder: old.folder } : {}), version: old.version } } : {}),
      ...(typeof about.licence === 'string' ? { licence: about.licence } : {}) };
    const inside = path.join(fs.realpathSync.native(projectDir), 'plugins', name);
    const checkInside = () => {
      if (fs.realpathSync.native(target).toLowerCase() !== inside.toLowerCase()) throw new BuildError(`${target} leads outside the project (a symbolic link or junction)`);
    };
    if (fs.existsSync(target)) checkInside();
    if (options.dryRun) return result;

    // Fetching can take minutes, and another n2build may have changed the project's plugins meanwhile
    const now = readRecord(projectDir);
    if (canonical(now[name] ?? null) !== canonical(lock[name] ?? null)) throw new BuildError(`plugins/${name} was changed while this version was fetched: nothing was added`);
    if (!unchanged) {
      beginChange(projectDir, name, old ?? null, entry);
      fs.mkdirSync(target, { recursive: true });
      checkInside();
      for (const file of Object.keys(old?.files ?? {})) if (!(file in entry.files)) removeFile(projectDir, target, file);
      for (const file of paths) {
        const to = path.join(target, ...file.split('/'));
        fs.mkdirSync(path.dirname(to), { recursive: true });
        if (old?.files[file] === entry.files[file] && fs.existsSync(to)) continue;
        const whole = asidePath(projectDir);
        fs.copyFileSync(path.join(files, ...file.split('/')), whole);
        takeAway(projectDir, to);
        fs.renameSync(whole, to);
      }
    }
    writeLock(projectDir, { ...now, [name]: entry });
    // An editor may have saved a project setting since the start: that file is edited, not the one read then
    if (!options.keepProjectFile) {
      const current = openProject(projectDir);
      if (!current.names.includes(name)) writeWhole(projectDir, current.file, editedProject(current, namesWith(current.names)));
    }
    fs.rmSync(journalFile(projectDir), { force: true });
    return result;
  });
}

/**
 * Deletes a file that an editor's host or a game may have loaded. Never written over instead: on Linux that changes the code
 * under the running process. Windows deletes no loaded library but lets it be moved: it goes into the project's .n2 folder,
 * and the next plugins add or remove that can deletes it.
 */
function takeAway(projectDir, file) {
  try {
    fs.rmSync(file, { force: true });
  } catch (error) {
    if (!['EPERM', 'EACCES', 'EBUSY'].includes(error.code)) throw error;
    fs.renameSync(file, asidePath(projectDir));
  }
}

function emptyAside(projectDir) {
  const aside = path.join(projectDir, '.n2', 'plugins-in-use');
  if (!fs.existsSync(aside)) return;
  for (const file of fs.readdirSync(aside)) {
    try {
      fs.rmSync(path.join(aside, file), { force: true });
    } catch { /* still loaded */ }
  }
}

/** The whole folder of a plugin */
function takeAwayFolder(projectDir, folder) {
  for (const entry of fs.existsSync(folder) ? fs.readdirSync(folder, { withFileTypes: true }) : []) {
    const full = path.join(folder, entry.name);
    if (entry.isDirectory()) takeAwayFolder(projectDir, full);
    else takeAway(projectDir, full);
  }
  fs.rmSync(folder, { recursive: true, force: true });
}

/** Deletes one file of a plugin, and the folders that leaves empty. After a cut-off it may be gone, or another version's folder */
function removeFile(projectDir, folder, file) {
  const isFolder = (full) => fs.statSync(full, { throwIfNoEntry: false })?.isDirectory() === true;
  const target = path.join(folder, ...file.split('/'));
  if (isFolder(target)) return;
  if (isFolder(path.dirname(target))) takeAway(projectDir, target);
  for (let parent = path.posix.dirname(file); parent !== '.'; parent = path.posix.dirname(parent)) {
    const full = path.join(folder, ...parent.split('/'));
    if (!isFolder(full)) continue;
    if (fs.readdirSync(full).length > 0) break;
    fs.rmdirSync(full);
  }
}

/** Only what n2build added, and only as it came: anything else in the folder may be someone's work, so it needs force */
export function removePlugin({ projectDir, name, force = false, keepProjectFile = false }) {
  const project = openProject(projectDir);
  const lock = readRecord(projectDir);
  if (!Object.hasOwn(lock, name)) {
    throw new BuildError(`n2build did not add a plugin '${name}' to this project${project.names.includes(name) ? `: delete plugins/${name} and its name in build.plugins yourself` : ''}`);
  }
  const folder = path.join(projectDir, 'plugins', name);
  const { changed, added } = differences(folder, lock[name]);
  const kept = [...changed.filter((file) => fs.existsSync(path.join(folder, ...file.split('/')))), ...added];
  if (kept.length && !force) {
    throw new BuildError(`plugins/${name} has files that were changed or did not come with the plugin (${some(kept)}): move them away, or pass --force to delete them too`);
  }
  const { [name]: gone, ...rest } = lock;
  const text = () => {
    const now = openProject(projectDir);
    return now.names.includes(name) ? { file: now.file, text: editedProject(now, now.names.filter((other) => other !== name)) } : null;
  };
  if (!keepProjectFile) text(); // whether it can be edited, before anything is deleted
  beginChange(projectDir, name, gone, null);
  if (!keepProjectFile) {
    const edited = text();
    if (edited) writeWhole(projectDir, edited.file, edited.text);
  }
  takeAwayFolder(projectDir, folder);
  writeLock(projectDir, rest);
  fs.rmSync(journalFile(projectDir), { force: true });
  return { name, version: gone.version };
}

/** state: as-added, changed, missing, interrupted (a change of it was cut off), or by-hand (n2build did not add it) */
export function listPlugins({ projectDir }) {
  const { names } = openProject(projectDir);
  const lock = readRecord(projectDir);
  return [...new Set([...names, ...Object.keys(lock)])].map((name) => {
    const folder = path.join(projectDir, 'plugins', name);
    const entry = Object.hasOwn(lock, name) ? lock[name] : undefined;
    const listed = names.includes(name);
    if (entry?.interrupted) return { name, listed, state: 'interrupted', version: entry.version, source: entry.source };
    if (!fs.existsSync(folder)) return { name, listed, state: 'missing', ...(entry ? { version: entry.version, source: entry.source } : {}) };
    if (!entry) return { name, listed, state: 'by-hand' };
    return { name, listed, state: differences(folder, entry).changed.length ? 'changed' : 'as-added', version: entry.version, source: entry.source, commit: entry.commit };
  });
}
