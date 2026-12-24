// Native plugins (docs/scripting-lua.html#native-plugins-packaging): the plugins a project's "build.plugins" lists, and
// how each target takes them (pluginMode):
//   libraries   a desktop package: built or taken from the project here, and put beside the player
//   linked      the web, iOS, and a private target with package.plugins.linked: compiled into the player by its own CMake
//               build (cmake/N2EnginePlugins.cmake), so only their sources are checked here
//   android     built per ABI by Gradle's CMake step, or prebuilt libraries Gradle packages
//
//   readPluginList      the list, by the engine's rules (engine/src/plugins/ProjectPlugins.cpp ReadProjectPluginList)
//   pluginPlatform      the system and architecture a target's libraries are for (target.json package.plugins)
//   planPlugins         per plugin: its own CMake build, or the prebuilt library in plugins/<name>/bin/<system>-<arch>/
//   buildPlugins        runs those builds and checks every library
//   installPlugin       puts a built library into the project's plugins/<name>/bin/<system>-<arch>/ (n2build plugins)
//   checkLinkedPlugins  the sources a target that links plugins needs
//   planAndroidPlugins  per plugin and ABI: built by Gradle, or the prebuilt library
//   debugRuntimeImports what a Windows library takes from the MSVC debug runtime
import fs from 'node:fs';
import path from 'node:path';

import { needsConfigure, recordConfigure, runProcess } from './build.mjs';
import { BuildError } from './report.mjs';

export const MAX_PROJECT_PLUGINS = 64;
// build.web.csharp; the first is the default (cmake/N2CSharpPlugin.cmake)
const CSHARP_WEB_BACKENDS = ['nativeaot', 'mono'];
const PLUGIN_NAME = /^[A-Za-z0-9_-]{1,64}$/;

// Names no plugin may have, compared without case: no file can be called by a Windows device name, and a library called
// as a system, graphics or player library would shadow it beside a packaged game's executable. The engine's list is
// PluginRegistry::ReservedLibraryNames (engine/src/plugins/PluginRegistry.cpp); a test compares it with this one and
// with the one the player's CMake build reads (cmake/N2EnginePlugins.cmake)
const DEVICE_NAME = /^(con|prn|aux|nul|(com|lpt)[0-9])$/;
export const RESERVED_LIBRARY_NAMES = [
  // Windows
  'advapi32', 'bcrypt', 'cfgmgr32', 'comctl32', 'comdlg32', 'crypt32', 'd3d9', 'd3d11', 'd3d12', 'd3dcompiler_47', 'dbgcore',
  'dbghelp', 'dinput8', 'dsound', 'dwmapi', 'dxcompiler', 'dxgi', 'dxil', 'gdi32', 'glu32', 'hid', 'imm32', 'iphlpapi',
  'kernel32', 'kernelbase', 'msvcp140', 'msvcp140_1', 'msvcp140_2', 'msvcrt', 'ntdll', 'ole32', 'oleaut32', 'opengl32',
  'secur32', 'setupapi', 'shell32', 'shlwapi', 'ucrtbase', 'user32', 'userenv', 'uxtheme', 'vcruntime140', 'vcruntime140_1',
  'version', 'vulkan-1', 'winhttp', 'wininet', 'winmm', 'ws2_32', 'xinput1_3', 'xinput1_4', 'xinput9_1_0',
  // Linux and Android
  'c', 'dl', 'egl', 'gcc_s', 'gl', 'libc', 'libdl', 'libm', 'libpthread', 'm', 'pthread', 'rt', 'vulkan', 'x11',
  // What a player is packaged with (OpenAL, PhysX)
  'openal', 'openal32', 'physx_64', 'physxcommon_64', 'physxcooking_64', 'physxdevice64', 'physxfoundation_64', 'physxgpu_64',
  'soft_oal',
];

