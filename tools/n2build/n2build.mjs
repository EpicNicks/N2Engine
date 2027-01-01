#!/usr/bin/env node
// n2build: builds an N2Engine game for a target (build targets stage 1; docs/build-targets.html).
//
//   node tools/n2build/n2build.mjs list
//   node tools/n2build/n2build.mjs doctor --target <name> [--project DIR]
//   node tools/n2build/n2build.mjs build  --target <name> --project DIR [--config debug|release] [--out DIR]
//                                         [--build-dir DIR] [--archive zip|7z] [--jobs N] [--dry-run]
//   node tools/n2build/n2build.mjs run    --target <name> --project DIR [--config ...] [--no-build] [--frames N] [--port N]
//                                         [--device SERIAL] [--seconds N]
//   node tools/n2build/n2build.mjs cook   --target <name> --project DIR [--out FILE] [--pack zip|stored|7z]
//   node tools/n2build/n2build.mjs profile --project DIR [--scene S] [--frames N] [--runs N] [--out FILE] [--json] ...
//   node tools/n2build/n2build.mjs profile report FILE [--json] [--limit N] [--sort S] [--script P] [--frame N] [--trace OUT]
//   node tools/n2build/n2build.mjs profile compare BEFORE AFTER [--fail-over PERCENT] [--json]
//   node tools/n2build/n2build.mjs plugins --project DIR [--target <name>] [--config ...] [--build-dir DIR] [--jobs N]
//                                          [--dry-run]
//   node tools/n2build/n2build.mjs plugins add <name | git address> --project DIR [--version V] [--folder F] [--name N]
//   node tools/n2build/n2build.mjs plugins remove <name> --project DIR [--force]
//   node tools/n2build/n2build.mjs plugins list --project DIR [--available]
//
// plugins add, remove, list: the project's plugins that come from a git repository (lib/plugin-store.mjs). They build nothing.
// plugins: builds the project's native plugins that have sources and puts each library into
// plugins/<name>/bin/<system>-<arch>/, where the editor's host and a player running the project folder look. The target
// is a desktop one (default: this machine's system).
//
// --allow-plugins (build, run, plugins): needed for a project that lists native plugins (build.plugins), whose code runs when they
// are built and when the game runs (requirePluginConsent). The editor passes it only after the user said they trust the project.
//
// --pack (build, cook): how the game's files are packaged (docs/packs.html): zip, stored (an uncompressed zip), 7z
// (non-solid, through 7-Zip) or folder (the project folder as it is). Default: the target's build.targets pack, else the
// descriptor's package.pack, else zip for desktop and stored for the web.
//
// Common: --json (one JSON event per line on stdout, for the editor), --targets-dir DIR (more target descriptors; also
// N2BUILD_TARGET_DIRS and "targetFolders" in the user's n2build.json).
//
// The final game is always built from source (decision D3): the target's player is compiled with the project's module list
// in a build tree kept per target, configuration and list, then packaged with the game's data. A desktop player is also
// kept in the player cache (lib/player-cache.mjs), and a later build of any project whose player would compile the same is
// packaged from it with no compile; --rebuild-engine compiles it again (orchestrator/proposals/player-cache.md).
//
// profile (lib/profile.mjs, docs/profiler.html): runs the game with the profiler's recorder and says what was slow; report and
// compare read captures. Only their result goes to stdout, everything else to stderr.
//
// Exit codes: 0 done, 1 the build or a check failed, 2 wrong usage; profile also 3 the game failed, 4 slower than
// --fail-over allows.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

import {
  archivePackage, checkPhysics, engineRevision, needsConfigure, packageDesktop, packageWeb, packBeforeConfigure, packPath, planBuild, safeName,
  playerListName, preparePackageDir, privatePath, readMarker, readProject, recordConfigure, resolvePackFormat, runProcess, writeMarker,
} from './lib/build.mjs';
import { engineState, findPlayer, iconHash, playerCacheDir, playerInputs, playerKey, prunePlayers, storePlayer } from './lib/player-cache.mjs';
import { findAdb, parseDevices, pickDevice, runOnDevice, streamLines } from './lib/adb.mjs';
import { captureProcess, checkDeviceAppId, deviceDescriptor, iosConfigureArgs, iosSettings, packageIos, removeStaleIosIcon, runInSimulator } from './lib/apple.mjs';
import { checkPushed, dispatchAndFollow, gitState, workflowInputs, workflowTemplate } from './lib/remote.mjs';
import { checkPageSizes, pageSizeWarning } from './lib/android-pages.mjs';
import { cmakeInstallDir, gradleInvocation, packageAndroid, planAndroid, prepareGradleTree } from './lib/android.mjs';
import { resolveStrictFp, scanProject, strictFpWarning } from '../../scripts/project-modules.mjs';
import { PACK_EXTENSION, checkProjectModules, cookPack, findSevenZip } from './lib/cook.mjs';
import { findShaderSources, shaderTargetsFor } from './lib/shaders.mjs';
import { buildPlugins, checkLinkedPlugins, installPlugin, planPlugins, pluginMode, pluginPlatform, readPluginList, readPluginManifest, requirePluginPlatform, supportedPlugins } from './lib/plugins.mjs';
import { checkRemoteSdks, frameworkFolders, iosSdkArgs, planIosSdks, writeIosSdks } from './lib/ios-sdks.mjs';
import { ANDROID_LIBRARY_LOCK, fileChanges, libraryChanges, libraryLockError, readLibraryReport, writeLibraryLock } from './lib/android-sdks.mjs';
import { pluginSettingValues, setsPluginValues } from './lib/plugin-settings.mjs';
import { addPlugin, availablePlugins, interruptedPlugin, listPlugins, removePlugin } from './lib/plugin-store.mjs';
import { cachedTint, installTint } from './lib/tint.mjs';
import { findTool } from '../n2shader/lib/tools.mjs';
import { PACK_KINDS } from './lib/descriptors.mjs';
import { appliesIcon, effectiveIcon, loadIcon, writeAndroidIcon, writeIconResource, writeIosIcon, writeWebIcons } from './lib/icon.mjs';
import { findTarget, loadDescriptors, readUserSettings, userSettingsFile } from './lib/descriptors.mjs';
import { BuildError, Reporter } from './lib/report.mjs';
import { PROFILE_ACTIONS, PROFILE_FLAG_OPTIONS, PROFILE_USAGE, PROFILE_VALUE_OPTIONS, checkProfileOptions, compareCaptures, profileGame, reportCapture } from './lib/profile.mjs';
import { serveFolder } from './lib/serve.mjs';
import { androidSigningEnv, resolveAndroidSigning, signingProfileName, withoutSigningEnv } from './lib/signing.mjs';
import { checkToolchains, findOnPath, systemProbe } from './lib/toolchains.mjs';

export const ENGINE_ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const COMMANDS = ['list', 'doctor', 'build', 'run', 'cook', 'plugins', 'profile', 'apple-workflow'];
const PLUGIN_ACTIONS = ['add', 'remove', 'list'];
// The desktop target of each system, which n2build plugins builds for without --target
const HOST_TARGETS = { win32: 'windows', linux: 'linux', darwin: 'macos' };
const VALUE_OPTIONS = new Set(['--target', '--project', '--config', '--out', '--build-dir', '--archive', '--jobs', '--frames', '--port', '--targets-dir', '--pack',
  '--signing', '--device', '--seconds', '--version', '--folder', '--name', '--repository', '--expect-commit', '--expect-folder']);
const FLAG_OPTIONS = new Set(['--json', '--dry-run', '--no-build', '--help', '--ipa', '--strip-shader-sources', '--allow-plugins', '--rebuild-engine', '--force', '--available', '--same-source', '--keep-project-file', '--accept-dependencies']);

