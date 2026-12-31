import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { test } from 'node:test';

import { ENGINE_ROOT, parseArguments, main } from './n2build.mjs';
import { planBuild } from './lib/build.mjs';
import { loadDescriptors } from './lib/descriptors.mjs';
import { playerInputs, playerKey } from './lib/player-cache.mjs';
import { CaptureError, aggregate, compare, frameScopes, frameTree, readCapture, report, sampledFunctions, traceEvents, visitScopes } from './lib/profile-analysis.mjs';
import { exampleFunctions, exampleGame, makeCapture } from './lib/profile-example.mjs';
import { compareText, playerArguments, profileGame, reportText, treeText } from './lib/profile.mjs';
import { Reporter } from './lib/report.mjs';

const near = (value, expected, by = 0.002) => assert.ok(Math.abs(value - expected) <= by, `${value} is not near ${expected}`);

test('the report names the slow script by file and callback', () => {
  const result = report(readCapture(exampleGame()));
  assert.equal(result.scopes[0].name, 'Slow.lua OnUpdate');
  assert.equal(result.scopes[0].source, 'res://scripts/Slow.lua');
  assert.equal(result.scopes[0].scope, 'OnUpdate');
  near(result.scopes[0].selfMs, 4);
  near(result.scopes[0].totalMs, 4 + 20 / 60);
  near(result.scopes[0].maxFrameMs, 24);
  assert.equal(result.scopes[0].maxFrame, 42);
  assert.deepEqual(result.scopes[0].longestCallObject, { id: 'uuid-slow', name: 'Boss' });
  assert.equal(result.scopes[0].allocatedBytes, 2048);
  assert.equal(result.frames.count, 60);
  near(result.frames.workMs.p50, 6);
  near(result.frames.workMs.max, 26);
  near(result.frames.fps, 62.5, 0.01);
  assert.equal(result.schema, 'n2.profile.report');
  const outer = result.scopes.find((scope) => scope.scope === 'Update components');
  near(outer.totalMs, 4.5 + 20 / 60);
  near(outer.selfMs, 0.4);
  assert.equal(result.scopes.find((scope) => scope.scope === 'Animate').thread, 'threads');
  assert.deepEqual(result.counters, [{ name: 'Draw calls', category: 'render', avg: 129.5, min: 100, max: 159, last: 159 }]);
});

test('the longest frame says what was different in it', () => {
  const [worst] = report(readCapture(exampleGame())).worstFrames;
  assert.equal(worst.frame, 42);
  assert.equal(worst.different[0].name, 'find path');
  near(worst.different[0].selfMs, 20);
});

test('a GPU that was not timed is said, never 0', () => {
  const { bottleneck } = report(readCapture(exampleGame()));
  assert.equal(bottleneck.gpuMs, null);
  assert.equal(bottleneck.certain, false);
  assert.match(bottleneck.why, /not timed/);
  near(bottleneck.waitingMs, 0.5);
});

test('scopes: what an error left open is closed, an end without a begin is skipped, recursion is counted once', () => {
  const names = ['a', 'b', 'c'].map((name) => ({ name, category: 'user' }));
  const capture = readCapture(makeCapture({ names, lanes: [{ name: 'Main thread', kind: 'main', events: [
    ['F', 0, 0, 1], ['E', 0.5, 3], ['B', 1, 1], ['B', 2, 2], ['B', 3, 1], ['E', 4, 1], ['B', 5, 3], ['E', 9, 1], ['X', 0, 0, 5], ['f', 10],
  ] }] }));
  const seen = [];
  visitScopes(capture, capture.lanes[0], (scope) => seen.push([scope.name, scope.totalMs, scope.selfMs, scope.depth, scope.recursive]));
  assert.deepEqual(seen, [[1, 1, 1, 2, true], [3, 4, 4, 2, false], [2, 7, 2, 1, false], [1, 8, 1, 0, false]]);
  const a = aggregate(capture).entries.find((entry) => entry.id === 1);
  assert.equal(a.totalMs, 8);
  assert.equal(a.selfMs, 2);
});