/** The names in "build": {"plugins": [...]}, in order; none without the key. Throws an Error naming the key */
export function readPluginList(project) {
  const build = project?.build;
  if (build === undefined || build === null) return [];
  if (typeof build !== 'object' || Array.isArray(build)) throw new Error('build: not an object');
  const plugins = build.plugins;
  if (plugins === undefined || plugins === null) return [];
  if (!Array.isArray(plugins)) throw new Error('build.plugins: not an array');
  if (plugins.length > MAX_PROJECT_PLUGINS) throw new Error(`build.plugins: more than ${MAX_PROJECT_PLUGINS} plugins`);
  const seen = new Set();
  for (const name of plugins) {
    if (typeof name !== 'string' || !PLUGIN_NAME.test(name)) {
      throw new Error("build.plugins: an entry is not a plugin name (letters, digits, '-' and '_', at most 64)");
    }
    if (DEVICE_NAME.test(name.toLowerCase())) {
      throw new Error(`build.plugins: '${name}' is a Windows device name, which no file can be called`);
    }
    if (RESERVED_LIBRARY_NAMES.includes(name.toLowerCase())) {
      throw new Error(`build.plugins: '${name}' is the name of a system or engine library, which the plugin's library would shadow beside the game`);
    }
    // Compared without case, as the folders are on Windows
    if (seen.has(name.toLowerCase())) throw new Error(`build.plugins: '${name}' is listed twice`);
    seen.add(name.toLowerCase());
  }
  return [...plugins];
}

const ARCHITECTURES = { x64: 'x86_64', arm64: 'arm64' };

/**
 * What a target's libraries are for: {system, folder} where folder is "<system>-<arch>", the engine's
 * PluginPlatformFolder for the player that target builds. A target.json without arch builds for this machine's. null: the
 * target packages no plugins.
 */
export function pluginPlatform(descriptor, hostArch = process.arch) {
  const settings = descriptor.package.kind === 'desktop' ? descriptor.package.plugins : undefined;
  if (!settings) return null;
  const arch = settings.arch ?? ARCHITECTURES[hostArch];
  if (!arch) return null;
  return { system: settings.system, folder: `${settings.system}-${arch}` };
}

/** How the target takes plugins: 'libraries', 'linked', 'android', or null when it takes none */
export function pluginMode(descriptor) {
  const { kind, plugins } = descriptor.package;
  if (kind === 'web' || kind === 'ios' || plugins?.linked) return 'linked';
  if (kind === 'android') return 'android';
  return plugins ? 'libraries' : null;
}

/** pluginPlatform for a build that has plugins to package: a BuildError when the target packages none */
export function requirePluginPlatform(descriptor, names, hostArch) {
  const platform = pluginPlatform(descriptor, hostArch);
  if (!platform) {
    throw new BuildError(`build.plugins lists ${names.join(', ')}, but n2build packages no native plugins for the ${descriptor.name} target on this machine `
      + '(docs/scripting-lua.html#native-plugins-packaging). Remove the list to build the game without them.');
  }
  return platform;
}

/** The library's file name, as CMake names a MODULE library (the engine's PluginLibraryFileName) */
export function pluginLibraryName(system, name) {
  return system === 'windows' ? `${name}.dll` : `lib${name}.so`;
}

const forward = (file) => file.replaceAll('\\', '/');

/**
 * The CMake configure and build arguments of one plugin's own build. It gets the target's CMAKE_* settings (compiler,
 * configuration, architectures) and toolchain file, N2_PLUGIN_INCLUDE_DIR (the folder holding n2plugin.h), and an output
 * folder of n2build's. On Windows a debug package still takes the release runtime (RelWithDebInfo), linked statically as
 * the player links it, so the library needs no redistributable.
 */