export const USAGE = `Usage: n2build <command> [options]
  list                         the targets, and which build on this machine
  doctor --target T            what target T needs and whether this machine has it
  build  --target T --project DIR [--config debug|release] [--out DIR] [--build-dir DIR]
         [--archive zip|7z] [--jobs N] [--dry-run]
  run    --target T --project DIR [--config debug|release] [--no-build] [--frames N] [--port N]
         [--device SERIAL] [--seconds N]   (android: the device, and how long to follow the game's log)
         build and run take --allow-plugins for a project that lists native plugins (build.plugins): their
         code runs when they are built (CMake) and when the game runs. Give it only for projects you trust
         and --accept-dependencies (android: write the libraries that the plugins bring into plugins/n2plugins.android.lock.json)
  cook   --target T --project DIR [--out FILE] [--pack zip|stored|7z] [--strip-shader-sources]
  plugins --project DIR [--target T] [--config debug|release] [--build-dir DIR] [--jobs N] [--dry-run]
         builds the project's native plugins into plugins/<name>/bin/<system>-<arch>/, for the editor and for running
         the project folder (a desktop target; default: this system's). Takes --allow-plugins, as build does
  plugins add NAME --project DIR [--version V] [--repository URL]
  plugins add GIT-ADDRESS --project DIR [--version TAG-OR-COMMIT] [--folder F] [--name N]
         copies a plugin into the project and lists it; builds and runs nothing. NAME is one of a plugin repository
         (--repository or N2BUILD_PLUGIN_REPOSITORY; default: github.com/EpicNicks/N2Engine-Plugins)
         With --dry-run it only says what it would add, and from which commit; --expect-commit HASH and
         --expect-folder FOLDER (empty: the whole repository) refuse another commit or folder, and
         --same-source refuses to replace a plugin the project has from another repository
  plugins remove NAME --project DIR [--force]
         add and remove take --keep-project-file: build.plugins of project.n2proj is left to the caller
  plugins list --project DIR [--available [--repository URL]]
${PROFILE_USAGE}
  apple-workflow --project DIR   writes .github/workflows/n2build-apple.yml into the game's repository (iOS and
         macOS build there when this machine is not a Mac; docs/apple.html#remote)
         build also takes --pack zip|stored|7z|folder (how the game's files are packaged)
         and --ipa (ios: for real devices, an unsigned .ipa to sign and install with a tool of yours)
         and --signing PROFILE (a signing profile in your n2build.json; default: the project's)
         and --rebuild-engine (a desktop target: compile the player even when the player cache has it)
Common: --json (JSON lines for the editor), --targets-dir DIR (more targets)`;

export class UsageError extends Error {}

/** argv -> {command, options}; repeated --targets-dir accumulate */
export function parseArguments(argv) {
  const [command, ...rest] = argv;
  if (command === undefined || command === '--help' || command === '-h') return { command: 'help', options: {} };
  if (!COMMANDS.includes(command)) throw new UsageError(`Unknown command '${command}'`);
  const options = { targetsDir: [] };
  if (command === 'plugins' && PLUGIN_ACTIONS.includes(rest[0])) {
    options.action = rest.shift();
    if (options.action !== 'list') {
      if (rest[0] === undefined || rest[0].startsWith('-')) throw new UsageError(`plugins ${options.action} needs ${options.action === 'add' ? 'a plugin\'s name or git address' : 'a plugin\'s name'}`);
      options.plugin = rest.shift();
    }
  }
  if (command === 'profile' && Object.hasOwn(PROFILE_ACTIONS, rest[0] ?? '')) {
    options.action = rest.shift();
    options.files = [];
    while (rest.length && !rest[0].startsWith('--')) options.files.push(rest.shift());
  }
  for (let i = 0; i < rest.length; ++i) {
    let arg = rest[i];
    let value;
    const eq = arg.indexOf('=');
    if (arg.startsWith('--') && eq > 0) {
      value = arg.slice(eq + 1);
      arg = arg.slice(0, eq);
    }
    if (FLAG_OPTIONS.has(arg) || (command === 'profile' && PROFILE_FLAG_OPTIONS.has(arg))) {
      if (value !== undefined) throw new UsageError(`${arg} takes no value`);
      options[camel(arg)] = true;
    } else if (VALUE_OPTIONS.has(arg) || (command === 'profile' && PROFILE_VALUE_OPTIONS.has(arg))) {
      if (value === undefined) {
        if (i + 1 >= rest.length) throw new UsageError(`${arg} needs a value`);
        value = rest[++i];
      }
      if (arg === '--targets-dir') options.targetsDir.push(value);
      else options[camel(arg)] = value;
    } else {
      throw new UsageError(`Unknown option '${arg}'`);
    }
  }
  // --config left out: the project's build.targets.<target>.config, else release (resolveConfig). A private target may
  // name other configurations; its descriptor decides which exist (resolveOptions)
  if (options.config !== undefined && !/^[a-z][a-z0-9-]{0,31}$/.test(options.config)) {
    throw new UsageError('--config must be a configuration name such as debug or release');
  }
  for (const [name, key] of [['--jobs', 'jobs'], ['--frames', 'frames'], ['--port', 'port'], ['--seconds', 'seconds']]) {
    if (options[key] !== undefined) {
      const number = Number(options[key]);
      const min = key === 'port' ? 0 : 1;
      if (!Number.isInteger(number) || number < min || number > 65535 * (key === 'port' ? 1 : 1000)) {
        throw new UsageError(`${name} needs a whole number${key === 'port' ? ' from 0 to 65535' : ', 1 or more'}`);
      }
      options[key] = number;
    }
  }
  if (options.expectCommit !== undefined && !(options.action === 'add' && /^[0-9a-f]{40}([0-9a-f]{24})?$/.test(options.expectCommit))) {
    throw new UsageError('--expect-commit is for plugins add, and needs a full commit hash');
  }
  if (options.expectFolder !== undefined && options.action !== 'add') throw new UsageError('--expect-folder is for plugins add');
  if (options.sameSource && options.action !== 'add') throw new UsageError('--same-source is for plugins add');
  if (options.keepProjectFile && !['add', 'remove'].includes(options.action)) throw new UsageError('--keep-project-file is for plugins add and remove');
  if (options.dryRun && ['remove', 'list'].includes(options.action)) throw new UsageError(`plugins ${options.action} takes no --dry-run`);
  if (options.archive !== undefined && !['zip', '7z'].includes(options.archive)) throw new UsageError('--archive must be zip or 7z');
  if (options.pack !== undefined && !PACK_KINDS.includes(options.pack)) throw new UsageError(`--pack must be one of ${PACK_KINDS.join(', ')}`);
  if (command === 'cook' && options.pack === 'folder') throw new UsageError('cook makes a pack: --pack zip, stored or 7z');
  if (options.ipa && command !== 'build') throw new UsageError('--ipa is for build: it makes the .ipa of a real device, which n2build does not run');
  // run has no dry run: it would start the game, and a dry run is let through without --allow-plugins
  if (command === 'run' && options.dryRun) throw new UsageError('run takes no --dry-run, since it starts the game: build --dry-run prints what a build would do');
  if (command === 'profile' && !options.help) {
    const problem = checkProfileOptions(options);
    if (problem) throw new UsageError(problem);
  }
  if (command !== 'list' && command !== 'apple-workflow' && command !== 'plugins' && command !== 'profile' && !options.target) throw new UsageError(`${command} needs --target`);
  if ((command === 'build' || command === 'run' || command === 'cook' || command === 'plugins' || command === 'apple-workflow') && !options.project) {
    throw new UsageError(`${command} needs --project`);
  }
  return { command, options };
}

function camel(flag) {
  return flag.replace(/^--/, '').replace(/-([a-z])/g, (_, c) => c.toUpperCase());
}

/** The project's build.plugins; a list the player could not read fails the build */
function pluginList(project) {
  try {
    return readPluginList(project.project);
  } catch (error) {
    throw new BuildError(`${project.file}: ${error.message}`);
  }
}

/** The listed plugins that are for the target; says which are left out (plugins/<name>/n2plugin.json: platforms) */
function pluginsForTarget({ projectDir, descriptor, names, reporter }) {
  const { names: supported, leftOut } = supportedPlugins({ projectDir, descriptor, names });
  for (const { name, platforms } of leftOut) {
    reporter.log('stdout', `The plugin ${name} is left out: it is for ${platforms.join(', ') || 'no target'}, not for ${descriptor.name}. Plugins.Get("${name}") gives nil there`);
  }
  return supported;
}

/**
 * What the game sets for its plugins on the target (build.pluginSettings, build.targets.<target>.pluginSettings). A key that
 * a plugin needs and that is not set fails a build; `complete` false only warns, for a library that is built on its own
 */
function settingsForPlugins({ projectDir, descriptor, project, names, reporter, complete = true }) {
  const { values, missing, warnings } = pluginSettingValues({
    project: project.project, target: descriptor.name, system: descriptor.package.plugins?.system, listed: pluginList(project),
    plugins: names.map((name) => ({ name, settings: readPluginManifest(projectDir, name).settings })),
  });
  for (const warning of warnings) reporter.warning(warning);
  if (missing.length && complete) throw new BuildError(missing.join('\n'));
  for (const text of missing) reporter.warning(text);
  return values;
}

/**
 * A project that lists native plugins is built and run only with --allow-plugins: a plugin's CMakeLists.txt runs commands
 * when it is built and its library runs in the game, both with the user's rights. A dry run runs nothing, so it needs none
 */
