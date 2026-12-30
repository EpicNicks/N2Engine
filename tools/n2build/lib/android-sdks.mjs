// What a native plugin brings of Android's own (plugins/<name>/n2plugin.json: android; docs/android.html#plugins-sdk): SDKs
// from Maven repositories, .aar and .jar files, Java and a manifest. n2build writes one JSON file into the Gradle tree, which
// the template reads (players/android: settings.gradle, n2libraries.gradle, plugin/build.gradle): no plugin's text becomes
// Gradle code.
//
//   readAndroidPart       the manifest's android part, checked
//   planAndroidSdks       the modules, libraries, dependencies and placeholders of a build's plugins; null when there are none
//   writeAndroidSdks      n2plugins.json and the modules' folders into the tree, nothing of an earlier build left
//   checkLibraryFiles     the plugins' own files against the lock, before Gradle starts
//   libraryChanges        what differs between the lock and the libraries Gradle resolved, a sentence for each
//   writeLibraryLock      plugins/n2plugins.android.lock.json (--accept-dependencies)
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';

import { isAppId } from './android.mjs';
import { BuildError } from './report.mjs';

export const ANDROID_LIBRARY_LOCK = 'n2plugins.android.lock.json';
const FORMAT = 1;
const TREE_FILE = 'n2plugins.json';
const REPORT_FILE = 'n2libraries.json';
const KEYS = ['dependencies', 'libraries', 'javaDirs', 'manifest', 'namespace'];
const MAX_ENTRIES = 64;
// An exact version: Gradle reads '+', '[1,2)' and latest.* as "whichever there is", and a -SNAPSHOT changes in place
const COORDINATE = /^[A-Za-z0-9_][A-Za-z0-9_.-]*:[A-Za-z0-9_][A-Za-z0-9_.-]*:([A-Za-z0-9][A-Za-z0-9_.-]*)$/;

const isObject = (value) => value !== null && typeof value === 'object' && !Array.isArray(value);
/** A path in a plugin's folder as a manifest writes it */
export const isPluginPath = (value) => typeof value === 'string' && value !== '' && !/[\\:\0]/.test(value) && value.split('/').every((part) => part !== '' && part !== '.' && part !== '..');

/** The android part of a manifest, or null without one. fail(why) throws */
export function readAndroidPart(value, fail) {
  if (value === undefined) return null;
  if (!isObject(value)) fail('android must be an object');
  const unknown = Object.keys(value).find((key) => !KEYS.includes(key));
  if (unknown !== undefined) fail(`android.${unknown}: not one of ${KEYS.join(', ')}`);
  const { dependencies = [], libraries = [], javaDirs = [], manifest = null, namespace = null } = value;
  for (const [key, list] of Object.entries({ dependencies, libraries, javaDirs })) {
    if (!Array.isArray(list) || list.length > MAX_ENTRIES || !list.every((entry) => typeof entry === 'string')) fail(`android.${key} must be a list of at most ${MAX_ENTRIES} texts`);
  }
  for (const text of dependencies) {
    const version = COORDINATE.exec(text)?.[1];
    if (version === undefined || /^latest\./i.test(version) || /-SNAPSHOT$/i.test(version)) {
      fail(`android.dependencies: ${JSON.stringify(text)} is no exact library, such as "com.example:ads:1.2.3" (no range, '+', latest or -SNAPSHOT)`);
    }
  }
  for (const file of libraries) if (!isPluginPath(file) || !/\.(aar|jar)$/.test(file)) fail(`android.libraries: ${JSON.stringify(file)} is no .aar or .jar file in the plugin's folder, with '/' between its parts`);
  for (const dir of javaDirs) if (!isPluginPath(dir)) fail(`android.javaDirs: ${JSON.stringify(dir)} is no folder in the plugin's folder, with '/' between its parts`);
  if (manifest !== null && !isPluginPath(manifest)) fail('android.manifest must be the path of a file in the plugin\'s folder, with \'/\' between its parts');
  if (namespace !== null && !isAppId(namespace)) fail('android.namespace must be a Java package such as com.example.ads');
  return { dependencies, libraries, javaDirs, manifest, namespace };
}

/** A path of the manifest as a real one, which must be in the plugin's folder and of the kind asked for */
export function insidePlugin({ projectDir, name, relative, key, folder = false }) {
  const root = path.join(projectDir, 'plugins', name);
  const full = path.join(root, ...relative.split('/'));
  const stat = fs.statSync(full, { throwIfNoEntry: false });
  if (!(folder ? stat?.isDirectory() : stat?.isFile())) {
    throw new BuildError(`The plugin '${name}' needs plugins/${name}/${relative}, which is not there (n2plugin.json: ${key}). If it is part of an SDK, the plugin's README says where to get it`);
  }
  const real = fs.realpathSync.native(full);
  if (!real.startsWith(fs.realpathSync.native(root) + path.sep)) {
    throw new BuildError(`plugins/${name}/${relative} (n2plugin.json: ${key}) leads outside plugins/${name}/, to ${real} (a symbolic link or junction)`);
  }
  return full;
}