export function pluginCmake({ engineRoot, descriptor, platform, sourceDir, buildDir, outDir, config, options, toolchainFile = null, jobs }) {
  let buildType = options.CMAKE_BUILD_TYPE ?? (config === 'debug' ? 'Debug' : 'Release');
  if (platform.system === 'windows' && buildType.toLowerCase() === 'debug') buildType = 'RelWithDebInfo';
  const settings = Object.fromEntries(Object.entries(options).filter(([key]) => key.startsWith('CMAKE_')));
  settings.CMAKE_BUILD_TYPE = buildType;
  if (toolchainFile) settings.CMAKE_TOOLCHAIN_FILE = forward(toolchainFile);
  settings.N2_PLUGIN_INCLUDE_DIR = forward(path.join(engineRoot, 'plugins', 'include'));
  // A MODULE library goes to the library folder, a SHARED one to the runtime folder on Windows; the per-configuration
  // names keep a multi-configuration generator from adding a subfolder
  for (const kind of ['LIBRARY', 'RUNTIME']) {
    for (const suffix of ['', '_DEBUG', '_RELEASE', '_RELWITHDEBINFO', '_MINSIZEREL']) {
      settings[`CMAKE_${kind}_OUTPUT_DIRECTORY${suffix}`] = forward(outDir);
    }
  }
  if (platform.system === 'windows') {
    settings.CMAKE_POLICY_DEFAULT_CMP0091 = 'NEW';
    settings.CMAKE_MSVC_RUNTIME_LIBRARY = 'MultiThreaded';
  }
  const configureArgs = ['-S', sourceDir, '-B', buildDir, '-G', descriptor.cmake.generator,
    ...Object.entries(settings).sort(([a], [b]) => a.localeCompare(b)).map(([key, value]) => `-D${key}=${value}`)];
  const buildArgs = ['--build', buildDir, '--config', buildType, ...(jobs ? ['-j', String(jobs)] : [])];
  return { configureArgs, buildArgs };
}

/** plugins/<name> of the project; a BuildError when the project has none */
function pluginFolder(projectDir, name) {
  const folder = path.join(projectDir, 'plugins', name);
  if (!fs.existsSync(folder)) throw new BuildError(`build.plugins lists '${name}', but the project has no plugins/${name} folder`);
  return folder;
}

/**
 * The plugins of a target that links them into its player: each needs its sources, and no two the same entry function
 * (n2_plugin_init_<name>, where a '-' in the name is '_'). The player's CMake build compiles them
 */
export function checkLinkedPlugins({ projectDir, descriptor, names, project = {} }) {
  // cmake/N2CSharpPlugin.cmake says the same, but only once the whole player is configured
  const backend = descriptor.name === 'web' ? project?.build?.web?.csharp : undefined;
  if ((backend ?? '') !== '' && !CSHARP_WEB_BACKENDS.includes(backend)) {
    throw new BuildError(`build.web.csharp: ${JSON.stringify(backend)} is no backend for C# plugins on the web `
      + `(${CSHARP_WEB_BACKENDS.map((name) => `"${name}"`).join(' or ')})`);
  }
  const symbols = new Map();
  for (const name of names) {
    if (!fs.existsSync(path.join(pluginFolder(projectDir, name), 'CMakeLists.txt'))) {
      throw new BuildError(`The plugin '${name}' can't be built for the ${descriptor.name} target, which links plugins into the player: `
        + `it needs plugins/${name}/CMakeLists.txt and its sources (a prebuilt library in bin/ is not used)`);
    }
    const symbol = name.replaceAll('-', '_');
    if (symbols.has(symbol)) {
      throw new BuildError(`build.plugins: '${symbols.get(symbol)}' and '${name}' would both have the entry function n2_plugin_init_${symbol}, `
        + `and the ${descriptor.name} target links them into one program: rename one`);
    }
    symbols.set(symbol, name);
  }
}

/** The folder of plugins/<name>/bin/ holding each Android ABI's library (the engine's PluginPlatformFolder in that build) */
export const ANDROID_PLUGIN_FOLDERS = { 'arm64-v8a': 'android-arm64', 'armeabi-v7a': 'android-arm', x86_64: 'android-x86_64', x86: 'android-x86' };
// The ELF machine of each ABI's libraries
const ANDROID_MACHINES = { 'arm64-v8a': 183, 'armeabi-v7a': 40, x86_64: 62, x86: 3 };
// lib<name>.so of one of these is a library the app or the system has (cmake/N2EnginePlugins.cmake refuses them too)
const ANDROID_TAKEN_NAMES = ['n2game', 'openal', 'c', 'm', 'dl', 'log', 'android', 'z'];