export function requirePluginConsent(names, options, what = 'project') {
  if (names.length === 0 || options.allowPlugins || options.dryRun) return;
  throw new BuildError(`This ${what} lists native plugins (build.plugins: ${names.join(', ')}). Their code runs on this machine: `
    + 'CMake runs their CMakeLists.txt when they are built, and their libraries run inside the game. Build and run only projects '
    + 'you trust, and then pass --allow-plugins (docs/scripting-lua.html#native-plugins-packaging).');
}

/** plugins/<name> may be half of one version and half of another */
function refuseInterrupted(projectDir, names) {
  const name = interruptedPlugin(projectDir);
  if (names.includes(name)) throw new BuildError(`Changing plugins/${name} was cut off before it was done: add that plugin again, or remove it, before you build`);
}

/** The configuration to build: --config, else the target's settings in the project, else release */
export function resolveConfig(options, settings) {
  return options.config ?? settings?.config ?? 'release';
}

/** The package marker: what was built, for whom, and from which engine. No local paths: a web package is uploaded as it is */
export function markerInfo({ descriptor, config, entry, project, engine, builtAt, plugins = [] }) {
  const info = { target: descriptor.name, config, entry, game: project.name };
  // The native plugins the package holds: running it runs their code, whatever the project lists by then
  if (plugins.length) info.plugins = [...plugins];
  if (project.settings?.version !== undefined) info.version = project.settings.version;
  if (project.settings?.buildNumber !== undefined) info.buildNumber = project.settings.buildNumber;
  return { ...info, engine, builtAt };
}

/** The extra target folders: user settings, then N2BUILD_TARGET_DIRS, then --targets-dir */
export function extraTargetFolders(options, env, platform) {
  const settings = readUserSettings(userSettingsFile(env, platform));
  const fromEnv = (env.N2BUILD_TARGET_DIRS ?? '').split(path.delimiter).filter(Boolean);
  return [...(settings.targetFolders ?? []), ...fromEnv, ...options.targetsDir].map((f) => path.resolve(f));
}

/** Whether this machine builds the target in GitHub Actions: it cannot build it here, and the target says where else (D7) */
export function buildsRemotely(descriptor, platform) {
  return !descriptor.hostSystems.includes(platform) && descriptor.remote !== undefined;
}

/** The toolchains to check here: a remote build needs only its own (gh), the rest are the workflow runner's */
export function checkedToolchains(descriptor, ctx) {
  if (!buildsRemotely(descriptor, ctx.platform)) return checkToolchains(descriptor, ctx);
  return checkToolchains({ ...descriptor, toolchains: { required: descriptor.remote.toolchains ?? [], optional: [] } }, ctx);
}

function doctorReport(descriptor, toolchains, platform, physicsProblem) {
  const remote = buildsRemotely(descriptor, platform);
  const hostOk = descriptor.hostSystems.includes(platform) || remote;
  const checks = [
    { id: 'host', title: `Host system (${platform})`, required: true, ok: hostOk, version: null,
      detail: remote ? `builds in GitHub Actions (${descriptor.remote.workflow}; docs/apple.html#remote)` : hostOk ? '' : `${descriptor.name} builds on ${descriptor.hostSystems.join(', ')} only`,
      fix: hostOk ? null : `Build on ${descriptor.hostSystems.join(' or ')}` },
    ...toolchains.checks,
  ];
  if (physicsProblem !== undefined) {
    checks.push({ id: 'physics', title: 'Project physics modules', required: true, ok: physicsProblem === null, version: null, detail: physicsProblem ?? '', fix: physicsProblem ? 'Edit build.modules in project.n2proj' : null });
  }
  return { target: descriptor.name, displayName: descriptor.displayName, ok: checks.every((c) => c.ok || !c.required), checks };
}

/**
 * The strict floating-point answer for a build (resolveStrictFp), and a warning when the project turned it off but has objects
 * with a networking and a physics component. A project whose files cannot be scanned gets no opinion (null).
 */
function strictFpFor(projectDir, target, reporter) {
  let scan;
  try {
    scan = scanProject(projectDir, target);
  } catch {
    return null;
  }
  const warning = strictFpWarning(scan);
  if (warning) reporter.warning(warning);
  return resolveStrictFp(scan);
}

