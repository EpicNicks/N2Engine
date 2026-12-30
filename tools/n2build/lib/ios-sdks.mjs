// What a native plugin brings of iOS's own (plugins/<name>/n2plugin.json: ios; docs/apple.html#plugins-sdk): keys of the app's
// Info.plist, frameworks and resources. n2build writes one JSON file into the build tree, which players/ios/CMakeLists.txt
// reads: no plugin's text becomes CMake code.
//
//   readIosPart        the manifest's ios part, checked
//   planIosSdks        the merged Info.plist keys, frameworks and resources of a build's plugins
//   writeIosSdks       n2ios-sdks.json into the tree; returns its configure options
//   frameworkFolders   where the developer keeps SDKs on this machine
//   checkRemoteSdks    a build in GitHub Actions has only what git tracks
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';

import { insidePlugin, isPluginPath } from './android-sdks.mjs';
import { findAppBundle } from './apple.mjs';
import { readUserSettings, userSettingsFile } from './descriptors.mjs';
import { parsePlist, plistInner, PlistValue } from './plist.mjs';
import { BuildError } from './report.mjs';

const TREE_FILE = 'n2ios-sdks.json';
const KEYS = ['infoPlist', 'frameworks', 'systemFrameworks', 'resources'];
const MAX_ENTRIES = 64;
// Beside the player's own keys (players/ios/Info.plist.in): what Xcode writes, and what would change how the app starts
const TAKEN_KEYS = ['UIApplicationSceneManifest', 'UIMainStoryboardFile', 'NSMainNibFile', 'NSPrincipalClass', 'NSExtension', 'CFBundleIcons', 'CFBundleIconFiles',
  'CFBundleIconName', 'MinimumOSVersion', 'UIDeviceFamily', 'UIRequiredDeviceCapabilities', 'CFBundleSupportedPlatforms'];
const TAKEN_RESOURCES = ['game.n2pack', 'info.plist', 'assets.car', 'pkginfo', 'n2game', 'frameworks', '_codesignature'];

const isObject = (value) => value !== null && typeof value === 'object' && !Array.isArray(value) && !(value instanceof PlistValue);

/** The ios part of a manifest, or null without one. fail(why) throws */
export function readIosPart(value, fail) {
  if (value === undefined) return null;
  if (!isObject(value)) fail('ios must be an object');
  const unknown = Object.keys(value).find((key) => !KEYS.includes(key));
  if (unknown !== undefined) fail(`ios.${unknown}: not one of ${KEYS.join(', ')}`);
  const { infoPlist = null, frameworks = [], systemFrameworks = [], resources = [] } = value;
  for (const [key, list] of Object.entries({ frameworks, systemFrameworks, resources })) {
    if (!Array.isArray(list) || list.length > MAX_ENTRIES) fail(`ios.${key} must be a list of at most ${MAX_ENTRIES} entries`);
  }
  if (infoPlist !== null && !isPluginPath(infoPlist)) fail('ios.infoPlist must be the path of a file in the plugin\'s folder, with \'/\' between its parts');
  for (const entry of frameworks) {
    if (!isObject(entry) || !isPluginPath(entry.path) || !/^[A-Za-z0-9_][A-Za-z0-9_.+-]*\.(xcframework|framework)$/.test(entry.path.split('/').at(-1))) {
      fail('ios.frameworks: each is {"path", "from"}, and path names an .xcframework or .framework in the plugin\'s folder, with \'/\' between its parts');
    }
    const more = Object.keys(entry).find((key) => key !== 'path' && key !== 'from');
    if (more !== undefined) fail(`ios.frameworks: ${entry.path}: ${more} is neither path nor from`);
    if (typeof entry.from !== 'string' || entry.from.trim() === '' || /\p{Cc}/u.test(entry.from)) fail(`ios.frameworks: ${entry.path}: "from" must say in one line where to get it`);
  }
  for (const name of systemFrameworks) if (typeof name !== 'string' || !/^[A-Za-z][A-Za-z0-9]{0,63}$/.test(name)) fail(`ios.systemFrameworks: ${JSON.stringify(name)} is no name of Apple's, such as "StoreKit"`);
  for (const file of resources) {
    if (!isPluginPath(file)) fail(`ios.resources: ${JSON.stringify(file)} is no path in the plugin's folder, with '/' between its parts`);
    if (/\.(c|cc|cpp|m|mm|s|swift|metal|xcassets|framework|xcframework)$/i.test(file)) fail(`ios.resources: ${file} is nothing an app holds as it is`);
  }
  return { infoPlist, frameworks, systemFrameworks, resources };
}