/** The machine a little-endian ELF file is for; null when the file is not one */
export function elfMachine(file) {
  const header = Buffer.alloc(20);
  const handle = fs.openSync(file, 'r');
  try {
    if (fs.readSync(handle, header, 0, header.length, 0) < header.length) return null;
  } finally {
    fs.closeSync(handle);
  }
  if (header.toString('latin1', 0, 4) !== '\x7fELF' || header[5] !== 1) return null;
  return header.readUInt16LE(18);
}

/**
 * What an Android build does for each listed plugin: one with a CMakeLists.txt is built by Gradle's CMake step, for every
 * ABI (what is in its bin/ is not used); another must bring plugins/<name>/bin/<folder>/lib<name>.so for each ABI.
 * @returns {{name: string, kind: 'build'|'prebuilt', libraries: {abi: string, file: string, source: string}[]}[]}
 */
export function planAndroidPlugins({ projectDir, names, abis }) {
  return names.map((name) => {
    if (ANDROID_TAKEN_NAMES.includes(name.toLowerCase())) {
      throw new BuildError(`The plugin '${name}' can't be packaged for the android target: lib${name}.so is the name of a library the app or the system has; rename it`);
    }
    const folder = pluginFolder(projectDir, name);
    if (fs.existsSync(path.join(folder, 'CMakeLists.txt'))) return { name, kind: 'build', libraries: [] };
    const libraries = abis.map((abi) => {
      const file = pluginLibraryName('android', name);
      const relative = `plugins/${name}/bin/${ANDROID_PLUGIN_FOLDERS[abi]}/${file}`;
      const source = path.join(folder, 'bin', ANDROID_PLUGIN_FOLDERS[abi], file);
      if (!fs.existsSync(source) || !fs.statSync(source).isFile()) {
        throw new BuildError(`The plugin '${name}' can't be built for the android target: plugins/${name} has no CMakeLists.txt, `
          + `and there is no prebuilt library ${relative} (for ${abi})`);
      }
      if (elfMachine(source) !== ANDROID_MACHINES[abi]) throw new BuildError(`The plugin '${name}': ${relative} is not a library for ${abi}`);
      return { abi, file, source };
    });
    return { name, kind: 'prebuilt', libraries };
  });
}

/**
 * What to do for each listed plugin of a desktop package, decided before anything compiles: a folder with a
 * CMakeLists.txt is built (what is in its bin/ is not used), else the library in its bin/<system>-<arch>/ is taken. A
 * plugin with neither fails. A target that links its plugins has nothing to do here: an empty list.
 * @returns {{name: string, file: string, library: string, kind: 'build'|'prebuilt'}[]} library: where the file will be
 */
export function planPlugins({ engineRoot, projectDir, descriptor, names, config, options, treeDir, toolchainFile = null, jobs, hostArch }) {
  if (names.length === 0 || pluginMode(descriptor) === 'linked') return [];
  const platform = requirePluginPlatform(descriptor, names, hostArch);
  return names.map((name) => {
    const sourceDir = pluginFolder(projectDir, name);
    const file = pluginLibraryName(platform.system, name);
    if (fs.existsSync(path.join(sourceDir, 'CMakeLists.txt'))) {
      const buildDir = path.join(treeDir, 'n2plugins', name);
      const outDir = path.join(buildDir, 'n2out');
      return { name, file, kind: 'build', system: platform.system, library: path.join(outDir, file), buildDir, outDir,
        ...pluginCmake({ engineRoot, descriptor, platform, sourceDir, buildDir, outDir, config, options, toolchainFile, jobs }) };
    }
    const library = path.join(sourceDir, 'bin', platform.folder, file);
    if (!fs.existsSync(library) || !fs.statSync(library).isFile()) {
      throw new BuildError(`The plugin '${name}' can't be built for the ${descriptor.name} target: plugins/${name} has no CMakeLists.txt, `
        + `and there is no prebuilt library plugins/${name}/bin/${platform.folder}/${file}`);
    }
    return { name, file, kind: 'prebuilt', system: platform.system, library };
  });
}

