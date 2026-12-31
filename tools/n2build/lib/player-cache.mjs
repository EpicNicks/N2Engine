// The player cache (orchestrator/proposals/player-cache.md; docs/build-targets.html#player-cache): a compiled desktop player,
// kept once per machine under a key made of everything that decides its bytes, so that another project, or a later build of
// the same one, with the same inputs is packaged from it instead of compiling the engine again.
//
//   engineState     the engine checkout's commit and local changes, or null when it is not a git checkout
//   playerKey       the key: target, configuration, CMake options, module list, strict FP, descriptor, engine, icon
//   playerCacheDir  where the cache lives on this machine
//   findPlayer      an entry that is whole, or null
//   storePlayer     an entry from a build tree's player folder, written aside and renamed into place
//   prunePlayers    the least recently used entries beyond the limit, removed
import { spawnSync } from 'node:child_process';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

import { BuildError } from './report.mjs';

/** Bumped when what an entry holds, or what the key covers, changes: old entries are then never found */
export const PLAYER_CACHE_FORMAT = 1;
export const PLAYER_MANIFEST = 'player.json';
/** Entries kept after a store; a Windows entry with PhysX's GPU library is about 450 MB */
export const MAX_PLAYER_ENTRIES = 4;

/** An entry's folder name (playerKey), and a store's staging folder (storePlayer) */
const KEY_NAME = /^[a-z][a-z0-9-]*-[a-z][a-z0-9-]*-[0-9a-f]{16}$/;
const STAGING_NAME = /^\.staging-[a-z][a-z0-9-]*-[0-9a-f]{16}-/;

const sha256 = (data) => crypto.createHash('sha256').update(data).digest('hex');

/** Untracked files a build could read: sources, headers, CMake files, shaders, resources. Logs and notes left in the checkout are not */
const SOURCE_EXTENSIONS = new Set(['.c', '.cc', '.cpp', '.cxx', '.h', '.hh', '.hpp', '.hxx', '.inl', '.ipp', '.m', '.mm', '.cmake', '.in', '.rc',
  '.def', '.s', '.asm', '.glsl', '.vert', '.frag', '.comp', '.geom', '.tesc', '.tese', '.wgsl', '.hlsl', '.spv', '.lua']);
export function buildReads(name) {
  const base = name.split('/').pop();
  return base === 'CMakeLists.txt' || SOURCE_EXTENSIONS.has(path.extname(base).toLowerCase());
}

/**
 * The engine's source state: {commit, changes}. changes is null for a clean checkout, else a hash of the tracked changes
 * (git diff HEAD) and of the names, sizes and modification times of the untracked, not ignored, files a build could read
 * (buildReads). null when the engine is
 * not a git checkout (or git is missing): then nothing tells one engine version from another, and the cache is not used.
 * git: (args) => {status, stdout} (stdout a Buffer), for tests.
 */
export function engineState(engineRoot, git = (args) => spawnSync('git', ['-C', engineRoot, ...args], { windowsHide: true, maxBuffer: 1 << 30 })) {
  const head = git(['rev-parse', 'HEAD']);
  if (!head || head.status !== 0) return null;
  const commit = head.stdout.toString().trim();
  const diff = git(['diff', 'HEAD', '--binary', '--no-color', '--no-ext-diff']);
  const others = git(['ls-files', '--others', '--exclude-standard', '-z']);
  if (!diff || diff.status !== 0 || !others || others.status !== 0) return null;
  const untracked = others.stdout.toString().split('\0').filter(Boolean).filter(buildReads).sort().map((name) => {
    try {
      const stat = fs.statSync(path.join(engineRoot, name));
      return `${name}\t${stat.size}\t${stat.mtimeMs}`;
    } catch {
      return `${name}\t-`;
    }
  });
  if (diff.stdout.length === 0 && untracked.length === 0) return { commit, changes: null };
  return { commit, changes: sha256(Buffer.concat([diff.stdout, Buffer.from(`\0${untracked.join('\n')}`)])).slice(0, 16) };
}

/** A hash of the icon's pixels (what app.rc compiles in), or null */
export function iconHash(image) {
  if (!image) return null;
  return sha256(Buffer.concat([Buffer.from(`${image.width}x${image.height}\0`), Buffer.from(image.rgba)])).slice(0, 16);
}

/**
 * The inputs that decide a desktop player's bytes (proposal section 2), without local paths. options: the CMake options
 * planBuild resolved (configuration, toolchains present, strict FP); modules: the target's module list or null;
 * strictFp and profiler: build.strictFp and build.profiler as the project has them (CMake reads them too); icon: iconHash of the Windows icon, else null.
 */
export function playerInputs({ descriptor, config, options, modules, strictFp, profiler, engine, icon }) {
  return {
    format: PLAYER_CACHE_FORMAT,
    target: descriptor.name,
    config,
    options: Object.fromEntries(Object.entries(options).sort(([a], [b]) => a.localeCompare(b))),
    modules: modules ?? null,
    strictFp: strictFp ?? null,
    ...(profiler === undefined ? {} : { profiler }),
    cmake: descriptor.cmake,
    engine,
    icon: icon ?? null,
  };
}

/** The entry's name: <target>-<config>-<16 hex digits of the inputs' hash> */
export function playerKey(inputs) {
  return `${inputs.target}-${inputs.config}-${sha256(JSON.stringify(inputs)).slice(0, 16)}`;
}

/**
 * Where the cache lives: N2BUILD_PLAYER_CACHE (absolute), else the machine's local cache folder. null when there is none.
 * Windows uses LOCALAPPDATA, not the roaming APPDATA, since entries are large.
 */