test('a run of components of one type counts its calls', () => {
  const capture = readCapture(makeCapture({ names: [{ name: 'Mover', category: 'component' }], lanes: [{ name: 'Main thread', kind: 'main', events: [
    ['F', 0, 0, 1], ['B', 1, 1], ['X', 0, 0, 250], ['E', 2, 1], ['f', 3]] }] }));
  assert.equal(report(capture).scopes[0].callsPerFrame, 250);
});

test('one frame as scopes and as a tree', () => {
  const capture = readCapture(exampleGame());
  const lanes = frameScopes(capture, 0);
  assert.deepEqual(lanes[0].scopes.map((scope) => [scope.name, scope.depth]), [['Update components', 0], ['Slow.lua OnUpdate', 1], ['Fast.lua OnUpdate', 1], ['Present', 0]]);
  assert.equal(lanes[0].scopes[1].object.name, 'Boss');
  near(lanes[0].scopes[1].beginMs, 0.6);
  assert.equal(lanes[1].scopes.length, 1);
  const { tree } = frameTree(capture, 41);
  assert.equal(tree.children[0].children[0].children[0].name, 'find path');
  assert.match(treeText(frameTree(capture, 41)), /find path/);
});

test('compare: a fixed script is found, noise is not', () => {
  const noisy = (seed) => (i) => 0.3 * Math.sin(i * 7.3 + seed);
  const before = readCapture(exampleGame({ spike: -1, jitter: noisy(1) }));
  const after = readCapture(exampleGame({ spike: -1, slowMs: 0.5, jitter: noisy(2) }));
  const better = compare(before, after, { failOver: 5 });
  assert.equal(better.scopes[0].name, 'Slow.lua OnUpdate');
  near(better.scopes[0].self.changeMs, -3.5, 0.05);
  assert.ok(better.frame.significant && better.frame.changeMs < 0);
  assert.deepEqual(better.failed, []);
  assert.equal(better.noiseFrom, 'frames');
  const worse = compare(after, before, { failOver: 5 });
  assert.deepEqual(worse.failed.map((row) => row.name), ['Frame', 'Slow.lua OnUpdate']);
  const same = compare(before, readCapture(exampleGame({ spike: -1, jitter: noisy(5) })), { failOver: 0 });
  assert.equal(same.frame.significant, false);
  assert.deepEqual(same.failed, []);
  assert.match(compareText(worse), /Slower by more than 5 %: Frame/);
});

test('GPU times belong to the frame that drew them, and frames without them do not lower the average', () => {
  const main = [];
  const gpu = [];
  for (let i = 0; i < 40; i += 1) {
    main.push(['F', i * 10, 0, i + 1], ['B', i * 10 + 0.1, 1], ['E', i * 10 + 2.1, 1], ['f', i * 10 + 3]);
    // Two frames late, and the last ones never arrived; frame 20 drew twice
    if (i >= 36) continue;
    const at = i * 10 + 20;
    gpu.push(['F', at, 0, i + 1], ['B', at, 2], ['B', at, 3], ['E', at + 4, 3], ['B', at + 4, 4], ['E', at + 5, 4], ['E', at + 5, 2], ['f', at + 5]);
    if (i === 19) gpu.push(['F', at + 5, 0, i + 1], ['B', at + 5, 2], ['E', at + 9, 2], ['f', at + 9]);
  }
  const capture = readCapture(makeCapture({
    names: [{ name: 'Update', category: 'frame' }, { name: 'GPU frame', category: 'render' }, { name: 'Opaque pass', category: 'render' }, { name: 'UI pass', category: 'ui' }],
    lanes: [{ name: 'Main', kind: 'main', events: main }, { name: 'GPU', kind: 'gpu', events: gpu }],
  }));
  const result = report(capture);
  assert.equal(result.bottleneck.bound, 'gpu');
  near(result.bottleneck.gpuMs, 5 + 4 / 36);
  const opaque = result.scopes.find((scope) => scope.name === 'Opaque pass');
  assert.equal(opaque.thread, 'gpu');
  near(opaque.selfMs, 4);
  assert.equal(opaque.framesPresent, 36);
  const whole = result.scopes.find((scope) => scope.name === 'GPU frame');
  assert.equal(whole.maxFrame, 20);
  near(whole.maxFrameMs, 9);
  const lane = capture.lanes[1];
  const frames = [];
  visitScopes(capture, lane, (scope) => { if (scope.name === 3) frames.push(scope.frame); });
  assert.deepEqual(frames, [...Array(36).keys()]);
});