// ucrtbased.dll, and the C++ runtime's DLLs whose names end in d: vcruntime140d, vcruntime140_1d, msvcp140d, msvcr120d...
const DEBUG_RUNTIME = /^(ucrtbased|(msvcp|msvcr|vcruntime|concrt|vccorlib|vcomp|mfc)\d+u?(_[a-z0-9_]+)?d)\.dll$/i;

// The release DLLs of the same runtime, which Windows does not include. The Universal CRT (ucrtbase.dll,
// api-ms-win-crt-*) is part of Windows 10, so it is not one of them
const SHARED_RUNTIME = /^(msvcp|msvcr|vcruntime|concrt|vccorlib|vcomp|mfc)\d+u?(_[a-z0-9_]+)?\.dll$/i;

/** The DLLs a Windows library imports (delay-loaded ones too); null when the file is not a PE image that can be read */
export function importedDlls(file) {
  const data = fs.readFileSync(file);
  try {
    if (data.readUInt16LE(0) !== 0x5a4d) return null; // "MZ"
    const pe = data.readUInt32LE(0x3c);
    if (data.readUInt32LE(pe) !== 0x00004550) return null; // "PE\0\0"
    const sections = data.readUInt16LE(pe + 6);
    const optional = pe + 24;
    const table = optional + data.readUInt16LE(pe + 20);
    const magic = data.readUInt16LE(optional);
    if (magic !== 0x20b && magic !== 0x10b) return null;
    const directories = optional + (magic === 0x20b ? 112 : 96);
    const directoryCount = data.readUInt32LE(directories - 4);
    const offsetOf = (address) => {
      for (let i = 0; i < sections; ++i) {
        const section = table + i * 40;
        const size = Math.max(data.readUInt32LE(section + 8), data.readUInt32LE(section + 16));
        const start = data.readUInt32LE(section + 12);
        if (address >= start && address < start + size) return data.readUInt32LE(section + 20) + (address - start);
      }
      throw new RangeError('an address outside every section');
    };
    const names = [];
    // Directory 1, the imports: 20-byte entries with the DLL's name at 12. Directory 13, the delay-loaded ones: 32 and 4
    for (const [index, entrySize, nameAt] of [[1, 20, 12], [13, 32, 4]]) {
      if (index >= directoryCount) continue;
      const address = data.readUInt32LE(directories + index * 8);
      if (address === 0) continue;
      for (let entry = offsetOf(address); data.readUInt32LE(entry + nameAt) !== 0; entry += entrySize) {
        const start = offsetOf(data.readUInt32LE(entry + nameAt));
        const end = data.indexOf(0, start);
        if (end < 0) return null;
        names.push(data.toString('latin1', start, end));
      }
    }
    return names;
  } catch (error) {
    if (error instanceof RangeError) return null; // truncated or malformed
    throw error;
  }
}

/** The debug runtime DLLs a Windows library imports (empty: none); null when it is not a Windows library */
export function debugRuntimeImports(file) {
  return importedDlls(file)?.filter((name) => DEBUG_RUNTIME.test(name)) ?? null;
}

/**
 * A library as it may go into a package: throws a BuildError saying why not, and returns what the user should know about
 * one that may, or null
 */