/** The folders this machine's user keeps SDKs in: "frameworkFolders" of their n2build.json, then N2BUILD_FRAMEWORK_DIRS */
export function frameworkFolders(env, platform) {
  const settings = readUserSettings(userSettingsFile(env, platform));
  return [...(settings.frameworkFolders ?? []), ...(env.N2BUILD_FRAMEWORK_DIRS ?? '').split(path.delimiter).filter(Boolean)].map((folder) => path.resolve(folder));
}

/** Nothing in a folder is a link: it could lead out of the plugin, and what the app holds is what the folder shows */
function checkNoLinks(folder, where) {
  for (const entry of fs.readdirSync(folder, { withFileTypes: true, recursive: true })) {
    if (entry.isSymbolicLink()) throw new BuildError(`${where} has a symbolic link in it (${path.join(entry.parentPath, entry.name)}), which n2build does not follow`);
  }
}

function findFramework({ projectDir, name, entry, folders }) {
  const own = path.join(projectDir, 'plugins', name, ...entry.path.split('/'));
  if (fs.existsSync(own)) return insidePlugin({ projectDir, name, relative: entry.path, key: 'ios.frameworks', folder: true });
  const file = path.basename(entry.path);
  const found = folders.map((folder) => path.join(folder, file)).find((full) => fs.statSync(full, { throwIfNoEntry: false })?.isDirectory());
  if (found) return found;
  throw new BuildError(`The plugin '${name}' needs ${file}, which is neither at plugins/${name}/${entry.path} nor in a folder for SDKs `
    + `(${folders.length ? folders.join(', ') : 'none is named: "frameworkFolders" in your n2build.json, or N2BUILD_FRAMEWORK_DIRS'}). Get it from: ${entry.from}`);
}

/** The .framework of an .xcframework that is for this SDK (iphonesimulator, iphoneos) and architecture */
export function chooseSlice(xcframework, { simulator, architecture }) {
  const file = path.join(xcframework, 'Info.plist');
  if (!fs.existsSync(file)) throw new BuildError(`${xcframework} is no .xcframework: it has no Info.plist`);
  const libraries = parsePlist(fs.readFileSync(file, 'utf8'), file).AvailableLibraries;
  const wanted = `${simulator ? 'the simulator' : 'a device'} (${architecture})`;
  const slice = (Array.isArray(libraries) ? libraries : []).find((entry) => entry?.SupportedPlatform === 'ios'
    && (entry.SupportedPlatformVariant === 'simulator') === simulator && !['maccatalyst'].includes(entry.SupportedPlatformVariant)
    && Array.isArray(entry.SupportedArchitectures) && entry.SupportedArchitectures.includes(architecture));
  if (!slice) throw new BuildError(`${xcframework} has nothing for ${wanted}`);
  const { LibraryIdentifier: folder, LibraryPath: library } = slice;
  if (!isPluginPath(folder) || !isPluginPath(library) || !library.endsWith('.framework')) {
    throw new BuildError(`${xcframework} holds ${library} for ${wanted}, and n2build takes frameworks only: link a library in the plugin's own CMakeLists.txt`);
  }
  const full = path.join(xcframework, folder, library);
  if (!fs.statSync(full, { throwIfNoEntry: false })?.isDirectory()) throw new BuildError(`${xcframework} has no ${folder}/${library}, which its Info.plist names`);
  return full;
}

/** Whether a framework's binary is a dynamic library: Mach-O's file type, of the first architecture in a file for several */
export function isDynamicFramework(framework) {
  const file = path.join(framework, path.basename(framework, '.framework'));
  if (!fs.statSync(file, { throwIfNoEntry: false })?.isFile()) throw new BuildError(`${framework} has no ${path.basename(file)}, a framework's library`);
  const fd = fs.openSync(file, 'r');
  try {
    const header = Buffer.alloc(20);
    let at = 0;
    if (fs.readSync(fd, header, 0, 20, 0) === 20 && header.readUInt32BE(0) === 0xcafebabe) {
      at = header.readUInt32BE(16);
      if (fs.readSync(fd, header, 0, 20, at) !== 20) return false;
    }
    // MH_MAGIC_64, and MH_DYLIB; an archive ("!<arch>") or one object file is static
    return header.readUInt32LE(0) === 0xfeedfacf && header.readUInt32LE(12) === 6;
  } finally {
    fs.closeSync(fd);
  }
}