test('sampled Lua functions share out the time of their callback', () => {
  const bytes = exampleFunctions();
  const result = report(readCapture(bytes));
  assert.equal(result.scopes[0].name, 'Radar.lua OnUpdate');
  near(result.scopes[0].selfMs, 4);
  assert.equal(result.functions.length, 2);
  const [first, second] = result.functions;
  assert.deepEqual([first.name, first.source, first.line, first.callback, first.hotLine, first.samples], ['near', 'res://scripts/Radar.lua', 20, 'Radar.lua OnUpdate', 21, 120]);
  near(first.selfMs, 3);
  near(first.hotLineShare, 2 / 3);
  near(second.selfMs, 1);
  assert.match(reportText(result), /near .*Radar\.lua:20 .*line 21/);
  assert.equal(report(readCapture(exampleGame())).functions, undefined);
  assert.equal(sampledFunctions(readCapture(bytes), { first: 3, last: 3 })[0].samples, 3);
});

test('a capture of the web player is not called headless, and its GPU times are said to be rounded', () => {
  const recording = { level: 'detailed', frames: 60, endedBy: 'frames', ticksPerSecond: 1e9, clock: 'steady_clock', clockStepNs: 100000, scopeNs: 40, scopeInsideNs: 20, gpu: { timed: true } };
  const warningsFor = (platform) => report(readCapture(exampleGame({ header: { engine: { platform, build: 'Release' }, settings: { headless: true }, recording } }))).warnings.join('\n');
  assert.doesNotMatch(warningsFor('web'), /Headless/);
  assert.match(warningsFor('web'), /round the GPU's times/);
  assert.match(warningsFor('windows'), /Headless/);
  assert.doesNotMatch(warningsFor('windows'), /round the GPU's/);
});

test('a wait inside another wait counts once', () => {
  const main = [];
  for (let i = 0; i < 40; i += 1) {
    const at = i * 20;
    main.push(['F', at, 0, i + 1], ['B', at, 1], ['E', at + 2, 1], ['B', at + 2, 2], ['B', at + 3, 3], ['E', at + 11, 3], ['E', at + 12, 2], ['f', at + 12]);
  }
  const { bottleneck } = report(readCapture(makeCapture({
    names: [{ name: 'Update', category: 'frame' }, { name: 'Present', category: 'render' }, { name: 'Wait for the software renderer', category: 'render' }],
    lanes: [{ name: 'Main', kind: 'main', events: main }],
  })));
  assert.equal(bottleneck.bound, 'renderer');
  near(bottleneck.waitingMs, 10);
  near(bottleneck.cpuMs, 2);
});

test('a GPU that was not timed is told with its reason, never as 0', () => {
  const result = report(readCapture(exampleGame({ header: {
    recording: { level: 'detailed', frames: 60, endedBy: 'frames', ticksPerSecond: 1e9, clock: 'tsc', clockStepNs: 20, scopeNs: 40, scopeInsideNs: 20,
      gpu: { timed: false, reason: 'the software renderer draws on the CPU' } } } })));
  assert.equal(result.bottleneck.gpuMs, null);
  assert.match(result.bottleneck.why, /software renderer draws on the CPU/);
});

test('compare: several runs are judged by how the runs differ', () => {
  const runs = (values) => values.map((slowMs) => readCapture(exampleGame({ spike: -1, slowMs })));
  assert.equal(compare(runs([4, 4.6, 3.5]), runs([4.4, 3.7, 4.5])).frame.significant, false);
  const real = compare(runs([4, 4.05, 3.98]), runs([5, 5.05, 4.98]));
  assert.equal(real.noiseFrom, 'runs');
  assert.ok(real.frame.significant);
});

test('compare: a line number that moved is the same scope, another machine is a warning', () => {
  const one = (line, device) => readCapture(makeCapture({ names: [{ name: 'onClick', category: 'script', source: `res://a.lua:${line}` }],
    lanes: [{ name: 'Main thread', kind: 'main', events: [['F', 0, 0, 1], ['B', 1, 1], ['E', 2, 1], ['f', 3], ['F', 4, 0, 2], ['f', 5]] }],
    header: { renderer: { name: 'OpenGL Renderer', device, width: 1, height: 1 } } }));
  const result = compare(one(3, 'A'), one(9, 'B'));
  assert.equal(result.scopes.length, 1);
  assert.equal(result.scopes[0].status, 'both');
  assert.ok(result.warnings.some((text) => text.includes('GPU differs')));
});

test('captures that are none, damaged or newer are refused with a reason', () => {
  const good = exampleGame({ frames: 3 });
  assert.throws(() => readCapture(new Uint8Array(100)), /not an N2Engine profiler capture/);
  assert.throws(() => readCapture(good.subarray(0, good.length - 16)), /damaged/);
  assert.throws(() => readCapture(good.subarray(0, 40)), /damaged/);
  const newer = good.slice();
  new DataView(newer.buffer).setUint32(8, 2, true);
  assert.throws(() => readCapture(newer), (error) => error instanceof CaptureError && /format 2/.test(error.message));
  // Anywhere in a buffer, as a file read into a pool is
  const moved = new Uint8Array(good.length + 3);
  moved.set(good, 3);
  assert.equal(report(readCapture(moved.subarray(3))).scopes[0].name, report(readCapture(good)).scopes[0].name);
});

test('the trace is JSON that Perfetto opens', () => {
  const trace = JSON.parse([...traceEvents(readCapture(exampleGame({ frames: 3 })))].join(''));
  const slow = trace.traceEvents.filter((event) => event.name === 'Slow.lua OnUpdate');
  assert.equal(slow.length, 3);
  assert.equal(slow[0].ph, 'X');
  near(slow[0].dur, 4000, 1);
  assert.equal(slow[0].args.source, 'res://scripts/Slow.lua');
});

test('text of a capture cannot drive the terminal', () => {
  const capture = readCapture(makeCapture({ names: [{ name: '\u001b[2Jevil', category: 'user' }], lanes: [{ name: 'Main thread', kind: 'main', events: [['F', 0, 0, 1], ['B', 1, 1], ['E', 2, 1], ['f', 3]] }] }));
  assert.ok(!reportText(report(capture)).includes('\u001b'));
});

test('a package has a recorder when it is asked for, and the player cache tells the two apart', () => {
  const descriptor = loadDescriptors(ENGINE_ROOT, []).get('linux');
  const plan = (profiler) => planBuild({ engineRoot: ENGINE_ROOT, projectDir: 'p', descriptor, config: 'release', modules: null, present: new Set(), gameName: 'g', profiler });
  assert.ok(plan(true).configureArgs.includes('-DN2ENGINE_USE_PROFILER=ON'));
  assert.ok(!plan(false).configureArgs.some((arg) => arg.includes('PROFILER')), 'the project decides (cmake/N2EngineModules.cmake)');
  assert.notEqual(plan(true).treeDir, plan(false).treeDir);
  const key = (options, profiler) => playerKey(playerInputs({ descriptor, config: 'release', options, modules: null, profiler, engine: { commit: 'c', changes: null } }));
  assert.equal(new Set([key(plan(true).options), key(plan(false).options), key(plan(false).options, true), key(plan(false).options, false)]).size, 4);
});

test('profile options', () => {
  const usage = (...args) => assert.throws(() => parseArguments(['profile', ...args]), (error) => error.constructor.name === 'UsageError', args.join(' '));
  usage();
  usage('report');
  usage('report', 'a', 'b');
  usage('compare', 'a');
  usage('report', 'a', '--headless');
  usage('compare', 'a', 'b', '--fail-over', 'x');
  usage('--project', 'p', '--scene', 'level2');
  usage('--project', 'p', '--real-time', '--fps', '30');
  usage('--project', 'p', '--config', 'debug');
  usage('--project', 'p', '--dry-run');
  assert.throws(() => parseArguments(['build', '--target', 'linux', '--project', 'p', '--scene', 'res://a.scene']), /Unknown option/);
  const args = (...more) => playerArguments(parseArguments(['profile', '--project', 'p', ...more]).options, 'f').join(' ');
  assert.equal(args(), '--console-log --profile f --warmup 60 --frames 600 --fixed-fps 60');
  assert.equal(args('--real-time', '--seconds', '5', '--headless', '--warmup', '0'), '--console-log --profile f --warmup 0 --profile-seconds 5 --headless');
  assert.equal(args('--slower-than', '33.4', '--scene', 'res://b.scene'), '--console-log --profile f --warmup 60 --profile-slower-than 33.4 --fixed-fps 60 --scene res://b.scene');
  assert.equal(args('--input', 'keys.json'), `--console-log --profile f --warmup 60 --frames 600 --fixed-fps 60 --input ${path.resolve('keys.json')}`);
});

test('profile, report and compare: only the result on stdout, an exit code for each outcome', async () => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'n2profile-'));
  try {
    const out = [];
    const err = [];
    const io = { print: (text) => out.push(text), say: (text) => err.push(text), reporter: new Reporter({ out: (text) => err.push(text), err: (text) => err.push(text) }), env: {}, build: async (folder) => path.join(folder, 'game') };
    const options = parseArguments(['profile', '--project', dir, '--runs', '2', '--out', path.join(dir, 'before'), '--json']).options;
    const writes = (slowMs) => async (_, args) => {
      fs.writeFileSync(args[args.indexOf('--profile') + 1], exampleGame({ spike: -1, slowMs }));
      return 0;
    };
    assert.equal(await profileGame({ ...io, options, run: writes(4) }), 0);
    assert.equal(out.length, 1);
    const result = JSON.parse(out[0]);
    assert.equal(result.scopes[0].source, 'res://scripts/Slow.lua');
    assert.equal(result.runs.length, 2);
    await assert.rejects(profileGame({ ...io, options, run: writes(4) }), /exists/);
    await assert.rejects(profileGame({ ...io, options: { ...options, out: path.join(dir, 'x'), runs: 1 }, run: async () => 1 }), (error) => error.exitCode === 3 && /--headless/.test(error.message));

    const after = path.join(dir, 'after.n2prof');
    fs.writeFileSync(after, exampleGame({ spike: -1, slowMs: 6 }));
    const texts = [];
    const ctx = { platform: 'linux', env: {}, out: (text) => texts.push(text), err: () => {} };
    assert.equal(await main(['profile', 'compare', path.join(dir, 'before'), after, '--fail-over', '10', '--json'], { ctx }), 4);
    assert.equal(JSON.parse(texts[0]).ok, false);
    assert.equal(await main(['profile', 'compare', after, path.join(dir, 'before'), '--fail-over', '10'], { ctx }), 0);
    assert.equal(await main(['profile', 'report', after, '--trace', path.join(dir, 'trace.json')], { ctx }), 0);
    assert.match(texts.at(-1), /Slow\.lua OnUpdate/);
    assert.ok(JSON.parse(fs.readFileSync(path.join(dir, 'trace.json'), 'utf8')).traceEvents.length > 100);
    assert.equal(await main(['profile', 'report', path.join(dir, 'none.n2prof')], { ctx }), 1);
    assert.equal(await main(['profile', 'report', after, '--frame', '9999'], { ctx }), 1);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});
