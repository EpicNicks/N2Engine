// n2build profile (docs/profiler.html): runs a game with the profiler's recorder, and reads captures. What a capture means is
// lib/profile-analysis.mjs, which the editor and the MCP bridge use too; this file is the command line around it.
import fs from 'node:fs';
import path from 'node:path';

import { safeName } from './build.mjs';
import { CaptureError, SORTS, compare, frameIndex, frameTree, readCapture, report, traceEvents } from './profile-analysis.mjs';
import { BuildError } from './report.mjs';

/** What follows `profile`, and how many captures it takes */
export const PROFILE_ACTIONS = { report: 1, compare: 2 };
export const PROFILE_VALUE_OPTIONS = new Set(['--scene', '--warmup', '--slower-than', '--runs', '--fps', '--renderer', '--level', '--memory', '--limit', '--sort', '--script', '--frame', '--trace', '--fail-over', '--input']);
export const PROFILE_FLAG_OPTIONS = new Set(['--headless', '--real-time', '--keep-frame-limits']);
export const CAPTURE_EXTENSION = '.n2prof';

/** The game did not run, or did not finish its recording */
export const EXIT_GAME_FAILED = 3;
/** compare --fail-over: something got slower by more */
export const EXIT_OVER = 4;

const DEFAULTS = { frames: 600, warmup: 60, fps: 60, runs: 1, limit: 20 };

export const PROFILE_USAGE = `  profile --project DIR [--scene res://FILE] [--frames N] [--warmup N] [--runs N] [--input FILE] [--out FILE] [--json]
         runs the game with the profiler and says which scripts, systems and parts of the engine are slow.
         ${DEFAULTS.frames} frames after ${DEFAULTS.warmup} of warm-up, each 1/${DEFAULTS.fps} s of game time (--fps N, or --real-time), in the game's window
         with the project's renderer (--renderer R; --headless draws with the software renderer, for a machine
         without a display). --seconds N records for a time, --slower-than MS until a frame is that slow.
         --input FILE gives the game keys and mouse from a file (docs/profiler.html#input).
         --level functions also samples which Lua functions the time goes to; --level summary, --memory MB,
         --keep-frame-limits, --no-build (the package of the last run),
         and the options of build. The capture is kept in DIR/.n2/profile, or where --out says
  profile report CAPTURE [--sort ${Object.keys(SORTS).join('|')}] [--limit N] [--script res://FILE] [--frame N] [--trace OUT] [--json]
         --frame N: that frame as a tree; --trace OUT: a file for Perfetto (ui.perfetto.dev)
  profile compare BEFORE AFTER [--fail-over PERCENT] [--limit N] [--json]
         each a capture, or a folder of them (--runs): exit code 4 when something got slower by more than PERCENT`;

/** What is wrong with the options, or null; numbers are converted in place */
export function checkProfileOptions(options) {
  const number = (key, flag, least, most, whole = true) => {
    if (options[key] === undefined) return null;
    const value = Number(options[key]);
    if (String(options[key]).trim() === '' || !(value >= least && value <= most) || (whole && !Number.isInteger(value))) {
      return `${flag} needs a ${whole ? 'whole ' : ''}number from ${least} to ${most}`;
    }
    options[key] = value;
    return null;
  };
  const problem = number('warmup', '--warmup', 0, 1000000) ?? number('slowerThan', '--slower-than', 0.001, 60000, false) ?? number('runs', '--runs', 1, 100)
    ?? number('fps', '--fps', 1, 1000) ?? number('memory', '--memory', 1, 4096) ?? number('limit', '--limit', 1, 100000) ?? number('frame', '--frame', 0, 2 ** 32 - 1)
    ?? number('failOver', '--fail-over', 0, 1000000, false);
  if (problem) return problem;
  if (options.sort !== undefined && !Object.hasOwn(SORTS, options.sort)) return `--sort is one of ${Object.keys(SORTS).join(', ')}`;
  const only = (keys, where) => {
    const key = keys.find((name) => options[name] !== undefined);
    return key ? `--${key.replace(/[A-Z]/g, (c) => `-${c.toLowerCase()}`)} is for ${where}` : null;
  };
  const running = ['scene', 'warmup', 'slowerThan', 'runs', 'fps', 'renderer', 'level', 'memory', 'headless', 'realTime', 'keepFrameLimits', 'frames', 'seconds', 'project', 'target', 'out', 'noBuild', 'input'];
  if (options.action) {
    const wanted = PROFILE_ACTIONS[options.action];
    if (options.files.length !== wanted) return options.action === 'report' ? 'profile report needs one capture file' : 'profile compare needs two captures: BEFORE and AFTER';
    return only(running, 'n2build profile --project') ?? (options.action === 'report' ? only(['failOver'], 'profile compare') : only(['frame', 'trace', 'sort', 'script'], 'profile report'));
  }
  if (!options.project) return 'profile needs --project (or: profile report FILE, profile compare BEFORE AFTER)';
  if (options.dryRun) return 'profile takes no --dry-run, since it starts the game';
  if (options.config !== undefined) return 'profile makes a Release player of its own, with the recorder in it: it takes no --config';
  if (options.scene !== undefined && !/^res:\/\/.+\.scene$/.test(options.scene)) return '--scene needs a scene file of the project, such as res://scenes/level2.scene';
  if (options.realTime && options.fps !== undefined) return '--fps sets the fixed step, and --real-time turns it off';
  if (options.level !== undefined && !['summary', 'detailed', 'functions'].includes(options.level)) return '--level is summary, detailed or functions';
  if (options.headless && options.renderer !== undefined && options.renderer !== 'software') return '--headless draws with the software renderer only';
  if (options.renderer !== undefined && !['opengl', 'vulkan', 'software'].includes(options.renderer)) return '--renderer is opengl, vulkan or software';
  return only(['failOver'], 'profile compare') ?? only(['trace', 'frame'], 'profile report');
}