/** Every file of a Java folder is in the plugin, and is one that the module compiles */
function checkJavaDir({ projectDir, name, relative }) {
  for (const entry of fs.readdirSync(path.join(projectDir, 'plugins', name, ...relative.split('/')), { withFileTypes: true })) {
    const inner = `${relative}/${entry.name}`;
    const full = insidePlugin({ projectDir, name, relative: inner, key: 'android.javaDirs', folder: fs.statSync(path.join(projectDir, 'plugins', name, ...inner.split('/')), { throwIfNoEntry: false })?.isDirectory() ?? false });
    if (fs.statSync(full).isDirectory()) checkJavaDir({ projectDir, name, relative: inner });
    else if (/\.kts?$/i.test(entry.name)) throw new BuildError(`plugins/${name}/${inner}: Kotlin is not compiled for a plugin. Write it in Java, or build it into an .aar`);
  }
}

const hash = (file) => crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');

/**
 * @param plugins {{name, android, settings}[]} those with an android part, and the settings they declare
 * @param values {object} the plugins' settings on this target: {plugin: {key: text}}
 * @returns the JSON file's modules, libraries, dependencies and placeholders, and `files`: the plugins' own libraries with
 *   their checksums; null when no plugin brings anything
 */
export function planAndroidSdks({ projectDir, plugins, values = {} }) {
  const plan = { modules: [], libraries: [], dependencies: [], placeholders: {}, files: {} };
  const namespaces = new Map();
  const unclear = new Set();
  for (const { name, android, settings: declared = {} } of plugins) {
    const { dependencies, libraries, javaDirs, manifest } = android;
    if (dependencies.length + libraries.length + javaDirs.length === 0 && manifest === null) continue;
    const settings = values[name] ?? {};
    const taken = Object.keys(settings).find((key) => /^(applicationId|packageName|n2.*)$/.test(key));
    if (taken !== undefined) throw new BuildError(`The plugin '${name}': an Android manifest has a \${${taken}} of its own, so no setting of a plugin with an android part may be called ${taken}`);
    // For the manifests inside SDKs, which see the app's: only what every plugin that has the key says alike. One that is
    // not set must not get another plugin's
    for (const key of Object.keys(declared)) {
      if (!Object.hasOwn(settings, key) || (Object.hasOwn(plan.placeholders, key) && plan.placeholders[key] !== settings[key])) unclear.add(key);
      else plan.placeholders[key] = settings[key];
    }
    for (const dependency of dependencies) if (!plan.dependencies.includes(dependency)) plan.dependencies.push(dependency);
    const files = libraries.map((relative) => insidePlugin({ projectDir, name, relative, key: 'android.libraries' }));
    plan.libraries.push(...files);
    files.forEach((file, i) => { plan.files[`plugins/${name}/${libraries[i]}`] = hash(file); });
    if (javaDirs.length === 0 && manifest === null) continue;
    const namespace = android.namespace ?? `com.n2engine.plugin.${name.replaceAll('-', '_')}`;
    if (!isAppId(namespace) || namespace.toLowerCase() === 'com.n2engine.player') {
      throw new BuildError(`The plugin '${name}' needs another Android namespace than ${namespace}: name a Java package in n2plugin.json (android.namespace)`);
    }
    const other = namespaces.get(namespace.toLowerCase());
    if (other !== undefined) throw new BuildError(`The plugins '${other}' and '${name}' have the same Android namespace ${namespace}: give one another (n2plugin.json: android.namespace)`);
    namespaces.set(namespace.toLowerCase(), name);
    for (const relative of javaDirs) {
      insidePlugin({ projectDir, name, relative, key: 'android.javaDirs', folder: true });
      checkJavaDir({ projectDir, name, relative });
    }
    const manifestFile = manifest === null ? null : insidePlugin({ projectDir, name, relative: manifest, key: 'android.manifest' });
    // Gradle would take a missing one from the app's, so from another plugin
    for (const [, key] of (manifestFile ? fs.readFileSync(manifestFile, 'utf8') : '').matchAll(/\$\{([^}]*)\}/g)) {
      if (key !== 'applicationId' && !Object.hasOwn(settings, key)) {
        throw new BuildError(`plugins/${name}/${manifest} uses \${${key}}, which ${Object.hasOwn(declared, key) ? `the project does not set (build.pluginSettings.${name}.${key})` : 'is no setting of the plugin (n2plugin.json: settings)'}`);
      }
    }
    plan.modules.push({
      name: `n2plugin-${name}`, namespace, placeholders: settings,
      javaDirs: javaDirs.map((relative) => path.join(projectDir, 'plugins', name, ...relative.split('/'))),
      manifest: manifestFile,
      dependencies, libraries: files,
    });
  }
  for (const key of unclear) delete plan.placeholders[key];
  return plan.modules.length + plan.libraries.length + plan.dependencies.length === 0 ? null : plan;
}