async function build(descriptor, options, ctx, reporter) {
  const projectDir = path.resolve(options.project);
  const project = readProject(projectDir, descriptor.name);
  const config = resolveConfig(options, project.settings);
  if (options.ipa) checkDeviceAppId(project.settings, project.name);
  if (project.settings.enabled === false) {
    reporter.warning(`The ${descriptor.name} target is turned off in this project (build.targets.${descriptor.name}.enabled); building it anyway`);
  }
  // The project's native plugins (docs/scripting-lua.html#native-plugins-packaging). What a target can't take is refused
  // here, before it builds anything, here or in GitHub Actions. Android's are checked with its ABIs (planAndroid)
  const pluginNames = pluginsForTarget({ projectDir, descriptor, names: pluginList(project), reporter });
  const plugging = pluginNames.length ? pluginMode(descriptor) : null;
  if (plugging === 'linked') checkLinkedPlugins({ projectDir, descriptor, names: pluginNames, project: project.project });
  else if (pluginNames.length && plugging !== 'android') requirePluginPlatform(descriptor, pluginNames);
  requirePluginConsent(pluginNames, options);
  refuseInterrupted(projectDir, pluginNames);
  const pluginValues = settingsForPlugins({ projectDir, descriptor, project, names: pluginNames, reporter });
  const physicsProblem = checkPhysics(project.modules, descriptor);
  const toolchains = checkedToolchains(descriptor, ctx);
  const report = doctorReport(descriptor, toolchains, ctx.platform, physicsProblem);
  if (!report.ok || options.json) reporter.doctor(report);
  for (const check of toolchains.checks) {
    if (!check.ok && !check.required) reporter.warning(`${check.title}: ${check.detail}. ${check.fix ?? ''}`.trim());
  }
  const notReadyError = physicsProblem ?? `This machine cannot build the ${descriptor.name} target yet (see above, or run n2build doctor --target ${descriptor.name})`;
  // A desktop target built here can be packaged from the player cache, which needs no compiler: when only toolchains are
  // missing, the build stops once it knows the cache has no player for it (below)
  const cacheable = descriptor.package.kind === 'desktop' && !buildsRemotely(descriptor, ctx.platform);
  const toolchainsOnly = report.checks.filter((check) => check.required && !check.ok).every((check) => check.id !== 'host' && check.id !== 'physics');
  if (!report.ok && !options.dryRun && !(cacheable && toolchainsOnly)) throw new BuildError(notReadyError);

  // The icon is read before anything compiles, so a missing or unreadable one fails at once
  const wanted = effectiveIcon(project.project, project.settings, descriptor.name);
  const applies = appliesIcon(descriptor);
  // A target's own icon that nothing applies is worth saying; the project's shared one is not, for every such target
  if (wanted?.own && !applies) {
    reporter.warning(`${wanted.key}: the ${descriptor.name} target applies no icon; this build has none`);
  }
  const icon = wanted && applies ? loadIcon(projectDir, wanted.value, { where: wanted.key, target: descriptor.name }) : null;
  for (const warning of icon?.warnings ?? []) reporter.warning(warning);

  const packFormat = resolvePackFormat(descriptor, project.settings, options.pack);
  const sevenZip = packFormat === '7z' ? findSevenZip(toolchains.env ?? ctx.env, ctx) : null;
  if (packFormat === '7z' && descriptor.package.kind === 'web') {
    throw new BuildError('The web player reads zip packs only (stored or zip): build the web target with --pack stored or zip');
  }
  if (packFormat === '7z' && !sevenZip && !options.dryRun) {
    throw new BuildError("A 7z pack needs 7-Zip's command line (7z, 7za or 7zz on PATH): install 7-Zip, or build with --pack zip");
  }
  if (buildsRemotely(descriptor, ctx.platform)) {
    return buildRemote({ descriptor, options, ctx, reporter, projectDir, project, config, toolchains, pluginNames, ready: report.ok });
  }
  if (descriptor.package.kind === 'android') {
    return buildAndroid({ descriptor, options, ctx, reporter, project, projectDir, config, toolchains, packFormat, sevenZip, icon, pluginNames, pluginValues, ready: report.ok });
  }
  // A web package of the folder holds project.n2proj as it is, so the game would read the settings of 'web'
  if (descriptor.package.kind === 'web' && packFormat === 'folder' && descriptor.name !== 'web' && setsPluginValues(project.project.build)) {
    throw new BuildError(`The game's plugins would not get the settings of ${descriptor.name}: build with --pack zip, stored or 7z`);
  }
  if (descriptor.package.kind === 'ios' && packFormat === 'folder') throw new BuildError('An iOS app holds the game as one pack: build with --pack zip, stored or 7z');
  // iOS: the pack and the app's identity are configure options (players/ios/CMakeLists.txt)
  const treeForPack = (plan) => packPath({ descriptor, packageDir: plan.packageDir, treeDir: plan.treeDir });
  const planOptions = {
    engineRoot: ENGINE_ROOT, projectDir, descriptor, config: config, modules: project.modules,
    present: toolchains.present, toolchainFile: toolchains.toolchainFile ?? (options.dryRun ? '<Emscripten.cmake from emsdk>' : null),
    buildRoot: options.buildDir ? path.resolve(options.buildDir) : null, outDir: options.out,
    jobs: options.jobs ?? os.availableParallelism(), gameName: project.name, packFormat, strictFp: strictFpFor(projectDir, descriptor.name, reporter),
    icon: icon !== null, profiler: options.profiler === true,
  };
  let plan = planBuild(planOptions);
  let iosSdks = null;
  if (descriptor.package.kind === 'ios') {
    iosSdks = planIosSdks({ projectDir, plugins: iosPlugins(projectDir, pluginNames), values: pluginValues, folders: frameworkFolders(ctx.env, ctx.platform),
      simulator: plan.options.CMAKE_OSX_SYSROOT !== 'iphoneos', architecture: plan.options.CMAKE_OSX_ARCHITECTURES || 'arm64',
      ownPlist: path.join(ENGINE_ROOT, 'players', 'ios', 'Info.plist.in') });
    plan = planBuild({ ...planOptions, extraConfigureArgs: [...iosConfigureArgs({ settings: project.settings, gameName: project.name, packFile: treeForPack(plan) }),
      ...iosSdkArgs({ treeDir: plan.treeDir, sdks: iosSdks })] });
  }
  const gamePack = packFormat === 'folder' ? null : packPath({ descriptor, packageDir: plan.packageDir, treeDir: plan.treeDir });
  const plugins = planPlugins({ engineRoot: ENGINE_ROOT, projectDir, descriptor, names: pluginNames, config, options: plan.options, treeDir: plan.treeDir,
    toolchainFile: descriptor.cmake.toolchainFile ? privatePath(descriptor, descriptor.cmake.toolchainFile) : null, jobs: planOptions.jobs });
  const player = cacheable ? playerCacheFor({ descriptor, config, project, plan, icon, options, ctx }) : {};
  const cached = player.hit ?? null;
  // A cached player needs no compiler, but a native plugin built from its sources still does
  const pluginsToCompile = plugins.filter((plugin) => plugin.kind === 'build').map((plugin) => plugin.name);
  const ready = report.ok || (cached !== null && toolchainsOnly && pluginsToCompile.length === 0);
  if (!ready && !options.dryRun) {
    throw new BuildError(cached && toolchainsOnly
      ? `The player is cached, but the native plugins ${pluginsToCompile.join(', ')} are built from their sources, which needs this target's compiler (see above)`
      : notReadyError);
  }
  if (!report.ok && ready) reporter.warning(`This machine cannot compile the ${descriptor.name} target, but the player cache has its player: packaging that one`);
  if (options.dryRun) {
    reporter.step('plan', `Plan for ${descriptor.name} (${config})`);
    if (cached) {
      reporter.log('stdout', `player: cached ${cached.dir} (no compile; --rebuild-engine compiles it)`);
    } else {
      reporter.log('stdout', `build tree: ${plan.treeDir}`);
      reporter.log('stdout', `cmake ${plan.configureArgs.join(' ')}`);
      reporter.log('stdout', `cmake ${plan.buildArgs.join(' ')}`);
      if (player.key) reporter.log('stdout', `player: compiled, then cached as ${path.join(player.root, player.key)}`);
      else if (player.off) reporter.log('stdout', `player: compiled, not cached (${player.off})`);
    }
    reporter.log('stdout', `package: ${plan.packageDir}`);
    reporter.log('stdout', `game: ${gamePack ? `${packFormat} pack ${gamePack}` : 'the project folder, copied'}`);
    for (const plugin of plugins) {
      reporter.log('stdout', plugin.kind === 'build' ? `plugin ${plugin.name}: cmake ${plugin.configureArgs.join(' ')}` : `plugin ${plugin.name}: prebuilt ${plugin.library}`);
      for (const { source } of plugin.runtime) reporter.log('stdout', `plugin ${plugin.name}: beside it ${source}`);
    }
    for (const { path: framework, dynamic } of iosSdks?.frameworks ?? []) reporter.log('stdout', `framework ${framework} (${dynamic ? 'embedded' : 'static'})`);
    if (plugging === 'linked') for (const name of pluginNames) reporter.log('stdout', `plugin ${name}: linked into the player from plugins/${name}`);
    return { ok: ready, dryRun: true, output: plan.packageDir, treeDir: plan.treeDir, ...playerResult(player),
      ...(ready ? {} : { error: 'Not ready (see the doctor report)' }) };
  }

  const cmake = findOnPath('cmake', toolchains.env, ctx) ?? 'cmake';
  // Before the engine: a plugin that can't be built fails the build while that is cheap
  const pluginLibraries = await buildPlugins({ plans: plugins, cmake, env: toolchains.env, reporter, projectDir });
  // The web package preloads the pack (N2ENGINE_WEB_PACK) and the iOS app bundles it, so it is cooked before CMake runs
  if (packBeforeConfigure(descriptor) && gamePack) {
    await prepareShaderTools({ descriptor, projectDir, env: toolchains.env, reporter });
    reporter.step('cook', `Packing the game (${packFormat}) into ${gamePack}`);
    fs.mkdirSync(plan.treeDir, { recursive: true });
    cookPack({ projectDir, outFile: gamePack, format: packFormat, target: descriptor.name, game: project.name, plugins: pluginNames, sevenZip, env: toolchains.env, ...cookOptions(descriptor, project, options), log: (line) => reporter.log('stdout', line) });
  }
  if (cached) {
    reporter.step('player', `Using the cached player ${player.key} (no compile; --rebuild-engine compiles it again)`);
    // The check the player's link step runs on a compiled build; the cook runs it for a pack
    if (packFormat === 'folder') checkProjectModules(projectDir, descriptor.name);
  } else {
    if (icon && descriptor.name === 'windows') writeIconResource(plan.treeDir, icon.image);
    if (icon && descriptor.package.kind === 'ios') writeIosIcon(plan.treeDir, icon.image);
    if (icon && descriptor.package.kind === 'web') writeWebIcons(plan.treeDir, icon.image);
    if (!icon && descriptor.package.kind === 'ios') removeStaleIosIcon(plan.treeDir, config);
    if (iosSdks) writeIosSdks({ treeDir: plan.treeDir, config, sdks: iosSdks });
    if (needsConfigure(plan.treeDir, plan.configureArgs)) {
      reporter.step('configure', `Configuring ${descriptor.displayName} (${config}) in ${plan.treeDir}`);
      const code = await runProcess(cmake, plan.configureArgs, { env: toolchains.env, cwd: ENGINE_ROOT, reporter });
      if (code !== 0) throw new BuildError(`CMake could not configure the ${descriptor.name} build (exit code ${code}; see the log above)`);
      recordConfigure(plan.treeDir, plan.configureArgs);
    }
    reporter.step('compile', `Building ${descriptor.cmake.target}`);
    const code = await runProcess(cmake, plan.buildArgs, { env: toolchains.env, cwd: ENGINE_ROOT, reporter });
    if (code !== 0) throw new BuildError(`The ${descriptor.name} build failed (exit code ${code}; see the log above)`);
    if (player.key) cachePlayer({ player, binDir: path.join(plan.treeDir, descriptor.package.from), descriptor, reporter });
  }

  reporter.step('package', `Packaging into ${plan.packageDir}`);
  if (descriptor.package.kind === 'desktop') await prepareShaderTools({ descriptor, projectDir, env: toolchains.env, reporter });
  preparePackageDir(plan.packageDir);
  const entry = descriptor.package.kind === 'desktop'
    ? packageDesktop({ treeDir: plan.treeDir, binDir: cached?.dir, descriptor, projectDir, packageDir: plan.packageDir, gameName: project.name, platform: ctx.platform,
      pack: { format: packFormat, sevenZip, env: toolchains.env, ...cookOptions(descriptor, project, options), log: (line) => reporter.log('stdout', line) },
      physicsGpu: project.project.settings?.physics?.gpu,
      plugins: pluginLibraries,
      onLeftOut: (left) => reporter.log('stdout', `Not packaged: ${left.join(', ')} (the project's physics.gpu is off; set it to on or auto for GPU physics)`) })
    : descriptor.package.kind === 'ios'
      ? packageIos({ treeDir: plan.treeDir, config, packageDir: plan.packageDir, gameName: project.name, ipa: options.ipa === true })
      : packageWeb({ treeDir: plan.treeDir, descriptor, packageDir: plan.packageDir });
  writeMarker(plan.packageDir, {
    ...markerInfo({ descriptor, config, entry, project, engine: engineRevision(ENGINE_ROOT), builtAt: new Date().toISOString(), plugins: pluginNames }),
    ...(descriptor.package.kind === 'ios' ? { appId: iosSettings(project.settings, project.name).appId, sdk: plan.options.CMAKE_OSX_SYSROOT } : {}),
    ...(player.key ? { playerKey: player.key } : {}),
  });
  let archive;
  if (options.archive) {
    reporter.step('archive', `Writing a .${options.archive} archive`);
    archive = archivePackage({ packageDir: plan.packageDir, format: options.archive, cmake, env: toolchains.env });
  }
  return { ok: true, output: plan.packageDir, entry, ...playerResult(player), ...(archive ? { archive } : {}) };
}