/** The player's arguments for one run */
export function playerArguments(options, file) {
  const args = ['--console-log', '--profile', file, '--warmup', String(options.warmup ?? DEFAULTS.warmup)];
  // A limit always: a game that nothing ends would record until its memory is full
  if (options.frames !== undefined || (options.seconds === undefined && options.slowerThan === undefined)) args.push('--frames', String(options.frames ?? DEFAULTS.frames));
  if (options.seconds !== undefined) args.push('--profile-seconds', String(options.seconds));
  if (options.slowerThan !== undefined) args.push('--profile-slower-than', String(options.slowerThan));
  if (!options.realTime) args.push('--fixed-fps', String(options.fps ?? DEFAULTS.fps));
  if (options.scene) args.push('--scene', options.scene);
  if (options.input) args.push('--input', path.resolve(options.input));
  if (options.headless) args.push('--headless');
  if (options.renderer) args.push('--renderer', options.renderer);
  if (options.level) args.push('--profile-level', options.level);
  if (options.memory) args.push('--profile-memory', String(options.memory));
  if (options.keepFrameLimits) args.push('--keep-frame-limits');
  return args;
}

function stamp(now) {
  return now.toISOString().replace(/[-:]/g, '').replace('T', '-').slice(0, 15);
}

/**
 * Runs the game `--runs` times and prints the report of the first capture (and how the runs differ). `build(outDir)` makes
 * the package and gives its executable; `run` is lib/build.mjs's runProcess.
 */
export async function profileGame({ options, print, say, reporter, env, run, build, now = new Date() }) {
  const projectDir = path.resolve(options.project);
  const runs = options.runs ?? DEFAULTS.runs;
  const name = options.scene ? path.posix.basename(options.scene, '.scene') : 'profile';
  const base = options.out ? path.resolve(options.out) : path.join(projectDir, '.n2', 'profile', `${safeName(name)}-${stamp(now)}${runs > 1 ? '' : CAPTURE_EXTENSION}`);
  // With --runs, a folder of captures: what compare takes
  const files = runs > 1 ? Array.from({ length: runs }, (_, i) => path.join(base, `run-${i + 1}${CAPTURE_EXTENSION}`)) : [base];
  if (runs > 1 && fs.existsSync(base) && (!fs.statSync(base).isDirectory() || fs.readdirSync(base).length > 0)) {
    throw new BuildError(`${base} exists: with --runs, --out names a new folder for the captures`);
  }
  if (options.input !== undefined && !fs.existsSync(options.input)) throw new BuildError(`--input: ${options.input} does not exist`);
  const executable = await build(path.join(projectDir, '.n2', 'out', 'profile'));
  fs.mkdirSync(path.dirname(files[0]), { recursive: true });
  for (const [i, file] of files.entries()) {
    reporter.step('profile', `Running the game${runs > 1 ? ` (${i + 1} of ${runs})` : ''}`);
    fs.rmSync(file, { force: true });
    const code = await run(executable, playerArguments(options, file), { env, cwd: path.dirname(executable), reporter });
    if (code !== 0 || !fs.existsSync(file)) {
      const hint = options.headless ? '' : '. On a machine without a display or a GPU, add --headless';
      const error = new BuildError(`The game failed while it was profiled (exit code ${code}; its log is above)${hint}`);
      error.exitCode = EXIT_GAME_FAILED;
      throw error;
    }
  }
  const captures = files.map(load);
  const result = analyse(() => report(captures[0], reportOptions(options)));
  const averages = captures.map((capture) => capture.frames.reduce((sum, frame) => sum + frame.workMs, 0) / capture.frames.length);
  const kept = { capture: runs > 1 ? base : files[0], ...(runs > 1 ? { runs: averages.map((workMs) => ({ workMs: Math.round(workMs * 10000) / 10000 })) } : {}) };
  if (options.json) print(JSON.stringify({ ok: true, ...kept, ...result }));
  else print(`${reportText(result)}\n${runs > 1 ? `\nRuns: ${averages.map((ms) => `${ms.toFixed(2)} ms`).join(', ')} a frame; the report is of the first\n` : ''}\nCapture: ${kept.capture}`);
  void say;
  return 0;
}