/** The lock's {libraries: {"group:name:version": {file: sha256}}, files: {"plugins/...": sha256}}, or null without one */
export function readLibraryLock(projectDir) {
  const file = path.join(projectDir, 'plugins', ANDROID_LIBRARY_LOCK);
  if (!fs.existsSync(file)) return null;
  let lock;
  try {
    lock = JSON.parse(fs.readFileSync(file, 'utf8'));
  } catch (error) {
    throw new BuildError(`${file} is not valid JSON (${error.message})`);
  }
  if (lock?.format !== FORMAT || !isObject(lock.libraries) || !Object.values(lock.libraries).every(isObject) || !isObject(lock.files)) {
    throw new BuildError(`${file} is of a format this n2build does not know`);
  }
  return { libraries: lock.libraries, files: lock.files };
}

export function writeAndroidSdks({ gradleDir, template, sdks, lock, accept }) {
  const modules = path.join(gradleDir, 'plugins');
  for (const stale of [modules, path.join(gradleDir, TREE_FILE), path.join(gradleDir, REPORT_FILE)]) fs.rmSync(stale, { recursive: true, force: true });
  if (sdks === null) return;
  for (const module of sdks.modules) {
    const folder = path.join(modules, module.name);
    fs.mkdirSync(folder, { recursive: true });
    fs.copyFileSync(path.join(template, 'plugin', 'build.gradle'), path.join(folder, 'build.gradle'));
    if (module.manifest === null) fs.writeFileSync(path.join(folder, 'AndroidManifest.xml'), '<manifest xmlns:android="http://schemas.android.com/apk/res/android" />\n');
  }
  const slashes = (file) => path.resolve(file).replaceAll('\\', '/');
  const { files, ...rest } = sdks;
  fs.writeFileSync(path.join(gradleDir, TREE_FILE), `${JSON.stringify({
    ...rest, libraries: sdks.libraries.map(slashes),
    modules: sdks.modules.map((module) => ({ ...module, libraries: module.libraries.map(slashes), javaDirs: module.javaDirs.map(slashes), manifest: module.manifest && slashes(module.manifest) })),
    accept, lock: lock?.libraries ?? null,
  }, null, 2)}\n`);
}

/** The libraries Gradle resolved in this build; null when it did not come that far */
export function readLibraryReport(gradleDir) {
  const file = path.join(gradleDir, REPORT_FILE);
  return fs.existsSync(file) ? JSON.parse(fs.readFileSync(file, 'utf8')) : null;
}

const split = (library) => [library.slice(0, library.lastIndexOf(':')), library.slice(library.lastIndexOf(':') + 1)];
const same = (a, b) => JSON.stringify(Object.entries(a).sort()) === JSON.stringify(Object.entries(b).sort());

/** What `now` ({library: {file: sha256}}) has that the lock doesn't say, or the other way round */
export function libraryChanges(locked, now) {
  const changes = [];
  const gone = Object.keys(locked).filter((library) => !Object.hasOwn(now, library));
  for (const library of Object.keys(now).sort()) {
    if (Object.hasOwn(locked, library)) {
      if (!same(locked[library], now[library])) changes.push(`${library} has another checksum than the lock's`);
      continue;
    }
    const [name, version] = split(library);
    const before = gone.findIndex((other) => split(other)[0] === name);
    changes.push(before < 0 ? `${library} is new` : `${name} is now ${version}, not ${split(gone.splice(before, 1)[0])[1]}`);
  }
  return [...changes, ...gone.sort().map((library) => `${library} is no longer used`)];
}

/** The same for the plugins' own files: {"plugins/ads/ads.aar": sha256} */
export function fileChanges(locked, now) {
  return [...new Set([...Object.keys(locked), ...Object.keys(now)])].sort().filter((file) => locked[file] !== now[file])
    .map((file) => `${file} ${!Object.hasOwn(locked, file) ? 'is new' : !Object.hasOwn(now, file) ? 'is no longer used' : 'has another checksum than the lock\'s'}`);
}

export function libraryLockError(changes, locked) {
  return new BuildError(`${locked ? `The libraries of the game's plugins are not those of plugins/${ANDROID_LIBRARY_LOCK}` : `The game's plugins bring libraries, and there is no plugins/${ANDROID_LIBRARY_LOCK} yet`}:\n`
    + `${changes.map((text) => `  ${text}`).join('\n')}\nIf that is right, build once with --accept-dependencies, and commit the file with the game`);
}

export function writeLibraryLock(projectDir, { libraries, files }) {
  const sorted = (object) => Object.fromEntries(Object.entries(object).sort(([a], [b]) => (a < b ? -1 : 1)));
  fs.writeFileSync(path.join(projectDir, 'plugins', ANDROID_LIBRARY_LOCK), `${JSON.stringify({ format: FORMAT, libraries: sorted(libraries), files: sorted(files) }, null, 2)}\n`);
}