/**
 * The player cache for a desktop build (lib/player-cache.mjs; docs/build-targets.html#player-cache): {root, inputs, key,
 * hit} with hit the entry or null, or {off: why} when this build cannot use the cache. --rebuild-engine never takes a hit,
 * and a dry run looks without marking the entry used
 */
export function playerCacheFor({ descriptor, config, project, plan, icon, options, ctx }) {
  // A private target's own CMake folder and toolchain file are outside the engine checkout, so its state cannot see them
  if (descriptor.cmake.sourceDir || descriptor.cmake.toolchainFile) return { off: `the ${descriptor.name} target compiles files from its own folder` };
  const root = playerCacheDir(ctx.env, ctx.platform);
  if (!root) return { off: 'this machine has no cache folder; set N2BUILD_PLAYER_CACHE' };
  const engine = (ctx.engineState ?? engineState)(ENGINE_ROOT);
  if (!engine) return { off: 'the engine is not a git checkout, so its version cannot be told apart' };
  // Only the Windows player compiles its icon in (app.rc); Linux and macOS read it from the pack
  const inputs = playerInputs({ descriptor, config, options: plan.options, modules: project.modules, strictFp: project.project.build?.strictFp,
    profiler: project.project.build?.profiler, engine, icon: descriptor.name === 'windows' ? iconHash(icon?.image) : null });
  const key = playerKey(inputs);
  const hit = options.rebuildEngine ? null : findPlayer(root, key, { touch: !options.dryRun });
  return { root, inputs, key, hit };
}

/** Stores a compiled player and prunes the cache; a failure is a warning, since the package is still made */
function cachePlayer({ player, binDir, descriptor, reporter }) {
  try {
    const dir = storePlayer({ root: player.root, key: player.key, inputs: player.inputs, binDir, listName: playerListName(descriptor) });
    reporter.log('stdout', `Player cached as ${dir}`);
    for (const name of prunePlayers(player.root)) reporter.log('stdout', `Player cache: removed ${name}, the least recently used`);
  } catch (error) {
    reporter.warning(`The player was not cached (${error.message}); the next build compiles it again`);
  }
}

/** What a build result says about the player: cached or compiled, and its key */
function playerResult(player) {
  if (player.key === undefined && player.off === undefined) return {};
  return { player: player.hit ? 'cached' : 'compiled', ...(player.key ? { playerKey: player.key } : {}) };
}

/** The plugins that bring something of iOS's own */
function iosPlugins(projectDir, names) {
  return names.map((name) => ({ name, ...readPluginManifest(projectDir, name) })).filter((plugin) => plugin.ios !== null);
}

/**
 * A build in GitHub Actions (docs/apple.html#remote): the game's repository must be pushed; the workflow runs n2build on a
 * macOS runner and uploads the package, which lands in the package folder here
 */
async function buildRemote({ descriptor, options, ctx, reporter, projectDir, project, config, toolchains, pluginNames, ready }) {
  const runGit = (args) => ctx.run('git', args, { env: ctx.env });
  const state = gitState(projectDir, runGit);
  const engineRef = engineRevision(ENGINE_ROOT);
  // The runner's own n2build resolves build.strictFp from the pushed project; the warning is shown here too, before the wait
  strictFpFor(projectDir, descriptor.name, reporter);
  const packageDir = options.out ? path.resolve(options.out) : path.join(projectDir, '.n2', 'out', `${descriptor.name}-${config}`, safeName(project.name));
  if (options.dryRun) {
    reporter.step('plan', `Plan for ${descriptor.name} (${config}) in GitHub Actions`);
    reporter.log('stdout', `gh workflow run ${descriptor.remote.workflow} --ref ${state.branch} ${workflowInputs({ target: descriptor.name, config, projectPath: state.projectPath, engineRef, ipa: options.ipa }).join(' ')}`);
    reporter.log('stdout', `artifact: ${descriptor.remote.artifact}`);
    reporter.log('stdout', `package: ${packageDir}`);
    return { ok: ready, dryRun: true, remote: true, output: packageDir, ...(ready ? {} : { error: 'Not ready (see the doctor report)' }) };
  }
  checkPushed(state);
  if (descriptor.package.kind === 'ios') {
    const workflowFile = path.join(state.root, '.github', 'workflows', descriptor.remote.workflow);
    checkRemoteSdks({ projectDir, plugins: iosPlugins(projectDir, pluginNames), workflow: fs.existsSync(workflowFile) ? fs.readFileSync(workflowFile, 'utf8') : '',
      isTracked: (file) => runGit(['-C', projectDir, 'ls-files', '--', file]).stdout.trim() !== '' });
  }
  preparePackageDir(packageDir);
  const gh = toolchains.info.gh ?? 'gh';
  const followed = await dispatchAndFollow({
    descriptor, state, config, engineRef, packageDir, reporter, ipa: options.ipa,
    ...(ctx.remote ?? {
      exec: (args) => captureProcess(gh, args, { env: ctx.env }),
      stream: (args, onLine) => runProcess(gh, args, { env: ctx.env, cwd: state.root, reporter: { log: (_s, line) => onLine(line) } }),
      sleep: (ms) => new Promise((resolve) => { setTimeout(resolve, ms); }),
    }),
  });
  // The workflow's own n2build wrote the marker; it is checked like any package
  const marker = readMarker(packageDir);
  if (marker.target !== descriptor.name) throw new BuildError(`The workflow's artifact holds a ${marker.target} package, not ${descriptor.name}`);
  return { ok: true, output: packageDir, entry: marker.entry, remote: followed.url };
}

/**
 * The Android build (docs/android.html): cook the pack into the tree's assets, copy the Gradle template in, and let Gradle
 * build libn2game.so (its CMake step, with the NDK) and the APK
 */