function reportOptions(options) {
  return { limit: options.limit ?? DEFAULTS.limit, sort: options.sort ?? 'self', script: options.script ?? null };
}

function analyse(work) {
  try {
    return work();
  } catch (error) {
    if (error instanceof CaptureError) throw new BuildError(error.message);
    throw error;
  }
}

function load(file) {
  let bytes;
  try {
    bytes = fs.readFileSync(file);
  } catch (error) {
    throw new BuildError(`${file} could not be read (${error.code ?? error.message})`);
  }
  return analyse(() => {
    try {
      return readCapture(bytes);
    } catch (error) {
      if (error instanceof CaptureError) error.message = `${file}: ${error.message}`;
      throw error;
    }
  });
}

/** One capture, or each of a folder's */
function loadSide(name) {
  if (!fs.existsSync(name) || !fs.statSync(name).isDirectory()) return [load(name)];
  const files = fs.readdirSync(name).filter((file) => file.endsWith(CAPTURE_EXTENSION)).sort();
  if (!files.length) throw new BuildError(`${name} holds no captures (${CAPTURE_EXTENSION})`);
  return files.map((file) => load(path.join(name, file)));
}

export function reportCapture(options, print, say) {
  const capture = load(options.files[0]);
  if (options.trace !== undefined) {
    const out = path.resolve(options.trace);
    const handle = fs.openSync(out, 'w');
    try {
      for (const text of traceEvents(capture)) fs.writeSync(handle, text);
    } finally {
      fs.closeSync(handle);
    }
    say(`Trace: ${out} (open it in ui.perfetto.dev)`);
  }
  if (options.frame !== undefined) {
    const index = frameIndex(capture, options.frame);
    if (index < 0) throw new BuildError(`The capture has no frame ${options.frame}: it holds ${capture.frames[0]?.number} to ${capture.frames[capture.frames.length - 1]?.number}`);
    const tree = frameTree(capture, index);
    print(options.json ? JSON.stringify({ ok: true, schema: 'n2.profile.frame', version: 1, ...tree }) : treeText(tree));
    return 0;
  }
  const result = analyse(() => report(capture, reportOptions(options)));
  print(options.json ? JSON.stringify({ ok: true, ...result }) : reportText(result));
  return 0;
}

export function compareCaptures(options, print) {
  const [before, after] = options.files.map(loadSide);
  const result = analyse(() => compare(before, after, { limit: options.limit ?? DEFAULTS.limit, failOver: options.failOver ?? null }));
  const over = result.failed.length > 0;
  print(options.json ? JSON.stringify({ ok: !over, ...result }) : compareText(result));
  return over ? EXIT_OVER : 0;
}

// ---- text ----

/** Text of a capture is untrusted: control characters could drive the terminal */
function clean(text) {
  return String(text ?? '').replace(/[\u0000-\u001f\u007f-\u009f\u2028\u2029]/g, '?');
}
function cut(text, width) {
  const line = clean(text);
  return line.length > width ? `${line.slice(0, width - 1)}…` : line.padEnd(width);
}
const ms = (value) => (value >= 100 ? value.toFixed(1) : value.toFixed(3)).padStart(9);