const sameValue = (a, b) => JSON.stringify(a) === JSON.stringify(b) && (a instanceof PlistValue) === (b instanceof PlistValue);

/** Adds a plugin's keys to `into`; owners: key path -> the plugin that set it */
function mergeKeys(into, from, plugin, owners, prefix = '') {
  for (const [key, value] of Object.entries(from)) {
    const at = prefix + key;
    if (!Object.hasOwn(into, key)) {
      // A copy: another plugin's entries are added to it
      into[key] = Array.isArray(value) ? [...value] : isObject(value) ? {} : value;
      owners.set(at, plugin);
      if (isObject(value)) mergeKeys(into[key], value, plugin, owners, `${at}.`);
    } else if (Array.isArray(into[key]) && Array.isArray(value)) {
      for (const entry of value) if (!into[key].some((other) => sameValue(other, entry))) into[key].push(entry);
    } else if (isObject(into[key]) && isObject(value)) {
      mergeKeys(into[key], value, plugin, owners, `${at}.`);
    } else if (!sameValue(into[key], value)) {
      throw new BuildError(`The plugins '${owners.get(at)}' and '${plugin}' set the Info.plist key ${at} to different values`);
    }
  }
}

/** Every text with the plugin's settings put in */
function filled(value, fill) {
  if (typeof value === 'string') return fill(value);
  if (Array.isArray(value)) return value.map((entry) => filled(entry, fill));
  return isObject(value) ? Object.fromEntries(Object.entries(value).map(([key, entry]) => [fill(key), filled(entry, fill)])) : value;
}

const hash = (file) => crypto.createHash('sha256').update(fs.readFileSync(file)).digest('hex');

/**
 * @param plugins {{name, ios, settings}[]} those with an ios part, and the settings they declare
 * @param values {object} the plugins' settings on this target: {plugin: {key: text}}
 * @param ownPlist {string} players/ios/Info.plist.in
 * @returns {{plist, frameworks: {path, dynamic, stamp, plugins}[], systemFrameworks, resources}}
 */