export function playerCacheDir(env = process.env, platform = process.platform) {
  if (env.N2BUILD_PLAYER_CACHE && path.isAbsolute(env.N2BUILD_PLAYER_CACHE)) return env.N2BUILD_PLAYER_CACHE;
  if (platform === 'win32') {
    const base = env.LOCALAPPDATA || env.APPDATA;
    return base ? path.join(base, 'N2Engine', 'players') : null;
  }
  if (env.XDG_CACHE_HOME && path.isAbsolute(env.XDG_CACHE_HOME)) return path.join(env.XDG_CACHE_HOME, 'n2engine', 'players');
  const home = env.HOME || os.homedir();
  return home ? path.join(home, '.cache', 'n2engine', 'players') : null;
}

function readManifest(dir) {
  try {
    const manifest = JSON.parse(fs.readFileSync(path.join(dir, PLAYER_MANIFEST), 'utf8'));
    return manifest && typeof manifest === 'object' && Array.isArray(manifest.files) ? manifest : null;
  } catch {
    return null;
  }
}

/**
 * The entry for a key when it is whole: its manifest names the key, and every file it lists is there with its size.
 * Returns {dir, manifest} and, unless touch is false (a dry run), marks it used; or null.
 */
export function findPlayer(root, key, { now = new Date(), touch = true } = {}) {
  if (!root) return null;
  const dir = path.join(root, key);
  const manifest = readManifest(dir);
  if (!manifest || manifest.key !== key || manifest.format !== PLAYER_CACHE_FORMAT) return null;
  for (const file of manifest.files) {
    if (typeof file?.name !== 'string' || path.basename(file.name) !== file.name) return null;
    let stat;
    try {
      stat = fs.statSync(path.join(dir, file.name));
    } catch {
      return null;
    }
    if (!stat.isFile() || stat.size !== file.size) return null;
  }
  if (!touch) return { dir, manifest };
  manifest.usedAt = now.toISOString();
  try {
    fs.writeFileSync(path.join(dir, PLAYER_MANIFEST), `${JSON.stringify(manifest, null, 2)}\n`);
  } catch {
    // A read-only cache still serves its entries; only the pruning order suffers
  }
  return { dir, manifest };
}

/**
 * Stores the player a build produced: the files the list names (the player first) and the list itself, copied from binDir
 * into a folder beside the entry and renamed into place, so a lookup never sees half an entry. Returns the entry's folder.
 */
export function storePlayer({ root, key, inputs, binDir, listName, now = new Date() }) {
  if (!root) throw new BuildError('There is no folder for the player cache on this machine (set N2BUILD_PLAYER_CACHE)');
  const listFile = path.join(binDir, listName);
  const names = fs.readFileSync(listFile, 'utf8').split(/\r?\n/).map((line) => line.trim()).filter(Boolean);
  if (names.length === 0) throw new BuildError(`${listFile} lists no files`);
  fs.mkdirSync(root, { recursive: true });
  const staging = fs.mkdtempSync(path.join(root, `.staging-${key}-`));
  try {
    const files = [];
    for (const name of [...names, listName]) {
      if (path.basename(name) !== name || name === PLAYER_MANIFEST) throw new BuildError(`${listFile}: '${name}' cannot be cached`);
      fs.copyFileSync(path.join(binDir, name), path.join(staging, name));
      files.push({ name, size: fs.statSync(path.join(staging, name)).size });
    }
    const stamp = now.toISOString();
    const manifest = { format: PLAYER_CACHE_FORMAT, key, inputs, list: listName, files, builtAt: stamp, usedAt: stamp };
    fs.writeFileSync(path.join(staging, PLAYER_MANIFEST), `${JSON.stringify(manifest, null, 2)}\n`);
    const dir = path.join(root, key);
    fs.rmSync(dir, { recursive: true, force: true });
    fs.renameSync(staging, dir);
    return dir;
  } catch (error) {
    fs.rmSync(staging, { recursive: true, force: true });
    throw error;
  }
}

/**
 * Removes the least recently used entries beyond `keep`, and staging folders left by a store that was stopped. Only folders
 * that are entries (a manifest naming the folder as its key) are ever removed, since N2BUILD_PLAYER_CACHE can name any
 * folder. Returns the names removed.
 */
export function prunePlayers(root, keep = MAX_PLAYER_ENTRIES) {
  if (!root || !fs.existsSync(root)) return [];
  const removed = [];
  const entries = [];
  for (const entry of fs.readdirSync(root, { withFileTypes: true })) {
    if (!entry.isDirectory()) continue;
    const dir = path.join(root, entry.name);
    if (STAGING_NAME.test(entry.name)) {
      // Only one old enough not to be another build's store in progress
      if (Date.now() - fs.statSync(dir).mtimeMs > 24 * 3600 * 1000) {
        fs.rmSync(dir, { recursive: true, force: true });
        removed.push(entry.name);
      }
      continue;
    }
    const manifest = readManifest(dir);
    if (!KEY_NAME.test(entry.name) || manifest?.key !== entry.name) continue;
    entries.push({ name: entry.name, dir, usedAt: Date.parse(manifest.usedAt ?? '') || 0 });
  }
  entries.sort((a, b) => b.usedAt - a.usedAt || a.name.localeCompare(b.name));
  for (const entry of entries.slice(keep)) {
    fs.rmSync(entry.dir, { recursive: true, force: true });
    removed.push(entry.name);
  }
  return removed;
}