export function reportText(result) {
  const { frames, bottleneck } = result;
  const lines = [];
  const where = [result.game?.name, result.game?.scene, result.renderer?.name, result.renderer?.device, `${result.engine?.build} ${result.engine?.platform}`].filter(Boolean).map(clean);
  lines.push(where.join(' · '));
  lines.push(`${frames.count} frames (${frames.first} to ${frames.last}), work per frame: average ${frames.workMs.avg.toFixed(2)} ms, median ${frames.workMs.p50.toFixed(2)}, 95 % ${frames.workMs.p95.toFixed(2)}, 99 % ${frames.workMs.p99.toFixed(2)}, longest ${frames.workMs.max.toFixed(2)}`);
  lines.push(`Bound by: ${bottleneck.bound === 'cpu' || bottleneck.bound === 'gpu' ? bottleneck.bound.toUpperCase() : bottleneck.bound} (CPU ${bottleneck.cpuMs.toFixed(2)} ms, ${bottleneck.gpuMs === null ? 'GPU not timed' : `GPU ${bottleneck.gpuMs.toFixed(2)} ms`}). ${bottleneck.why}`);
  lines.push('', `${'  self ms'} ${' total ms'} ${'    calls'} ${'  max ms'}  ${'scope'.padEnd(40)} where`, '  (per frame; max: the most in one frame)');
  for (const scope of result.scopes) {
    const place = scope.source ?? (scope.thread === 'main' ? scope.category : `${scope.category}, ${scope.thread}`);
    lines.push(`${ms(scope.selfMs)} ${ms(scope.totalMs)} ${scope.callsPerFrame.toFixed(1).padStart(9)} ${ms(scope.maxFrameMs)}  ${cut(scope.name, 40)} ${clean(place)}`);
  }
  if (result.scopesInAll > result.scopes.length) lines.push(`  ... and ${result.scopesInAll - result.scopes.length} more (--limit)`);
  if (result.functions?.length) {
    lines.push('', 'Lua functions (sampled; self ms per frame, share of the callback, where most of it is):');
    for (const row of result.functions) {
      const place = `${row.source}:${row.line}`;
      lines.push(`${ms(row.selfMs)} ${`${(100 * row.share).toFixed(0)} %`.padStart(6)}  ${cut(row.name, 28)} ${cut(place, 40)} ${row.hotLine ? `line ${row.hotLine} (${(100 * row.hotLineShare).toFixed(0)} %)` : ''}  in ${clean(row.callback)}`);
    }
  }
  if (result.worstFrames.length) {
    lines.push('', 'Longest frames:');
    for (const frame of result.worstFrames) {
      const why = frame.different.map((row) => `${clean(row.name)} +${row.extraMs.toFixed(2)} ms`).join(', ');
      lines.push(`  frame ${frame.frame}: ${frame.workMs.toFixed(2)} ms (${frame.timesAverage.toFixed(1)}x the average)${why ? `: ${why}` : ''}`);
    }
  }
  if (result.loading.length) {
    lines.push('', 'Before the first frame:');
    for (const row of result.loading) lines.push(`${ms(row.selfMs)}  ${clean(row.name)}${row.source ? ` ${clean(row.source)}` : ''}`);
  }
  if (result.counters.length) {
    lines.push('', 'Counters (average, least, most):');
    for (const counter of result.counters) lines.push(`  ${cut(counter.name, 30)} ${counter.avg}, ${counter.min}, ${counter.max}`);
  }
  if (result.warnings.length) lines.push('', ...result.warnings.map((text) => `warning: ${clean(text)}`));
  return lines.join('\n');
}

export function treeText(result) {
  const lines = [`Frame ${result.frame}: ${result.workMs.toFixed(3)} ms`, ' total ms   self ms     calls'];
  const walk = (node, depth) => {
    lines.push(`${ms(node.totalMs)} ${ms(node.selfMs)} ${String(node.calls).padStart(9)}  ${'  '.repeat(depth)}${clean(node.name)}${node.source ? `  ${clean(node.source)}` : ''}`);
    for (const child of node.children) walk(child, depth + 1);
  };
  walk(result.tree, 0);
  if (result.leftOut) lines.push(`  (${result.leftOut} shorter ones left out)`);
  return lines.join('\n');
}

export function compareText(result) {
  const { frame } = result;
  const signed = (value) => `${value > 0 ? '+' : ''}${value.toFixed(3)}`;
  const percent = (value) => (value === null ? 'new' : `${value > 0 ? '+' : ''}${value.toFixed(1)} %`);
  const lines = [`Work per frame: ${frame.beforeMs.toFixed(3)} ms before, ${frame.afterMs.toFixed(3)} ms after: ${signed(frame.changeMs)} ms (${percent(frame.changePercent)}), ${frame.significant ? (frame.changeMs < 0 ? 'faster' : 'slower') : 'within the noise'} (noise ${frame.noiseMs.toFixed(3)} ms)`];
  lines.push('', 'before ms  after ms    change ms   change    scope (self time per frame)');
  for (const row of result.scopes) {
    lines.push(`${ms(row.self.beforeMs)} ${ms(row.self.afterMs)} ${signed(row.self.changeMs).padStart(12)} ${percent(row.self.changePercent).padStart(9)}  ${row.self.significant ? ' ' : '~'} ${clean(row.name)}${row.source ? `  ${clean(row.source)}` : ''}`);
  }
  if (result.scopesInAll > result.scopes.length) lines.push(`  ... and ${result.scopesInAll - result.scopes.length} more (--limit)`);
  lines.push('  ~: within the noise');
  if (result.failOver !== null) {
    lines.push('', result.failed.length ? `Slower by more than ${result.failOver} %: ${result.failed.map((row) => `${clean(row.name)} (${percent(row.changePercent)})`).join(', ')}` : `Nothing got slower by more than ${result.failOver} %`);
  }
  if (result.warnings.length) lines.push('', ...result.warnings.map((text) => `warning: ${clean(text)}`));
  return lines.join('\n');
}