export function planIosSdks({ projectDir, plugins, values = {}, folders = [], simulator = true, architecture = 'arm64', ownPlist }) {
  const keys = {};
  const owners = new Map();
  const frameworks = new Map();
  const systemFrameworks = new Set();
  const resources = new Map();
  const taken = new Set(TAKEN_KEYS);
  if (plugins.some(({ ios }) => ios.infoPlist !== null)) {
    for (const key of Object.keys(parsePlist(fs.readFileSync(ownPlist, 'utf8').replace(/@[A-Z0-9_]+@/g, ''), ownPlist))) taken.add(key);
  }
  const addResource = (name, full, where) => {
    const file = path.basename(full);
    const other = resources.get(file.toLowerCase());
    if (TAKEN_RESOURCES.includes(file.toLowerCase())) throw new BuildError(`${where}: ${file} is the name of a file of the app's own`);
    if (other !== undefined) throw new BuildError(`The plugins '${other.name}' and '${name}' both bring a resource ${file}: an app has one folder for all`);
    resources.set(file.toLowerCase(), { name, full });
  };

  for (const { name, ios, settings: declared = {} } of plugins) {
    const settings = values[name] ?? {};
    if (ios.infoPlist !== null) {
      const where = `plugins/${name}/${ios.infoPlist}`;
      const own = parsePlist(fs.readFileSync(insidePlugin({ projectDir, name, relative: ios.infoPlist, key: 'ios.infoPlist' }), 'utf8'), where);
      if (!isObject(own)) throw new BuildError(`${where}: its top level is no dictionary`);
      const refused = Object.keys(own).find((key) => taken.has(key.split('~')[0]) || taken.has(key));
      if (refused !== undefined) throw new BuildError(`${where}: ${refused} is the app's own, no plugin sets it`);
      mergeKeys(keys, filled(own, (text) => {
        const result = text.replace(/\$\{([^}]*)\}/g, (_, key) => {
          if (!Object.hasOwn(settings, key)) {
            throw new BuildError(`${where} uses \${${key}}, which ${Object.hasOwn(declared, key) ? `the project does not set (build.pluginSettings.${name}.${key})` : 'is no setting of the plugin (n2plugin.json: settings)'}`);
          }
          return settings[key];
        });
        if (/\$[({]/.test(result)) throw new BuildError(`${where}: ${JSON.stringify(result)} has a $( or \${ left, which Xcode would replace`);
        return result;
      }), name, owners);
    }
    for (const entry of ios.frameworks) {
      const found = findFramework({ projectDir, name, entry, folders });
      const full = found.endsWith('.xcframework') ? chooseSlice(found, { simulator, architecture }) : found;
      if (!fs.realpathSync.native(full).startsWith(fs.realpathSync.native(found))) throw new BuildError(`${full} leads outside ${found} (a symbolic link)`);
      const file = path.basename(full);
      if (file.toLowerCase() === 'openalsoft.framework') throw new BuildError(`The plugin '${name}' brings a framework called ${file}, which is the engine's own in the app`);
      const dynamic = isDynamicFramework(full);
      const stamp = hash(path.join(full, path.basename(file, '.framework')));
      const other = frameworks.get(file.toLowerCase());
      if (other !== undefined && other.stamp !== stamp) throw new BuildError(`The plugins '${other.plugins[0]}' and '${name}' bring different frameworks called ${file} (${other.path}, ${full}): an app can hold one`);
      if (other !== undefined) {
        if (!other.plugins.includes(name)) other.plugins.push(name);
        continue;
      }
      frameworks.set(file.toLowerCase(), { path: full, dynamic, stamp, plugins: [name] });
      // A static one is not in the app itself, so what it needs beside its code has to be
      if (!dynamic) for (const inner of fs.readdirSync(full).sort()) if (inner.endsWith('.bundle')) addResource(name, path.join(full, inner), full);
    }
    for (const framework of ios.systemFrameworks) systemFrameworks.add(framework);
    for (const relative of ios.resources) {
      const folder = relative.endsWith('.bundle');
      addResource(name, insidePlugin({ projectDir, name, relative, key: 'ios.resources', folder }), `plugins/${name}/n2plugin.json: ios.resources`);
      if (folder) checkNoLinks(path.join(projectDir, 'plugins', name, ...relative.split('/')), `plugins/${name}/${relative}`);
    }
  }
  return { plist: plistInner(keys), frameworks: [...frameworks.values()], systemFrameworks: [...systemFrameworks], resources: [...resources.values()].map(({ full }) => full) };
}

/**
 * The plan as a file for CMake, which is written for every build: an earlier one's must not stay. When it says something else
 * than before, the app of the build before is deleted, since Xcode leaves in it what is no longer one of its resources
 */
export function writeIosSdks({ treeDir, config, sdks }) {
  const slashes = (file) => path.resolve(file).replaceAll('\\', '/');
  const text = `${JSON.stringify({ ...sdks, frameworks: sdks.frameworks.map((entry) => ({ ...entry, path: slashes(entry.path) })), resources: sdks.resources.map(slashes) }, null, 2)}\n`;
  const file = path.join(treeDir, TREE_FILE);
  if (fs.existsSync(file) && fs.readFileSync(file, 'utf8') === text) return;
  const app = findAppBundle(treeDir, config);
  if (app) fs.rmSync(app, { recursive: true, force: true });
  fs.mkdirSync(treeDir, { recursive: true });
  fs.writeFileSync(file, text);
}

/** The configure options: the file, and a hash of the plan, so another one configures again */
export function iosSdkArgs({ treeDir, sdks }) {
  return [`-DN2ENGINE_IOS_SDKS=${path.join(treeDir, TREE_FILE)}`, `-DN2ENGINE_IOS_SDKS_ID=${crypto.createHash('sha256').update(JSON.stringify(sdks)).digest('hex').slice(0, 16)}`];
}

/** For a build in GitHub Actions, before it is sent: isTracked(file) asks git; workflow is the game's workflow file as text */
export function checkRemoteSdks({ projectDir, plugins, isTracked, workflow }) {
  if (/N2BUILD_FRAMEWORK_DIRS/.test(workflow ?? '')) return;
  for (const { name, ios } of plugins) {
    for (const entry of ios.frameworks) {
      if (isTracked(path.join(projectDir, 'plugins', name, ...entry.path.split('/')))) continue;
      throw new BuildError(`The plugin '${name}' needs plugins/${name}/${entry.path}, which git does not track, so GitHub's Mac would not have it. `
        + `Commit it, or let the game's workflow fetch it and set N2BUILD_FRAMEWORK_DIRS. It comes from: ${entry.from}`);
    }
  }
}