async function buildAndroid({ descriptor, options, ctx, reporter, project, projectDir, config, toolchains, packFormat, sevenZip, icon, pluginNames, pluginValues, ready }) {
  if (packFormat === 'folder') throw new BuildError('An APK holds the game as one pack: build the android target with --pack zip, stored or 7z');
  const cmake = findOnPath('cmake', toolchains.env, ctx);
  // The signing profile: named by --signing or the project, resolved from the user's n2build.json (lib/signing.mjs). A
  // debug build always uses the SDK's debug key
  const profileName = signingProfileName(options, project.settings);
  if (profileName && config === 'debug') reporter.warning(`A debug build is signed with the SDK's debug key; the signing profile "${profileName}" is used for release builds`);
  const plan = planAndroid({
    engineRoot: ENGINE_ROOT, projectDir, descriptor, config, modules: project.modules, settings: project.settings,
    info: toolchains.info, cmakeDir: cmakeInstallDir(cmake), buildRoot: options.buildDir ? path.resolve(options.buildDir) : null,
    outDir: options.out, gameName: project.name, signingProfile: profileName, strictFp: strictFpFor(projectDir, descriptor.name, reporter),
    icon: icon !== null, pluginNames, pluginValues, acceptDependencies: options.acceptDependencies === true,
  });
  const gradle = toolchains.info.gradle ?? 'gradle';
  if (options.dryRun) {
    reporter.step('plan', `Plan for ${descriptor.name} (${config})`);
    reporter.log('stdout', `build tree: ${plan.treeDir}`);
    reporter.log('stdout', `game: ${packFormat} pack ${plan.packFile}`);
    reporter.log('stdout', `gradle ${plan.gradleArgs.join(' ')}`);
    reporter.log('stdout', `apk: ${plan.apk}`);
    for (const plugin of plan.plugins) {
      reporter.log('stdout', plugin.kind === 'build' ? `plugin ${plugin.name}: built by Gradle from plugins/${plugin.name}`
        : `plugin ${plugin.name}: prebuilt ${plugin.libraries.map((library) => library.source).join(', ')}`);
    }
    for (const library of [...(plan.sdks?.dependencies ?? []), ...Object.keys(plan.sdks?.files ?? {})]) reporter.log('stdout', `library ${library}`);
    if (plan.aab) reporter.log('stdout', `aab: ${plan.aab}`);
    reporter.log('stdout', `signing: ${plan.signingProfile ? `the profile "${plan.signingProfile}" (read when the build runs)` : plan.signed ? 'the SDK debug key' : 'none (an unsigned APK)'}`);
    reporter.log('stdout', `package: ${plan.packageDir}`);
    return { ok: ready, dryRun: true, output: plan.packageDir, treeDir: plan.treeDir, ...(ready ? {} : { error: 'Not ready (see the doctor report)' }) };
  }
  if (plan.libraryLock && !plan.acceptDependencies) {
    const changes = fileChanges(plan.libraryLock.files, plan.sdks.files);
    if (changes.length) throw libraryLockError(changes, true);
  }
  // Read only now, when the build runs; its passwords are hidden in every line from here on, and reach Gradle only in its
  // process environment
  let gradleEnv = withoutSigningEnv(toolchains.env);
  if (plan.signingProfile) {
    const settingsFile = userSettingsFile(ctx.env, ctx.platform);
    const signing = resolveAndroidSigning(plan.signingProfile, readUserSettings(settingsFile), {
      env: ctx.env, settingsFile: settingsFile ?? 'n2build.json',
      ...(ctx.exists ? { exists: ctx.exists } : {}),
      ...(ctx.readFile ? { readFile: ctx.readFile } : {}),
    });
    reporter.addSecret(signing.storePassword);
    reporter.addSecret(signing.keyPassword);
    gradleEnv = { ...gradleEnv, ...androidSigningEnv(signing) };
  }
  reporter.step('cook', `Packing the game (${packFormat}) into ${plan.packFile}`);
  prepareGradleTree(plan);
  writeAndroidIcon(plan.treeDir, icon?.image ?? null);
  await prepareShaderTools({ descriptor, projectDir, env: toolchains.env, reporter });
  cookPack({ projectDir, outFile: plan.packFile, format: packFormat, target: descriptor.name, game: project.name, plugins: pluginNames, sevenZip, env: toolchains.env, ...cookOptions(descriptor, project, options), log: (line) => reporter.log('stdout', line) });

  reporter.step('compile', `Building the ${plan.aab ? 'APK and AAB' : 'APK'} with Gradle (${config}; the engine for ${plan.properties.abis})`);
  const invocation = gradleInvocation(gradle, plan.gradleArgs, ctx.platform);
  const code = await runProcess(invocation.command, invocation.args, { env: gradleEnv, cwd: plan.gradleDir, reporter, spawnOptions: invocation.options });
  const libraries = plan.sdks && readLibraryReport(plan.gradleDir);
  if (libraries && plan.acceptDependencies) {
    writeLibraryLock(projectDir, { libraries, files: plan.sdks.files });
    reporter.log('stdout', `Wrote plugins/${ANDROID_LIBRARY_LOCK} (${Object.keys(libraries).length} libraries): commit it with the game`);
  } else if (libraries) {
    // Without a lock the plugins' own files are new too (with one they were compared before Gradle)
    const changes = [...fileChanges(plan.libraryLock?.files ?? {}, plan.sdks.files), ...libraryChanges(plan.libraryLock?.libraries ?? {}, libraries)];
    if (changes.length) throw libraryLockError(changes, plan.libraryLock !== null);
  }
  if (code !== 0) throw new BuildError(`The ${descriptor.name} build failed (Gradle exit code ${code}; see the log above)`);

  reporter.step('package', `Packaging into ${plan.packageDir}`);
  preparePackageDir(plan.packageDir);
  const files = packageAndroid({ plan, packageDir: plan.packageDir, gameName: project.name });
  const entry = files.apk;
  const pages = pageSizeWarning(checkPageSizes(path.join(plan.packageDir, entry)).problems);
  if (pages) reporter.warning(pages);
  // The profile's name only: never its keystore path or anything read from it
  writeMarker(plan.packageDir, {
    ...markerInfo({ descriptor, config, entry, project, engine: engineRevision(ENGINE_ROOT), builtAt: new Date().toISOString(), plugins: pluginNames }),
    appId: plan.appId, abis: plan.properties.abis.split(','), signed: plan.signed,
    ...(plan.signingProfile ? { signingProfile: plan.signingProfile } : {}), ...(files.aab ? { bundle: files.aab } : {}),
  });
  if (!plan.signed) {
    reporter.warning('The release APK is unsigned: Android installs only signed APKs. Name a signing profile (build.targets.android.signing, or --signing; docs/android.html#signing)');
  }
  let archive;
  if (options.archive) {
    reporter.step('archive', `Writing a .${options.archive} archive`);
    archive = archivePackage({ packageDir: plan.packageDir, format: options.archive, cmake: cmake ?? 'cmake', env: toolchains.env });
  }
  return { ok: true, output: plan.packageDir, entry, ...(files.aab ? { bundle: files.aab } : {}), ...(archive ? { archive } : {}) };
}

/**
 * What the cook needs to know of the project's settings: the shader payloads this target's renderers use, whether shader sources
 * are left out, and whether font atlases are stored
 */
export function cookOptions(descriptor, project, options) {
  return { shaderTargets: shaderTargetsFor(descriptor), stripShaderSources: options.stripShaderSources === true || project.settings?.stripShaderSources === true,
    fontAtlases: project.fontAtlases, joinedForms: project.modules?.textshaping !== false };
}

/**
 * The shader cook needs Tint for a web target. When the project has shaders and no Tint is found (TINT, PATH, the copy n2build
 * keeps), the pinned one is downloaded once: only that binary, hash-checked (lib/tint.mjs). Sets TINT in env.
 */
export async function prepareShaderTools({ descriptor, projectDir, env, reporter, install = installTint }) {
  if (findShaderSources(projectDir).length === 0 || !shaderTargetsFor(descriptor).includes('webgpu')) return;
  if (findTool('tint', { env })) return;
  const cached = cachedTint({ env });
  if (cached) { env.TINT = cached; return; }
  env.TINT = await install({ env, log: (line) => reporter.log('stdout', line) });
}

/** n2build cook: the game's pack alone (what build puts in a package), with its manifest beside it */
async function cook(descriptor, options, ctx, reporter) {
  const projectDir = path.resolve(options.project);
  const project = readProject(projectDir, descriptor.name);
  const format = resolvePackFormat(descriptor, project.settings, options.pack);
  if (format === 'folder') throw new BuildError(`The ${descriptor.name} target packages the project folder as it is; choose --pack zip, stored or 7z`);
  const plugins = pluginsForTarget({ projectDir, descriptor, names: pluginList(project), reporter });
  const outFile = path.resolve(options.out ?? path.join(projectDir, '.n2', 'out', `${descriptor.name}-game${PACK_EXTENSION}`));
  reporter.step('cook', `Packing the game (${format}) into ${outFile}`);
  const env = { ...ctx.env };
  await prepareShaderTools({ descriptor, projectDir, env, reporter });
  const manifest = cookPack({ projectDir, outFile, format, target: descriptor.name, game: project.name, plugins, sevenZip: findSevenZip(ctx.env, ctx), env, ...cookOptions(descriptor, project, options), log: (line) => reporter.log('stdout', line) });
  return { ok: true, output: outFile, files: manifest.fileCount, size: fs.statSync(outFile).size, uncompressedSize: manifest.totalSize };
}