export function checkLibrary({ name, file, system, library }) {
  if (system !== 'windows') return null;
  const imports = importedDlls(library);
  if (imports === null) throw new BuildError(`The plugin '${name}': ${library} is not a Windows library`);
  const debug = imports.filter((dll) => DEBUG_RUNTIME.test(dll));
  if (debug.length) {
    throw new BuildError(`The plugin '${name}' is not packaged: ${file} uses the MSVC debug runtime (it imports ${debug.join(', ')}), `
      + 'which a game can\'t ship. Build it as Release or RelWithDebInfo.');
  }
  const shared = imports.filter((dll) => SHARED_RUNTIME.test(dll));
  if (shared.length) {
    return `The plugin '${name}': ${file} uses the MSVC runtime DLLs (it imports ${shared.join(', ')}), which the package does not include. `
      + 'The game loads it only where the Visual C++ redistributable is installed; link the runtime statically (/MT) to need none.';
  }
  return null;
}

/**
 * Copies a built library to plugins/<name>/bin/<folder>/ of the project, where the editor's host and a desktop player
 * that runs the project folder look for it. The engine loads a library only when its real path is inside plugins/<name>/,
 * so none is written through a link that leads out of it. The file is replaced by a rename: a failure leaves the old one.
 * @returns {string} the file written
 */
export function installPlugin({ projectDir, name, folder, file, source }) {
  const pluginDir = path.join(projectDir, 'plugins', name);
  const target = path.join(pluginDir, 'bin', folder, file);
  // The deepest folder that is there already: what is made below it is made inside it
  let existing = path.dirname(target);
  while (!fs.existsSync(existing)) existing = path.dirname(existing);
  const root = fs.realpathSync.native(pluginDir);
  const real = fs.realpathSync.native(existing);
  if (real !== root && !real.startsWith(root + path.sep)) {
    throw new BuildError(`The plugin '${name}': ${existing} leads outside the project's plugins/${name}/ folder, to ${real} (a symbolic link or junction), `
      + 'where the engine would not load a library from');
  }
  const temporary = `${target}.n2new`;
  try {
    fs.mkdirSync(path.dirname(target), { recursive: true });
    fs.copyFileSync(source, temporary);
    fs.renameSync(temporary, target);
  } catch (error) {
    fs.rmSync(temporary, { force: true });
    throw new BuildError(`The plugin '${name}': ${target} could not be written (${error.code ?? error.message}). If the editor's host or a running game `
      + 'has this library loaded, close it and build again');
  }
  return target;
}

/**
 * Builds the plugins that have sources, each in its own tree, and checks every library. Any that fails fails the build.
 * @returns {Promise<{name: string, file: string, source: string}[]>} the libraries to package
 */
export async function buildPlugins({ plans, cmake, env, reporter, run = runProcess }) {
  const libraries = [];
  for (const plugin of plans) {
    if (plugin.kind === 'build') {
      reporter.step('plugin', `Building the plugin ${plugin.name}`);
      fs.mkdirSync(plugin.buildDir, { recursive: true });
      // Emptied, so what is found afterwards is what this build made
      fs.rmSync(plugin.outDir, { recursive: true, force: true });
      if (needsConfigure(plugin.buildDir, plugin.configureArgs)) {
        const code = await run(cmake, plugin.configureArgs, { env, cwd: plugin.buildDir, reporter });
        if (code !== 0) throw new BuildError(`CMake could not configure the plugin '${plugin.name}' (exit code ${code}; see the log above)`);
        recordConfigure(plugin.buildDir, plugin.configureArgs);
      }
      const code = await run(cmake, plugin.buildArgs, { env, cwd: plugin.buildDir, reporter });
      if (code !== 0) throw new BuildError(`The plugin '${plugin.name}' failed to build (exit code ${code}; see the log above)`);
      if (!fs.existsSync(plugin.library)) {
        throw new BuildError(`Building the plugin '${plugin.name}' made no ${plugin.file} in ${plugin.outDir}: its CMakeLists.txt must make a library `
          + `named ${plugin.name} (add_library(${plugin.name} MODULE ...)) and leave the output folder to n2build`);
      }
    } else {
      reporter.log('stdout', `Plugin ${plugin.name}: the prebuilt ${plugin.library}`);
    }
    const warning = checkLibrary(plugin);
    if (warning) reporter.warning(warning);
    libraries.push({ name: plugin.name, file: plugin.file, source: plugin.library });
  }
  return libraries;
}
