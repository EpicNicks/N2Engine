// Makes a profiler capture from a list of events, byte for byte as engine/src/diagnostics/ProfileCapture.cpp writes one: for
// the tests of lib/profile-analysis.mjs here and in the frontend repository, where every answer is known.

const KINDS = { B: 1, E: 2, C: 3, F: 4, f: 5, X: 6, S: 7 };

/**
 * names: [{name, category, source?}] (ids from 1); lanes: [{name, kind, events: [[kind, ms, id, argument]]}], with kinds B begin,
 * E end, C counter (its value in place of the time), F and f a frame's begin and end, X calls, S a sample (a function, its argument the line); header: merged over the rest
 */
export function makeCapture({ names, objects = [], lanes, header = {} }) {
  const ticksPerSecond = 1e9;
  const parts = [];
  let offset = 0;
  const laneHeaders = lanes.map((lane) => {
    const view = new DataView(new ArrayBuffer(lane.events.length * 16));
    lane.events.forEach(([kind, time, id = 0, argument = 0], i) => {
      if (kind === 'C') view.setFloat64(16 * i, time, true);
      else view.setBigUint64(16 * i, BigInt(Math.round(time * 1e6)), true);
      view.setUint32(16 * i + 8, ((KINDS[kind] << 28) | id) >>> 0, true);
      view.setUint32(16 * i + 12, argument, true);
    });
    parts.push(new Uint8Array(view.buffer));
    const entry = { name: lane.name, kind: lane.kind, offset, events: lane.events.length, dropped: lane.dropped ?? 0, overwritten: false, firstDropTicks: 0 };
    offset += view.buffer.byteLength;
    return entry;
  });
  const frames = lanes[0].events.filter(([kind]) => kind === 'f').length;
  const whole = {
    format: 'n2prof', major: 1, minor: 0,
    engine: { version: '0.0.0', build: 'Release', platform: 'linux', architecture: 'x86_64' },
    game: { name: 'Example', scene: 'Main', host: 'player' },
    renderer: { name: 'OpenGL Renderer', device: 'Example GPU', width: 1280, height: 720 },
    settings: { headless: false, vsync: false, maxFrameRate: 0, fixedFrameSeconds: 1 / 60, workers: 3 },
    recording: { level: 'detailed', frames, endedBy: 'frames', warmupFrames: 0, ticksPerSecond, clock: 'tsc', clockStepNs: 20, scopeNs: 40, scopeInsideNs: 20 },
    names: names.map((entry, i) => ({ id: i + 1, source: '', ...entry })),
    objects: objects.map((entry, i) => ({ id: i + 1, ...entry })),
    lanes: laneHeaders,
    ...header,
  };
  let text = new TextEncoder().encode(JSON.stringify(whole));
  const padded = new Uint8Array(Math.ceil((16 + text.length) / 16) * 16 - 16).fill(32);
  padded.set(text);
  text = padded;
  const bytes = new Uint8Array(16 + text.length + offset);
  bytes.set(new TextEncoder().encode('N2PROF\r\n'));
  const view = new DataView(bytes.buffer);
  view.setUint32(8, whole.major, true);
  view.setUint32(12, text.length, true);
  bytes.set(text, 16);
  let at = 16 + text.length;
  for (const part of parts) {
    bytes.set(part, at);
    at += part.length;
  }
  return bytes;
}

/**
 * A game of `frames` frames whose Slow.lua OnUpdate takes `slowMs` and allocates, beside a cheap script; frame `spike` (its
 * index) takes 20 ms more in a scope that Slow.lua opened itself. `jitter(i)` ms is added to the slow script.
 */
export function exampleGame({ frames = 60, slowMs = 4, spike = 41, jitter = () => 0, header } = {}) {
  const names = [
    { name: 'Update components', category: 'frame' },
    { name: 'OnUpdate', category: 'script', source: 'res://scripts/Slow.lua' },
    { name: 'OnUpdate', category: 'script', source: 'res://scripts/Fast.lua' },
    { name: 'find path', category: 'user' },
    { name: 'Present', category: 'render' },
    { name: 'Animate', category: 'jobs' },
    { name: 'Draw calls', category: 'render' },
  ];
  const main = [];
  const worker = [];
  for (let i = 0; i < frames; i += 1) {
    const at = i * 16;
    const slow = slowMs + jitter(i);
    const extra = i === spike ? 20 : 0;
    main.push(['F', at, 0, i + 1], ['B', at + 0.5, 1], ['B', at + 0.6, 2, 1]);
    if (extra) main.push(['B', at + 0.7, 4], ['E', at + 0.7 + extra, 4, 0]);
    main.push(['E', at + 0.6 + slow + extra, 2, 2048], ['B', at + 0.7 + slow + extra, 3, 2], ['E', at + 0.8 + slow + extra, 3, 0], ['E', at + 1 + slow + extra, 1, 2048],
      ['C', 100 + i, 7], ['B', at + 1 + slow + extra, 5], ['E', at + 1.5 + slow + extra, 5], ['f', at + 2 + slow + extra]);
    worker.push(['B', at + 1, 6], ['E', at + 2, 6]);
  }
  return makeCapture({
    names, objects: [{ object: 'uuid-slow', name: 'Boss' }, { object: 'uuid-fast', name: 'Coin' }],
    lanes: [{ name: 'Main thread', kind: 'main', events: main }, { name: 'Worker 1', kind: 'thread', events: worker }], header,
  });
}

/** A capture of the level "functions": Radar.lua's OnUpdate takes 5 ms a frame, 3 in near() (2 at its line 21), 1 in its own
 *  body and 1 in a garbage collection */
export function exampleFunctions() {
  const main = [];
  for (let i = 0; i < 40; i += 1) {
    const at = i * 10;
    main.push(['F', at, 0, i + 1], ['B', at, 1], ['S', at + 1, 3, 21], ['S', at + 2, 3, 21], ['S', at + 3, 3, 22], ['B', at + 3, 2], ['E', at + 4, 2], ['S', at + 5, 4, 12], ['E', at + 5, 1], ['f', at + 6]);
  }
  return makeCapture({
    names: [{ name: 'OnUpdate', category: 'script', source: 'res://scripts/Radar.lua' }, { name: 'Lua garbage collection', category: 'lua' },
      { name: 'near', category: 'script', source: 'res://scripts/Radar.lua:20' }, { name: 'function', category: 'script', source: 'res://scripts/Radar.lua:10' }],
    lanes: [{ name: 'Main', kind: 'main', events: main }],
    header: { recording: { level: 'functions', frames: 40, endedBy: 'frames', ticksPerSecond: 1e9, clock: 'tsc', clockStepNs: 20, scopeNs: 40, scopeInsideNs: 20 } },
  });
}