async function run(descriptor, options, ctx, reporter) {
  let packageDir;
  if (options.noBuild) {
    const projectDir = path.resolve(options.project);
    const project = readProject(projectDir, descriptor.name);
    // The package's plugins run with the game
    requirePluginConsent(pluginList(project), options);
    const toolchains = { present: new Set(descriptor.toolchains.optional) };
    packageDir = options.out ? path.resolve(options.out) : planBuild({
      engineRoot: ENGINE_ROOT, projectDir, descriptor, config: resolveConfig(options, project.settings), modules: project.modules,
      present: toolchains.present, toolchainFile: '-', gameName: project.name,
    }).packageDir;
  } else {
    const built = await build(descriptor, { ...options, archive: undefined }, ctx, reporter);
    packageDir = built.output;
  }
  const marker = readMarker(packageDir);
  if (marker.target !== descriptor.name) throw new BuildError(`${packageDir} holds a ${marker.target} package, not ${descriptor.name}`);
  // What the package holds, which the project may no longer list (--no-build, or another package named with --out)
  if (Array.isArray(marker.plugins)) requirePluginConsent(marker.plugins.map(String), options, 'package');

  if (descriptor.run.kind === 'executable') {
    const executable = path.join(packageDir, marker.entry);
    const args = ['--console-log', ...(options.frames ? ['--frames', String(options.frames)] : [])];
    reporter.step('run', `Running ${executable}`);
    const code = await runProcess(executable, args, { env: ctx.env, cwd: packageDir, reporter });
    if (code !== 0) throw new BuildError(`The game exited with code ${code}`);
    return { ok: true, output: packageDir };
  }

  if (descriptor.run.kind === 'ios-simulator') {
    if (marker.sdk === 'iphoneos') throw new BuildError(`${marker.entry} is for a real device, not the simulator: sign and install it with a tool of yours (docs/apple.html#signing), or build without --ipa`);
    if (ctx.platform !== 'darwin') {
      throw new BuildError('The iOS simulator runs on a Mac only. Off a Mac, the n2build-apple workflow runs the app in the simulator for 30 seconds (docs/apple.html#remote)');
    }
    const outcome = await runInSimulator({ app: path.join(packageDir, marker.entry), bundleId: marker.appId, env: ctx.env, reporter,
      seconds: options.seconds ?? null, ...(ctx.simulator ?? { exec: captureProcess, stream: streamLines }) });
    return { ok: true, output: packageDir, device: outcome.device, ended: outcome.reason };
  }

  if (descriptor.run.kind === 'android-device') {
    if (!marker.signed) throw new BuildError(`${marker.entry} is unsigned, and Android installs only signed APKs: build debug, or name a signing profile`);
    const sdk = checkToolchains({ ...descriptor, toolchains: { required: ['android-sdk'], optional: [] } }, ctx).info.androidSdk;
    const adb = findAdb(sdk, ctx);
    if (!adb) throw new BuildError("adb was not found (the Android SDK's platform-tools): install them with the SDK Manager");
    const listed = ctx.run(adb, ['devices', '-l'], { env: ctx.env });
    if (!listed || listed.status !== 0) throw new BuildError(`${adb} devices failed: ${listed?.stderr?.trim() || 'it did not start'}`);
    const device = pickDevice(parseDevices(listed.stdout), options.device);
    const outcome = await runOnDevice({ adb, apk: path.join(packageDir, marker.entry), appId: marker.appId, device, env: ctx.env, reporter,
      seconds: options.seconds ?? null, ...(ctx.adb ?? {}) });
    return { ok: true, output: packageDir, device: device.serial, pid: outcome.pid, ended: outcome.reason };
  }

  if (options.frames) {
    // Headless: the web package smoke test runs the package under node for N frames (scripts/web-package-smoke.mjs)
    reporter.step('run', `Running ${packageDir} under node for ${options.frames} frames`);
    const smoke = path.join(ENGINE_ROOT, 'scripts', 'web-package-smoke.mjs');
    // The size and speed profiles add .br/.gz copies, which the smoke test checks only when told to expect them
    const precompressed = fs.existsSync(path.join(packageDir, 'index.wasm.br')) ? ['--precompressed'] : [];
    const code = await runProcess(process.execPath, [smoke, packageDir, String(options.frames), '320x180', ...precompressed], { env: ctx.env, cwd: ENGINE_ROOT, reporter });
    if (code !== 0) throw new BuildError(`The web package smoke run failed (exit code ${code})`);
    return { ok: true, output: packageDir };
  }
  const { url } = await serveFolder(packageDir, options.port ?? 8080);
  reporter.step('serve', `Serving ${packageDir}; open ${url} in a browser, Ctrl+C to stop`);
  reporter.result({ ok: true, output: packageDir, url, serving: true });
  await new Promise(() => {});
  return null;
}

/**
 * n2build plugins: each listed plugin with a CMakeLists.txt is built as a package would build it, then copied into the
 * project's bin folder. One without sources keeps the library it brought. The files either needs are put beside it
 */
async function plugins(descriptor, options, ctx, reporter) {
  const projectDir = path.resolve(options.project);
  const project = readProject(projectDir, descriptor.name);
  const config = resolveConfig(options, project.settings);
  const listed = pluginList(project);
  if (listed.length === 0) {
    reporter.log('stdout', 'The project lists no native plugins (build.plugins): nothing to build');
    return { ok: true, output: projectDir, plugins: [] };
  }
  if (pluginMode(descriptor) !== 'libraries' || !descriptor.hostSystems.includes(ctx.platform)) {
    throw new BuildError(`n2build plugins builds the libraries a desktop target loads from the project's plugins folder, on this machine; `
      + `the ${descriptor.name} target ${pluginMode(descriptor) === 'libraries' ? 'is not built here' : 'takes its plugins as part of the game\'s build'}`);
  }
  requirePluginPlatform(descriptor, listed);
  const names = pluginsForTarget({ projectDir, descriptor, names: listed, reporter });
  requirePluginConsent(names, options);
  refuseInterrupted(projectDir, names);
  settingsForPlugins({ projectDir, descriptor, project, names, reporter, complete: false });
  const toolchains = checkedToolchains(descriptor, ctx);
  const report = doctorReport(descriptor, toolchains, ctx.platform);
  if (!report.ok || options.json) reporter.doctor(report);
  if (!report.ok && !options.dryRun) {
    throw new BuildError(`This machine cannot build for the ${descriptor.name} target yet (see above, or run n2build doctor --target ${descriptor.name})`);
  }
  const jobs = options.jobs ?? os.availableParallelism();
  // The target's own build tree, so a later n2build build finds these plugins built
  const plan = planBuild({ engineRoot: ENGINE_ROOT, projectDir, descriptor, config, modules: project.modules, present: toolchains.present,
    toolchainFile: toolchains.toolchainFile ?? null, buildRoot: options.buildDir ? path.resolve(options.buildDir) : null, jobs, gameName: project.name });
  const planned = planPlugins({ engineRoot: ENGINE_ROOT, projectDir, descriptor, names, config, options: plan.options, treeDir: plan.treeDir,
    toolchainFile: descriptor.cmake.toolchainFile ? privatePath(descriptor, descriptor.cmake.toolchainFile) : null, jobs });
  const { folder } = pluginPlatform(descriptor);
  // A prebuilt library is in its place already, but not the files its manifest lists
  const toInstall = planned.filter((plugin) => plugin.kind === 'build' || plugin.runtime.length > 0);
  for (const plugin of planned) {
    if (plugin.kind === 'prebuilt') reporter.log('stdout', `Plugin ${plugin.name}: no CMakeLists.txt, so ${plugin.library} is used as it is`);
    else if (options.dryRun) reporter.log('stdout', `plugin ${plugin.name}: cmake ${plugin.configureArgs.join(' ')} -> plugins/${plugin.name}/bin/${folder}/${plugin.file}`);
  }
  if (options.dryRun) return { ok: report.ok, dryRun: true, output: projectDir, ...(report.ok ? {} : { error: 'Not ready (see the doctor report)' }) };
  const cmake = findOnPath('cmake', toolchains.env, ctx) ?? 'cmake';
  const written = [];
  // One at a time, so that what was built is in place when a later one fails
  for (const plugin of toInstall) {
    const [library] = await buildPlugins({ plans: [plugin], cmake, env: toolchains.env, reporter, projectDir });
    // The files first: the library is loaded with what lies beside it
    for (const { file, source } of [...library.runtime, ...(plugin.kind === 'build' ? [library] : [])]) {
      if (path.dirname(source) === path.join(projectDir, 'plugins', plugin.name, 'bin', folder)) continue; // there already
      const target = installPlugin({ projectDir, name: plugin.name, folder, file, source });
      reporter.log('stdout', `Plugin ${plugin.name}: ${target}`);
      written.push(target);
    }
  }
  return { ok: true, output: projectDir, plugins: written };
}

/** n2build plugins add, remove and list: the project's plugins from elsewhere (docs/scripting-lua.html#native-plugins-add) */
async function pluginStore(options, ctx, reporter) {
  try {
    return await changePlugins(options, ctx, reporter);
  } catch (error) {
    // A full disk or a folder that can't be written: an answer, not a crash
    if (typeof error.syscall === 'string' || typeof error.code === 'string') throw new BuildError(`The project's plugins could not be read or written: ${error.message}`);
    throw error;
  }
}

async function changePlugins(options, ctx, reporter) {
  const projectDir = path.resolve(options.project);
  const repository = options.repository ?? (ctx.env.N2BUILD_PLUGIN_REPOSITORY || undefined); // undefined: PLUGIN_REPOSITORY
  if (options.action === 'list') {
    const plugins = options.available ? await availablePlugins({ repository, ctx }) : listPlugins({ projectDir });
    for (const plugin of plugins) {
      reporter.log('stdout', options.available ? `${plugin.name} ${plugin.latest ?? ''}: ${plugin.description ?? ''} (${plugin.licence ?? 'no licence named'}; ${plugin.platforms?.join(', ') ?? 'every target'})`
        : `${plugin.name}${plugin.version ? ` ${plugin.version} from ${plugin.source}` : ''}: ${{ 'as-added': 'as it was added', changed: 'changed since it was added', missing: 'its folder is missing', interrupted: 'a change of it was cut off: add it again, or remove it',
          'by-hand': 'not added by n2build' }[plugin.state]}${plugin.listed ? '' : ' (not in build.plugins)'}`);
    }
    if (plugins.length === 0) reporter.log('stdout', options.available ? 'The repository has no plugins' : 'The project has no native plugins');
    return { ok: true, plugins };
  }
  if (options.action === 'remove') {
    const { name, version } = removePlugin({ projectDir, name: options.plugin, force: options.force, keepProjectFile: options.keepProjectFile });
    reporter.log('stdout', `Removed the plugin ${name} ${version} from the project`);
    return { ok: true, plugin: name };
  }
  const header = fs.readFileSync(path.join(ENGINE_ROOT, 'plugins', 'include', 'n2plugin.h'), 'utf8');
  const added = await addPlugin({ projectDir, source: options.plugin, options: { ...options, repository }, ctx, engineAbi: Number(/#define N2_PLUGIN_ABI (\d+)/.exec(header)[1]) });
  reporter.log('stdout', added.unchanged ? `The plugin ${added.name} ${added.version} is in the project already`
    : `${added.updatedFrom ? `${options.dryRun ? 'Would update' : 'Updated'} ${added.name} from ${added.updatedFrom} to` : `${options.dryRun ? 'Would add' : 'Added'} ${added.name}`} ${added.version} (commit ${added.commit}, ${added.licence ? `licence ${added.licence}` : 'no licence named'}) in plugins/${added.name}${added.replaces ? `, in place of version ${added.replaces.version} from ${added.replaces.source}${added.replaces.folder ? `, folder ${added.replaces.folder}` : ''}` : ''}`);
  for (const [key, { description, platforms, optional }] of Object.entries(added.settings)) {
    reporter.log('stdout', `Setting ${optional ? '(optional) ' : ''}build.pluginSettings.${added.name}.${key}${platforms ? ` (${platforms.join(', ')})` : ''}${description ? `: ${description}` : ''}`);
  }
  for (const library of added.libraries) reporter.log('stdout', `Brings the library ${library} (android)`);
  if (options.dryRun) return { ok: true, dryRun: true, plugin: added.name, ...added };
  reporter.log('stdout', `Nothing was built. Read plugins/${added.name} before you build it: a plugin's code runs with full rights, when it is built and with the game`);
  return { ok: true, plugin: added.name, version: added.version, commit: added.commit };
}

/** n2build profile: only the result goes to stdout; the build's and the game's lines go to stderr */
async function profile(options, ctx) {
  const say = (line) => (ctx.err ?? ((text) => process.stderr.write(`${text}\n`)))(line);
  const print = ctx.out ?? ((text) => process.stdout.write(`${text}\n`));
  try {
    if (options.action === 'report') return reportCapture(options, print, say);
    if (options.action === 'compare') return compareCaptures(options, print, say);
    const reporter = new Reporter({ out: say, err: say });
    const target = options.target ?? HOST_TARGETS[ctx.platform];
    const descriptors = loadDescriptors(ENGINE_ROOT, extraTargetFolders(options, ctx.env, ctx.platform));
    const descriptor = target && findTarget(descriptors, target);
    if (descriptor?.run?.kind !== 'executable') throw new BuildError('n2build profile runs a desktop target on this machine: windows, linux or macos');
    return await profileGame({
      options, print, say, reporter, env: ctx.env, run: ctx.runGame ?? runProcess,
      build: async (outDir) => {
        if (options.noBuild) {
          requirePluginConsent(pluginList(readProject(path.resolve(options.project), descriptor.name)), options);
        } else {
          await build(descriptor, { ...options, out: outDir, pack: options.pack, archive: undefined, json: false, profiler: true }, ctx, reporter);
        }
        const marker = readMarker(outDir);
        if (marker.target !== descriptor.name) throw new BuildError(`${outDir} holds a ${marker.target} package, not ${descriptor.name}`);
        if (Array.isArray(marker.plugins)) requirePluginConsent(marker.plugins.map(String), options, 'package');
        return path.join(outDir, marker.entry);
      },
    });
  } catch (error) {
    if (!(error instanceof BuildError)) throw error;
    if (options.json) print(JSON.stringify({ ok: false, error: error.message }));
    say(`n2build: ${error.message}`);
    return error.exitCode ?? 1;
  }
}

export async function main(argv, { ctx = systemProbe(), reporter } = {}) {
  let parsed;
  try {
    parsed = parseArguments(argv);
  } catch (error) {
    if (!(error instanceof UsageError)) throw error;
    const r = reporter ?? new Reporter({ json: argv.includes('--json') });
    r.result({ ok: false, error: `${error.message}\n${USAGE}` });
    return 2;
  }
  const { command, options } = parsed;
  if (command === 'profile' && !options.help) return profile(options, ctx);
  const r = reporter ?? new Reporter({ json: Boolean(options.json) });
  if (command === 'help' || options.help) {
    r.out(USAGE);
    return 0;
  }
  try {
    const descriptors = loadDescriptors(ENGINE_ROOT, extraTargetFolders(options, ctx.env, ctx.platform));
    if (command === 'list') {
      r.targets([...descriptors.values()].map((d) => ({
        name: d.name, displayName: d.displayName, hostSystems: d.hostSystems, buildableHere: d.hostSystems.includes(ctx.platform) || buildsRemotely(d, ctx.platform),
        ...(buildsRemotely(d, ctx.platform) ? { remote: d.remote.kind } : {}), source: d.source,
      })));
      r.result({ ok: true });
      return 0;
    }
    if (command === 'apple-workflow') {
      const state = gitState(path.resolve(options.project), (args) => ctx.run('git', args, { env: ctx.env }));
      const file = path.join(state.root, '.github', 'workflows', 'n2build-apple.yml');
      if (fs.existsSync(file) && !fs.readFileSync(file, 'utf8').startsWith('# Written by n2build apple-workflow')) {
        throw new BuildError(`${file} exists and was not written by n2build; move it away first`);
      }
      fs.mkdirSync(path.dirname(file), { recursive: true });
      fs.writeFileSync(file, workflowTemplate());
      r.result({ ok: true, output: file, next: 'Commit and push it; then build --target ios or macos' });
      return 0;
    }
    if (options.action) {
      r.result(await pluginStore(options, ctx, r));
      return 0;
    }
    const targetName = options.target ?? HOST_TARGETS[ctx.platform];
    if (!targetName) throw new BuildError(`There is no desktop target for this system (${ctx.platform}): name one with --target`);
    let descriptor = findTarget(descriptors, targetName);
    if (options.ipa) {
      if (descriptor.package.kind !== 'ios') throw new BuildError(`--ipa is for the ios target, not ${descriptor.name}`);
      descriptor = deviceDescriptor(descriptor);
    }
    if (command === 'doctor') {
      let physicsProblem;
      if (options.project) physicsProblem = checkPhysics(readProject(path.resolve(options.project), descriptor.name).modules, descriptor);
      const report = doctorReport(descriptor, checkedToolchains(descriptor, ctx), ctx.platform, physicsProblem);
      r.doctor(report);
      r.result({ ok: report.ok, ...(report.ok ? {} : { error: `Not ready to build ${descriptor.name}` }) });
      return report.ok ? 0 : 1;
    }
    const result = command === 'build' ? await build(descriptor, options, ctx, r)
      : command === 'cook' ? await cook(descriptor, options, ctx, r)
        : command === 'plugins' ? await plugins(descriptor, options, ctx, r)
          : await run(descriptor, options, ctx, r);
    if (result) r.result(result);
    return result && !result.ok ? 1 : 0;
  } catch (error) {
    if (!(error instanceof BuildError)) throw error;
    r.result({ ok: false, error: error.message });
    return 1;
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(path.resolve(process.argv[1])).href) {
  process.exitCode = await main(process.argv.slice(2));
}
