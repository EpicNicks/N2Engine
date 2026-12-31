// Reads a profiler capture and says what was slow (docs/profiler.html, issue #644). The one analysis behind
// `n2build profile`, the MCP bridge's n2_profile_* tools and the editor's Profiler panel, so the three name the same script
// and the same milliseconds. Plain JavaScript with no imports: it runs in Node and in a browser. The frontend repository
// holds a copy (scripts/sync-protocol.js there), of this and of the captures the tests make (lib/profile-example.mjs).
//
// Times in results are milliseconds unless a name says otherwise. Names and paths in a capture were written by the game and
// are untrusted text: nothing here interprets them.

export const FORMAT_MAJOR = 1;
/** The version of the shapes report() and compare() return, in their `version`: a change that breaks a reader raises it */
export const REPORT_VERSION = 1;

const MAGIC = 'N2PROF\r\n';
const EVENT_BYTES = 16;
const KIND = { begin: 1, end: 2, counter: 3, frameBegin: 4, frameEnd: 5, calls: 6, sample: 7 };
const NAME_MASK = 0x0fffffff;
const BLOCKS = 10;

/** Scopes in which the main thread only waits: time in them is not work */
const WAITS = new Map([
  ['Wait for the frame rate limit', 'limit'],
  ['Present', 'present'],
  ['Wait for the GPU', 'gpu'],
  ['Wait for the software renderer', 'renderer'],
  ['Hand over the frame', 'renderer'],
]);

/** A file that is no capture, a damaged one, or one of a newer format */
export class CaptureError extends Error {}

const littleEndian = new Uint8Array(new Uint32Array([1]).buffer)[0] === 1;

/**
 * Opens a capture. `bytes` is the whole file (Uint8Array or ArrayBuffer). The events stay in place: only the header is parsed.
 * Throws CaptureError with a message for the user.
 */
export function readCapture(bytes) {
  const data = bytes instanceof Uint8Array ? bytes : new Uint8Array(bytes);
  if (data.length < 16 || String.fromCharCode(...data.subarray(0, 8)) !== MAGIC) {
    throw new CaptureError('This is not an N2Engine profiler capture');
  }
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const major = view.getUint32(8, true);
  if (major > FORMAT_MAJOR) {
    throw new CaptureError(`This capture has format ${major}, and this tool reads up to ${FORMAT_MAJOR}: use the tools of the engine version that made it, or newer ones`);
  }
  const headerBytes = view.getUint32(12, true);
  const eventsAt = 16 + headerBytes;
  let header;
  try {
    if (eventsAt > data.length) throw new Error('cut off');
    header = JSON.parse(new TextDecoder().decode(data.subarray(16, eventsAt)));
  } catch {
    throw new CaptureError('The capture is damaged: its header cannot be read');
  }
  const run = header.recording;
  if (!run || !(run.ticksPerSecond > 0) || !Array.isArray(header.lanes) || !Array.isArray(header.names)) {
    throw new CaptureError('The capture is damaged: its header is incomplete');
  }
  const names = new Map();
  for (const entry of header.names) {
    names.set(entry.id, { name: String(entry.name), category: String(entry.category), source: entry.source ? String(entry.source) : null });
  }
  const objects = new Map();
  for (const entry of header.objects ?? []) objects.set(entry.id, { object: String(entry.object), name: String(entry.name) });
  const lanes = header.lanes.map((lane) => {
    const count = lane.events;
    const at = eventsAt + lane.offset;
    if (!Number.isInteger(count) || count < 0 || !Number.isInteger(lane.offset) || lane.offset < 0 || at + count * EVENT_BYTES > data.length) {
      throw new CaptureError('The capture is damaged: it ends before its events do');
    }
    return {
      name: String(lane.name), kind: lane.kind, count, dropped: lane.dropped ?? 0, overwritten: Boolean(lane.overwritten),
      firstDropMs: lane.dropped > 0 ? (lane.firstDropTicks / run.ticksPerSecond) * 1000 : Infinity,
      ...eventArrays(data, at, count),
    };
  });
  if (!lanes.length || lanes[0].kind !== 'main') throw new CaptureError('The capture is damaged: it has no main thread');
  const capture = { header, names, objects, lanes, msPerTick: 1000 / run.ticksPerSecond };
  capture.frames = readFrames(capture);
  return capture;
}

/** The events as 32-bit words and as doubles over the same bytes, copied when they are not where a typed array can begin */
function eventArrays(data, at, count) {
  const start = data.byteOffset + at;
  let buffer = data.buffer;
  let offset = start;
  if (start % 8 !== 0 || !littleEndian) {
    const copy = data.slice(at, at + count * EVENT_BYTES);
    buffer = copy.buffer;
    offset = copy.byteOffset;
    if (!littleEndian) {
      const view = new DataView(buffer, offset, copy.byteLength);
      // Each 32-bit word turned around; a counter's double also needs its two words exchanged, done where it is read
      for (let i = 0; i < copy.byteLength; i += 4) view.setUint32(i, view.getUint32(i, true), false);
    }
  }
  return { words: new Uint32Array(buffer, offset, count * 4), doubles: new Float64Array(buffer, offset, count * 2) };
}

const timeOf = (words, i) => words[4 * i] + words[4 * i + 1] * 4294967296;

function counterValue(lane, i) {
  if (littleEndian) return lane.doubles[2 * i];
  const both = new Uint32Array([lane.words[4 * i + 1], lane.words[4 * i]]);
  return new Float64Array(both.buffer)[0];
}

/** The frames of the main thread: number, begin and end in ms, and whether everything in them was recorded */
function readFrames(capture) {
  const main = capture.lanes[0];
  const { words } = main;
  const frames = [];
  let open = null;
  for (let i = 0; i < main.count; i += 1) {
    const kind = words[4 * i + 2] >>> 28;
    if (kind === KIND.frameBegin) {
      open = { number: words[4 * i + 3], beginMs: timeOf(words, i) * capture.msPerTick, endMs: 0, intervalMs: 0, complete: true, firstEvent: i };
    } else if (kind === KIND.frameEnd && open) {
      open.endMs = timeOf(words, i) * capture.msPerTick;
      open.workMs = open.endMs - open.beginMs;
      if (frames.length) frames[frames.length - 1].intervalMs = open.beginMs - frames[frames.length - 1].beginMs;
      frames.push(open);
      open = null;
    }
  }
  return frames;
}

/** The index of the frame a time falls in (from its begin to the next one's), -1 before the first */
function frameAt(frames, ms) {
  let low = 0;
  let high = frames.length;
  while (low < high) {
    const middle = (low + high) >>> 1;
    if (frames[middle].beginMs <= ms) low = middle + 1;
    else high = middle;
  }
  return low - 1;
}

/**
 * Calls visit(scope) for each scope of a lane, when it ends (so children come before their parent). The scope object is used
 * again for the next call: copy what is kept.
 *   name, object: ids; beginMs, totalMs, selfMs; calls; allocated (bytes Lua allocated); depth (0: outermost);
 *   parent: the name id of the scope around it (0: none); frame: index into capture.frames, -1 before the first;
 *   recursive: a scope of the same name is around it, so a sum of totals leaves it out
 */
export function visitScopes(capture, lane, visit) {
  const { words, count } = lane;
  const { msPerTick, frames } = capture;
  const isMain = lane.kind === 'main';
  const isGpu = lane.kind === 'gpu';
  const byNumber = isGpu ? new Map(frames.map((frame, index) => [frame.number, index])) : null;
  const stack = []; // {name, object, begin, children, calls, allocatedInside}
  const openOf = new Map();
  const scope = {};
  let frame = -1;
  let last = 0;

  const close = (end, allocated) => {
    const top = stack.pop();
    const total = Math.max(0, end - top.begin) * msPerTick;
    const depthOfName = openOf.get(top.name) - 1;
    openOf.set(top.name, depthOfName);
    scope.name = top.name;
    scope.object = top.object;
    scope.beginMs = top.begin * msPerTick;
    scope.totalMs = total;
    scope.selfMs = Math.max(0, total - top.children);
    scope.calls = top.calls;
    scope.allocated = Math.max(allocated, top.allocatedInside);
    scope.selfAllocated = Math.max(0, scope.allocated - top.allocatedInside);
    scope.depth = stack.length;
    scope.parent = stack.length ? stack[stack.length - 1].name : 0;
    scope.recursive = depthOfName > 0;
    scope.frame = isMain || isGpu ? frame : frameAt(frames, scope.beginMs);
    if (stack.length) {
      stack[stack.length - 1].children += total;
      stack[stack.length - 1].allocatedInside += scope.allocated;
    }
    visit(scope);
  };

  for (let i = 0; i < count; i += 1) {
    const word = words[4 * i + 2];
    const kind = word >>> 28;
    const name = word & NAME_MASK;
    if (kind === KIND.begin) {
      last = timeOf(words, i);
      stack.push({ name, object: words[4 * i + 3], begin: last, children: 0, calls: 1, allocatedInside: 0 });
      openOf.set(name, (openOf.get(name) ?? 0) + 1);
    } else if (kind === KIND.end) {
      last = timeOf(words, i);
      // Scopes above it were left by a Lua error, which jumps over their ends. One that is not open began before the
      // recording, or before what a full buffer kept.
      if ((openOf.get(name) ?? 0) > 0) {
        while (stack[stack.length - 1].name !== name) close(last, 0);
        close(last, words[4 * i + 3]);
      }
    } else if (kind === KIND.calls) {
      if (stack.length) stack[stack.length - 1].calls = words[4 * i + 3];
    } else if (kind === KIND.frameBegin || kind === KIND.frameEnd) {
      last = timeOf(words, i);
      while (stack.length) close(last, 0);
      if (kind === KIND.frameBegin) frame = isGpu ? byNumber.get(words[4 * i + 3]) ?? -1 : frame + 1;
    }
  }
  while (stack.length) close(last, 0);
}

/** visit(nameId, value, frameIndex) for each counter event of the main thread */
export function visitCounters(capture, visit) {
  const main = capture.lanes[0];
  let frame = -1;
  for (let i = 0; i < main.count; i += 1) {
    const word = main.words[4 * i + 2];
    const kind = word >>> 28;
    if (kind === KIND.frameBegin) frame += 1;
    else if (kind === KIND.counter && frame >= 0 && frame < capture.frames.length) visit(word & NAME_MASK, counterValue(main, i), frame);
  }
}

const laneGroup = (lane) => (lane.kind === 'main' ? 'main' : lane.kind === 'gpu' ? 'gpu' : 'threads');

function describeName(capture, id) {
  return capture.names.get(id) ?? { name: `(name ${id})`, category: 'user', source: null };
}

/** What identifies a scope in two captures: a line number is left out, since editing the file moves it */
export function scopeKey(info, group) {
  return [group, info.category, (info.source ?? '').replace(/:\d+$/, ''), info.name].join('|');
}

/** "Enemy.lua OnUpdate" for a script's scope, else its name */
export function displayName(info) {
  if (!info.source) return info.name;
  const file = info.source.slice(info.source.lastIndexOf('/') + 1);
  return info.category === 'script' || info.category === 'loading' ? `${file} ${info.name}` : info.name;
}

function sorted(values) {
  return Float64Array.from(values).sort();
}
/** Nearest rank, as FrameStats::Summarize */
function percentile(ascending, share) {
  if (!ascending.length) return 0;
  return ascending[Math.max(Math.ceil(share * ascending.length - 1e-9), 1) - 1];
}
const mean = (values) => {
  let sum = 0;
  for (const value of values) sum += value;
  return values.length ? sum / values.length : 0;
};
function distribution(values) {
  const ascending = sorted(values);
  return {
    avg: mean(ascending), p50: percentile(ascending, 0.5), p95: percentile(ascending, 0.95), p99: percentile(ascending, 0.99),
    min: ascending[0] ?? 0, max: ascending[ascending.length - 1] ?? 0,
  };
}

/** The frames a report covers: indices from `first` to `last` (default: all) */
function chosenFrames(capture, range) {
  const first = Math.max(0, range?.first ?? 0);
  const last = Math.min(capture.frames.length - 1, range?.last ?? capture.frames.length - 1);
  return { first, last, count: Math.max(0, last - first + 1) };
}

/**
 * Adds up the scopes of a range of frames ({first, last}: indices, default all), by name and by where they ran. Each entry:
 * self and total ms, calls, bytes, the most in one frame, the frames it was in, and its self and total ms in each of ten
 * equal parts of the range (for the noise of a comparison).
 */
export function aggregate(capture, range) {
  const chosen = chosenFrames(capture, range);
  const entries = new Map();
  const beforeFirstFrame = new Map();
  for (const lane of capture.lanes) {
    const group = laneGroup(lane);
    visitScopes(capture, lane, (scope) => {
      const early = scope.frame < 0;
      if (!early && (scope.frame < chosen.first || scope.frame > chosen.last)) return;
      if (early && range) return;
      const table = early ? beforeFirstFrame : entries;
      const id = `${group}|${scope.name}`;
      let entry = table.get(id);
      if (!entry) {
        const info = describeName(capture, scope.name);
        entry = {
          id: scope.name, group, info, key: scopeKey(info, group), selfMs: 0, totalMs: 0, calls: 0, allocatedBytes: 0, selfAllocatedBytes: 0,
          maxFrameMs: 0, maxFrame: -1, longestMs: 0, longestFrame: -1, longestObject: 0, frames: 0,
          selfBlocks: new Float64Array(BLOCKS), totalBlocks: new Float64Array(BLOCKS), inFrame: 0, frameNow: -2,
        };
        table.set(id, entry);
      }
      entry.selfMs += scope.selfMs;
      entry.calls += scope.calls;
      entry.selfAllocatedBytes += scope.selfAllocated;
      const block = early ? 0 : Math.min(BLOCKS - 1, Math.floor(((scope.frame - chosen.first) * BLOCKS) / chosen.count));
      entry.selfBlocks[block] += scope.selfMs;
      if (!scope.recursive) {
        entry.totalMs += scope.totalMs;
        entry.allocatedBytes += scope.allocated;
        entry.totalBlocks[block] += scope.totalMs;
        if (entry.frameNow !== scope.frame) {
          entry.frameNow = scope.frame;
          entry.inFrame = 0;
          entry.frames += 1;
        }
        entry.inFrame += scope.totalMs;
        if (entry.inFrame > entry.maxFrameMs) {
          entry.maxFrameMs = entry.inFrame;
          entry.maxFrame = scope.frame;
        }
      }
      if (scope.totalMs > entry.longestMs) {
        entry.longestMs = scope.totalMs;
        entry.longestFrame = scope.frame;
        entry.longestObject = scope.object;
      }
    });
  }
  spreadGpuTimes(capture, chosen, [...entries.values()].filter((entry) => entry.group === 'gpu'));
  return { ...chosen, entries: [...entries.values()], beforeFirstFrame: [...beforeFirstFrame.values()] };
}

/**
 * Some frames may have no GPU times: the last ones in a browser, or one that found the driver too far behind. The average is
 * over the frames that have them, so the sums are raised to what all the frames would have come to.
 */
function spreadGpuTimes(capture, chosen, entries) {
  if (!entries.length) return;
  const timed = new Set();
  for (const lane of capture.lanes) {
    if (laneGroup(lane) === 'gpu') visitScopes(capture, lane, (scope) => { if (scope.frame >= chosen.first && scope.frame <= chosen.last) timed.add(scope.frame); });
  }
  const all = new Array(BLOCKS).fill(0);
  const have = new Array(BLOCKS).fill(0);
  const blockOf = (frame) => Math.min(BLOCKS - 1, Math.floor(((frame - chosen.first) * BLOCKS) / chosen.count));
  for (let frame = chosen.first; frame <= chosen.last; frame += 1) {
    all[blockOf(frame)] += 1;
    if (timed.has(frame)) have[blockOf(frame)] += 1;
  }
  const raise = chosen.count / timed.size;
  for (const entry of entries) {
    entry.selfMs *= raise;
    entry.totalMs *= raise;
    entry.calls *= raise;
    for (const [blocks, sum] of [[entry.selfBlocks, entry.selfMs], [entry.totalBlocks, entry.totalMs]]) {
      for (let i = 0; i < BLOCKS; i += 1) blocks[i] = have[i] ? blocks[i] * (all[i] / have[i]) : (sum * all[i]) / chosen.count;
    }
  }
}

function publicScope(capture, entry, frames) {
  const object = capture.objects.get(entry.longestObject);
  return {
    name: displayName(entry.info),
    scope: entry.info.name,
    category: entry.info.category,
    source: entry.info.source,
    thread: entry.group,
    selfMs: round(entry.selfMs / frames),
    totalMs: round(entry.totalMs / frames),
    callsPerFrame: round(entry.calls / frames),
    maxFrameMs: round(entry.maxFrameMs),
    maxFrame: capture.frames[entry.maxFrame]?.number ?? null,
    longestCallMs: round(entry.longestMs),
    longestCallObject: object ? { id: object.object, name: object.name } : null,
    allocatedBytes: Math.round(entry.allocatedBytes / frames),
    framesPresent: entry.frames,
  };
}

/** Four significant digits after the point: a tenth of a microsecond */
function round(value) {
  return Math.round(value * 10000) / 10000;
}

/**
 * Which functions the time inside the script callbacks goes to, from the samples of the level "functions": [{name, source,
 * line, callback, callbackSource, selfMs, share, samples, hotLine}], the most time first. The recorder notes the running
 * function every so many instructions; the time since the event before is taken as that function's, and the callback's own
 * time is divided in those proportions. A callback too short for a sample is not in the list.
 */
export function sampledFunctions(capture, range, sums = aggregate(capture, range)) {
  const chosen = chosenFrames(capture, range);
  const perScope = new Map(); // callback name id -> {weight, functions: Map(name id -> {weight, samples, lines})}
  for (const lane of capture.lanes) {
    if (lane.kind !== 'main') continue;
    const { words, count } = lane;
    const open = [];
    let frame = -1;
    let last = 0;
    for (let i = 0; i < count; i += 1) {
      const kind = words[4 * i + 2] >>> 28;
      const name = words[4 * i + 2] & NAME_MASK;
      if (kind === KIND.counter || kind === KIND.calls) continue;
      const now = timeOf(words, i);
      if (kind === KIND.begin) open.push(name);
      else if (kind === KIND.end) {
        const at = open.lastIndexOf(name);
        if (at >= 0) open.length = at;
      } else if (kind === KIND.frameBegin || kind === KIND.frameEnd) {
        open.length = 0;
        if (kind === KIND.frameBegin) frame += 1;
      } else if (kind === KIND.sample && open.length && frame >= chosen.first && frame <= chosen.last) {
        const scope = open[open.length - 1];
        if (!perScope.has(scope)) perScope.set(scope, { weight: 0, functions: new Map() });
        const inside = perScope.get(scope);
        if (!inside.functions.has(name)) inside.functions.set(name, { weight: 0, samples: 0, lines: new Map() });
        const entry = inside.functions.get(name);
        const line = words[4 * i + 3];
        entry.weight += now - last;
        entry.samples += 1;
        entry.lines.set(line, (entry.lines.get(line) ?? 0) + now - last);
        inside.weight += now - last;
      }
      last = now;
    }
  }
  const result = [];
  for (const [scope, inside] of perScope) {
    const own = sums.entries.find((entry) => entry.group === 'main' && entry.id === scope);
    if (!own || !(inside.weight > 0)) continue;
    for (const [id, entry] of inside.functions) {
      const info = describeName(capture, id);
      const [, source, line] = /^(.*):(\d+)$/.exec(info.source ?? '') ?? [null, info.source, 0];
      const hot = [...entry.lines].sort((a, b) => b[1] - a[1] || a[0] - b[0])[0];
      result.push({
        name: info.name, source, line: Number(line), callback: displayName(own.info), callbackSource: own.info.source,
        selfMs: round((own.selfMs / chosen.count) * (entry.weight / inside.weight)), share: round(entry.weight / inside.weight), samples: entry.samples,
        hotLine: hot[0] || null, hotLineShare: round(hot[1] / entry.weight || 0),
      });
    }
  }
  return result.sort((a, b) => b.selfMs - a.selfMs || (a.name < b.name ? -1 : 1));
}

/** The counters: average, least and most over the range, and the last value of each frame when `series` is asked for */
export function counters(capture, range, series = false) {
  const chosen = chosenFrames(capture, range);
  const byName = new Map();
  visitCounters(capture, (id, value, frame) => {
    if (frame < chosen.first || frame > chosen.last) return;
    if (!byName.has(id)) byName.set(id, new Map());
    byName.get(id).set(frame, value);
  });
  return [...byName].map(([id, values]) => {
    const info = describeName(capture, id);
    const all = [...values.values()];
    const result = {
      name: info.name, category: info.category, avg: round(mean(all)), min: round(all.reduce((a, b) => Math.min(a, b), Infinity)),
      max: round(all.reduce((a, b) => Math.max(a, b), -Infinity)), last: round(all[all.length - 1]),
    };
    if (series) result.series = [...values].map(([frame, value]) => [frame, value]);
    return result;
  });
}

/** What kept the frames from being shorter: the CPU, the GPU, the renderer's thread, or a limit. Averages per frame. */
function bottleneck(capture, sums, workMs) {
  const waits = { limit: 0, present: 0, gpu: 0, renderer: 0 };
  let gpuMs = null;
  for (const entry of sums.entries) {
    if (entry.group === 'main' && entry.info.category !== 'user' && WAITS.has(entry.info.name)) waits[WAITS.get(entry.info.name)] += entry.selfMs / sums.count; // its own: one wait can be inside another
    if (entry.group === 'gpu' && entry.info.name === 'GPU frame') gpuMs = (gpuMs ?? 0) + entry.totalMs / sums.count;
  }
  const waitingMs = waits.present + waits.gpu + waits.renderer;
  const cpuMs = Math.max(0, workMs - waitingMs);
  const result = { cpuMs: round(cpuMs), waitingMs: round(waitingMs), gpuMs: gpuMs === null ? null : round(gpuMs) };
  const vsync = capture.header.settings?.vsync;
  if (waits.renderer > 0.2 * workMs) {
    return { bound: 'renderer', ...result, why: "The main thread waits for the software renderer's thread" };
  }
  if (gpuMs === null) {
    const gpu = capture.header.recording.gpu;
    return { bound: 'cpu', ...result, certain: false, why: `The GPU was not timed (${gpu?.reason ?? 'this capture has no GPU times'}), so only the CPU's side is known` };
  }
  if (vsync === true && waits.present > 0.2 * workMs) return { bound: 'vsync', ...result, why: 'The frames wait for the display' };
  if (gpuMs > cpuMs) return { bound: 'gpu', ...result, why: 'The GPU needs longer for a frame than the CPU' };
  return { bound: 'cpu', ...result, why: 'The CPU needs longer for a frame than the GPU' };
}

/** The share of the frames' time that recording them took, from the measured cost of a scope */
function profilerCost(capture, chosen) {
  const main = capture.lanes[0];
  const first = capture.frames[chosen.first];
  const next = capture.frames[chosen.last + 1];
  const events = (next ? next.firstEvent : main.count) - first.firstEvent;
  const { scopeNs, scopeInsideNs, clock, clockStepNs } = capture.header.recording;
  let work = 0;
  for (let i = chosen.first; i <= chosen.last; i += 1) work += capture.frames[i].workMs;
  const costMs = (events / 2) * scopeNs * 1e-6;
  return {
    eventsPerFrame: Math.round(events / chosen.count), scopeNs: round(scopeNs), scopeInsideNs: round(scopeInsideNs),
    percentOfFrame: work > 0 ? round((100 * costMs) / work) : 0, clock, clockStepNs: round(clockStepNs),
  };
}

function warningsOf(capture, chosen, cost) {
  const { header } = capture;
  const run = header.recording;
  const warnings = [];
  const dropped = capture.lanes.filter((lane) => lane.dropped > 0);
  if (dropped.length) {
    warnings.push(`Events were dropped, since the memory for them was full: ${dropped.map((lane) => `${lane.dropped} of ${lane.name}`).join(', ')}. What came after is missing (--profile-memory gives more)`);
  }
  if (run.endedBy === 'bufferFull') warnings.push(`The recording ended early, after ${run.frames} frames: the memory for its events was full`);
  if (header.engine?.build === 'Debug') warnings.push('A Debug build: its times are far from those of the game players get');
  // The web player has no window of the engine's own in any case, whatever draws
  const web = header.engine?.platform === 'web';
  if (web && run.gpu?.timed) warnings.push("Browsers round the GPU's times (Edge: to 0.066 ms), so a short pass reads 0 in most frames: only averages over many frames mean something");
  if (header.settings?.headless && !web) warnings.push("Headless: the software renderer drew, so the render times are not the real game's");
  if (header.game?.host === 'editor') warnings.push("Recorded in the editor's play host: it draws only when the editor asks, so the render times are not those of a packaged game");
  if (cost.percentOfFrame > 5) warnings.push(`Recording took about ${cost.percentOfFrame.toFixed(1)} % of the frame time: small scopes look slower than they are`);
  if (run.clockStepNs > 1000) warnings.push(`The clock moves in steps of ${(run.clockStepNs / 1000).toFixed(0)} microseconds here: only averages over many frames mean something`);
  if (run.level === 'functions') warnings.push('The times of Lua functions are shares worked out from samples, one every 1000 instructions, not measured one by one');
  if (chosen.count > 0 && chosen.count < 30) warnings.push(`Only ${chosen.count} frames: averages of so few are uncertain`);
  return warnings;
}

function whatIsThis(capture) {
  const { header } = capture;
  return {
    engine: header.engine, game: header.game, renderer: header.renderer, settings: header.settings,
    recording: { level: header.recording.level, frames: header.recording.frames, endedBy: header.recording.endedBy, warmupFrames: header.recording.warmupFrames, slowFrame: header.recording.slowFrame ?? null },
  };
}

/** The sums of one frame, by scope */
function frameSums(capture, index) {
  return aggregate(capture, { first: index, last: index }).entries;
}

/**
 * The report of a capture: the frame times, the slowest scopes, the worst frames and what was different in them, what
 * bounds the frame rate, the counters and the warnings.
 *   limit: scopes listed (default 20); sort: 'self' (default), 'total', 'calls', 'allocated', 'max'; script: only scopes whose
 *   source has this path; worst: frames listed (default 3); range: {first, last} frame indices
 */
export function report(capture, { limit = 20, sort = 'self', script = null, worst = 3, range = undefined } = {}) {
  const chosen = chosenFrames(capture, range);
  if (chosen.count === 0) throw new CaptureError('The capture has no whole frame: record for longer');
  const sums = aggregate(capture, range);
  const frames = capture.frames.slice(chosen.first, chosen.last + 1);
  const work = distribution(frames.map((frame) => frame.workMs));
  const intervals = frames.map((frame) => frame.intervalMs).filter((ms) => ms > 0);
  const cost = profilerCost(capture, chosen);
  const wanted = script ? sums.entries.filter((entry) => (entry.info.source ?? '').replace(/:\d+$/, '') === script) : sums.entries;
  const list = sortScopes(wanted, sort);

  const byKey = new Map(sums.entries.map((entry) => [`${entry.group}|${entry.id}`, entry]));
  const worstFrames = frames
    .map((frame, i) => ({ frame, index: chosen.first + i }))
    .sort((a, b) => b.frame.workMs - a.frame.workMs || a.index - b.index)
    .slice(0, worst)
    .map(({ frame, index }) => {
      const different = frameSums(capture, index)
        .filter((entry) => entry.group === 'main')
        .map((entry) => ({ entry, usual: byKey.get(`${entry.group}|${entry.id}`).selfMs / chosen.count }))
        .map(({ entry, usual }) => ({ name: displayName(entry.info), source: entry.info.source, category: entry.info.category, selfMs: round(entry.selfMs), usualMs: round(usual), extraMs: round(entry.selfMs - usual) }))
        .filter((row) => row.extraMs > 0.02 * frame.workMs)
        .sort((a, b) => b.extraMs - a.extraMs)
        .slice(0, 5);
      return { frame: frame.number, workMs: round(frame.workMs), timesAverage: round(frame.workMs / work.avg), different };
    });

  const listedOnMain = sums.entries.filter((entry) => entry.group === 'main').reduce((sum, entry) => sum + entry.selfMs, 0) / chosen.count;
  return {
    schema: 'n2.profile.report', version: REPORT_VERSION, ...whatIsThis(capture),
    frames: {
      count: chosen.count, first: frames[0].number, last: frames[frames.length - 1].number,
      workMs: roundAll(work), intervalMs: intervals.length ? roundAll(distribution(intervals)) : null,
      fps: intervals.length ? round(1000 / mean(intervals)) : null,
      unnamedMs: round(Math.max(0, work.avg - listedOnMain)),
    },
    bottleneck: bottleneck(capture, sums, work.avg),
    scopes: list.slice(0, limit).map((entry) => publicScope(capture, entry, chosen.count)),
    scopesInAll: list.length,
    ...(capture.header.recording.level === 'functions' ? { functions: sampledFunctions(capture, range, sums).filter((row) => !script || row.source === script).slice(0, limit) } : {}),
    worstFrames,
    loading: range ? [] : sortScopes(sums.beforeFirstFrame, 'self').slice(0, 5).map((entry) => ({ name: displayName(entry.info), source: entry.info.source, category: entry.info.category, selfMs: round(entry.selfMs), calls: entry.calls })),
    counters: counters(capture, range),
    profiler: cost,
    warnings: warningsOf(capture, chosen, cost),
  };
}

function roundAll(values) {
  return Object.fromEntries(Object.entries(values).map(([key, value]) => [key, round(value)]));
}

export const SORTS = { self: 'selfMs', total: 'totalMs', calls: 'calls', allocated: 'selfAllocatedBytes', max: 'maxFrameMs' };
export function sortScopes(entries, sort) {
  const field = SORTS[sort];
  if (!field) throw new RangeError(`sort is one of ${Object.keys(SORTS).join(', ')}`);
  return [...entries].sort((a, b) => b[field] - a[field] || (a.key < b.key ? -1 : a.key > b.key ? 1 : 0));
}

/** The index of a frame by its number, or -1 */
export function frameIndex(capture, number) {
  return capture.frames.findIndex((frame) => frame.number === number);
}

/**
 * Every scope of one frame, for a timeline: per lane, in the order they began, with depth; begins are ms from the frame's own
 * begin. A thread's scope belongs to the frame it began in.
 */
export function frameScopes(capture, index) {
  const frame = capture.frames[index];
  if (!frame) throw new RangeError('The capture has no such frame');
  return capture.lanes.map((lane) => {
    const scopes = [];
    visitScopes(capture, lane, (scope) => {
      if (scope.frame !== index) return;
      const info = describeName(capture, scope.name);
      const object = capture.objects.get(scope.object);
      scopes.push({
        name: displayName(info), scope: info.name, category: info.category, source: info.source, object: object ? { id: object.object, name: object.name } : null,
        beginMs: scope.beginMs - frame.beginMs, totalMs: scope.totalMs, selfMs: scope.selfMs, calls: scope.calls, allocatedBytes: scope.allocated, depth: scope.depth,
      });
    });
    scopes.sort((a, b) => a.beginMs - b.beginMs || a.depth - b.depth);
    return { name: lane.name, kind: lane.kind, scopes };
  });
}

/**
 * One frame of the main thread as a tree, scopes of the same name under the same parent added up. Branches under `leastMs`
 * and past `limit` rows are left out and counted.
 */
export function frameTree(capture, index, { leastMs = 0.01, limit = 200 } = {}) {
  const frame = capture.frames[index];
  const main = frameScopes(capture, index)[0];
  const root = { name: 'Frame', category: 'frame', source: null, totalMs: frame.workMs, selfMs: 0, calls: 1, children: new Map() };
  const path = [root];
  for (const scope of main.scopes) {
    path.length = scope.depth + 1;
    const parent = path[scope.depth] ?? root;
    const key = `${scope.category}|${scope.source}|${scope.scope}`;
    let node = parent.children.get(key);
    if (!node) {
      node = { name: scope.name, category: scope.category, source: scope.source, totalMs: 0, selfMs: 0, calls: 0, children: new Map() };
      parent.children.set(key, node);
    }
    node.totalMs += scope.totalMs;
    node.selfMs += scope.selfMs;
    node.calls += scope.calls;
    path.push(node);
  }
  let rows = 0;
  let leftOut = 0;
  const finish = (node) => {
    const children = [];
    for (const child of [...node.children.values()].sort((a, b) => b.totalMs - a.totalMs)) {
      if (child.totalMs < leastMs || rows >= limit) {
        leftOut += 1;
        continue;
      }
      rows += 1;
      children.push(finish(child));
    }
    return { name: node.name, category: node.category, source: node.source, totalMs: round(node.totalMs), selfMs: round(node.selfMs), calls: node.calls, children };
  };
  root.selfMs = Math.max(0, frame.workMs - [...root.children.values()].reduce((sum, child) => sum + child.totalMs, 0));
  const tree = finish(root);
  return { frame: frame.number, workMs: round(frame.workMs), tree, leftOut };
}

// ---- comparing ----

/** Student's t for a two-sided 1 % error */
function tCritical(degrees) {
  const table = [[1, 63.66], [2, 9.92], [3, 5.84], [4, 4.6], [5, 4.03], [6, 3.71], [7, 3.5], [8, 3.36], [10, 3.17], [15, 2.95], [20, 2.85], [30, 2.75]];
  for (const [upTo, t] of table) if (degrees <= upTo) return t;
  return 2.6;
}

function variance(values) {
  const average = mean(values);
  return values.length > 1 ? values.reduce((sum, value) => sum + (value - average) ** 2, 0) / (values.length - 1) : 0;
}

/** One side of a comparison: the runs' averages per frame by key, and the averages of each tenth of a run */
function side(captures) {
  const keys = new Map();
  const frameRuns = [];
  const frameParts = [];
  captures.forEach((capture, run) => {
    const sums = aggregate(capture);
    if (sums.count === 0) throw new CaptureError('A capture has no whole frame: record for longer');
    frameRuns.push(mean(capture.frames.map((frame) => frame.workMs)));
    const blockOf = (i) => Math.min(BLOCKS - 1, Math.floor((i * BLOCKS) / sums.count));
    const sizes = new Array(BLOCKS).fill(0);
    const work = new Array(BLOCKS).fill(0);
    capture.frames.forEach((frame, i) => {
      sizes[blockOf(i)] += 1;
      work[blockOf(i)] += frame.workMs;
    });
    const present = sizes.map((_, i) => i).filter((i) => sizes[i] > 0);
    frameParts.push(present.map((i) => work[i] / sizes[i]));
    for (const entry of sums.entries) {
      if (!keys.has(entry.key)) {
        keys.set(entry.key, { info: entry.info, group: entry.group, self: captures.map(() => 0), total: captures.map(() => 0), calls: 0, selfParts: captures.map(() => present.map(() => 0)), totalParts: captures.map(() => present.map(() => 0)) });
      }
      const row = keys.get(entry.key);
      row.self[run] += entry.selfMs / sums.count;
      row.total[run] += entry.totalMs / sums.count;
      row.calls += entry.calls / sums.count / captures.length;
      present.forEach((block, i) => {
        row.selfParts[run][i] += entry.selfBlocks[block] / sizes[block];
        row.totalParts[run][i] += entry.totalBlocks[block] / sizes[block];
      });
    }
  });
  return { keys, frameRuns, frameParts, runs: captures.length };
}

/**
 * Whether a change is more than noise. With two or more runs on both sides, by how much the runs of a side differ; with one,
 * by how much the parts of the run differ, which does not show how two runs of the same game differ, so it must be larger.
 */
function judge(before, after, beforeParts, afterParts) {
  const a = mean(before);
  const b = mean(after);
  const delta = b - a;
  const byRuns = before.length > 1 && after.length > 1;
  let error;
  let degrees;
  if (byRuns) {
    error = Math.sqrt(variance(before) / before.length + variance(after) / after.length);
    degrees = before.length + after.length - 2;
  } else {
    const flatA = beforeParts.flat();
    const flatB = afterParts.flat();
    error = Math.sqrt(variance(flatA) / Math.max(1, flatA.length) + variance(flatB) / Math.max(1, flatB.length));
    degrees = Math.max(1, flatA.length + flatB.length - 2);
  }
  const noiseMs = Math.max(tCritical(degrees) * error, (byRuns ? 0.02 : 0.05) * Math.max(a, b), 0.002);
  return { beforeMs: round(a), afterMs: round(b), changeMs: round(delta), changePercent: a > 0 ? round((100 * delta) / a) : null, noiseMs: round(noiseMs), significant: Math.abs(delta) > noiseMs };
}

const nothing = (runs) => Array.from({ length: runs }, () => 0);

/**
 * Two sides, each a capture or a list of them (runs of the same game): the change of the frame time and of every scope.
 *   limit: scopes listed (default 20, the largest changes of self time first, those within the noise last)
 *   failOver: percent; `failed` lists what got slower by more than that and by more than the noise: the frame, and scopes
 *   that take at least 1 % of it
 */
export function compare(before, after, { limit = 20, failOver = null } = {}) {
  const captures = [before, after].map((one) => (Array.isArray(one) ? one : [one]));
  const [a, b] = captures.map(side);
  const frame = judge(a.frameRuns, b.frameRuns, a.frameParts, b.frameParts);
  const rows = [];
  for (const key of new Set([...a.keys.keys(), ...b.keys.keys()])) {
    const old = a.keys.get(key);
    const now = b.keys.get(key);
    const { info, group } = now ?? old;
    const parts = (one, runs, field) => one?.[field] ?? nothing(runs).map(() => [0]);
    const self = judge(old?.self ?? nothing(a.runs), now?.self ?? nothing(b.runs), parts(old, a.runs, 'selfParts'), parts(now, b.runs, 'selfParts'));
    const total = judge(old?.total ?? nothing(a.runs), now?.total ?? nothing(b.runs), parts(old, a.runs, 'totalParts'), parts(now, b.runs, 'totalParts'));
    rows.push({
      name: displayName(info), scope: info.name, category: info.category, source: info.source, thread: group,
      status: !old ? 'new' : !now ? 'gone' : 'both', self, total, callsBefore: round(old?.calls ?? 0), callsAfter: round(now?.calls ?? 0),
    });
  }
  rows.sort((x, y) => Number(y.self.significant) - Number(x.self.significant) || Math.abs(y.self.changeMs) - Math.abs(x.self.changeMs) || (x.name < y.name ? -1 : 1));

  const failed = [];
  if (failOver !== null) {
    if (frame.significant && frame.changePercent > failOver) failed.push({ name: 'Frame', changePercent: frame.changePercent, changeMs: frame.changeMs });
    for (const row of rows) {
      const large = row.self.afterMs >= 0.01 * frame.afterMs;
      if (row.thread === 'main' && large && row.self.significant && row.self.changeMs > 0 && (row.self.changePercent === null || row.self.changePercent > failOver)) {
        failed.push({ name: row.name, source: row.source, changePercent: row.self.changePercent, changeMs: row.self.changeMs });
      }
    }
  }
  return {
    schema: 'n2.profile.compare', version: REPORT_VERSION,
    before: { ...whatIsThis(captures[0][0]), runs: a.runs }, after: { ...whatIsThis(captures[1][0]), runs: b.runs },
    noiseFrom: a.runs > 1 && b.runs > 1 ? 'runs' : 'frames',
    frame, scopes: rows.slice(0, limit), scopesInAll: rows.length, changed: rows.filter((row) => row.self.significant).length,
    failOver, failed, warnings: differences(captures[0][0], captures[1][0], a.runs, b.runs),
  };
}

/** Why the two sides may not be comparable */
function differences(before, after, runsBefore, runsAfter) {
  const warnings = [];
  const facts = [
    ['build', (h) => h.engine?.build], ['engine version', (h) => h.engine?.version], ['platform', (h) => h.engine?.platform], ['renderer', (h) => h.renderer?.name],
    ['GPU', (h) => h.renderer?.device], ['resolution', (h) => `${h.renderer?.width}x${h.renderer?.height}`], ['scene', (h) => h.game?.scene],
    ['level', (h) => h.recording.level], ['fixed frame time', (h) => h.settings?.fixedFrameSeconds], ['V-sync', (h) => h.settings?.vsync], ['input file', (h) => h.settings?.input ?? 'none'], ['number of worker threads', (h) => h.settings?.workers],
    ['program', (h) => h.game?.host],
  ];
  for (const [what, read] of facts) {
    const [x, y] = [read(before.header), read(after.header)];
    if (x !== y) warnings.push(`The ${what} differs: ${x || 'unknown'} before, ${y || 'unknown'} after`);
  }
  if (!(before.header.settings?.fixedFrameSeconds > 0)) warnings.push('The game ran in real time, so the two did not do the same work: a fixed step (--fixed-fps) compares better');
  if (runsBefore < 2 || runsAfter < 2) warnings.push('One run on a side: what two runs of the same game differ by is unknown, so the noise is judged from the frames. Several runs of both (--runs 3, or lists of captures) are the better test');
  return warnings;
}

// ---- export ----

/** The capture in the Chrome trace event format (JSON), which Perfetto (ui.perfetto.dev) and chrome://tracing open. Yields text. */
export function* traceEvents(capture) {
  yield '{"displayTimeUnit":"ms","traceEvents":[\n';
  yield JSON.stringify({ ph: 'M', pid: 1, name: 'process_name', args: { name: capture.header.game?.name || 'N2Engine' } });
  let part = [];
  const flush = () => {
    const text = part.length ? `,\n${part.join(',\n')}` : '';
    part = [];
    return text;
  };
  for (const [index, lane] of capture.lanes.entries()) {
    part.push(JSON.stringify({ ph: 'M', pid: 1, tid: index + 1, name: 'thread_name', args: { name: lane.name } }));
    part.push(JSON.stringify({ ph: 'M', pid: 1, tid: index + 1, name: 'thread_sort_index', args: { sort_index: index } }));
    if (lane.kind === 'main') {
      for (const frame of capture.frames) part.push(JSON.stringify({ ph: 'X', pid: 1, tid: 1, name: `Frame ${frame.number}`, cat: 'frame', ts: round(frame.beginMs * 1000), dur: round(frame.workMs * 1000) }));
    }
    const pieces = [];
    visitScopes(capture, lane, (scope) => {
      const info = describeName(capture, scope.name);
      const args = {};
      if (info.source) args.source = info.source;
      if (scope.object) args.object = capture.objects.get(scope.object)?.name;
      if (scope.calls !== 1) args.calls = scope.calls;
      if (scope.allocated) args.luaBytes = scope.allocated;
      part.push(JSON.stringify({ ph: 'X', pid: 1, tid: index + 1, name: displayName(info), cat: info.category, ts: round(scope.beginMs * 1000), dur: round(scope.totalMs * 1000), args }));
      if (part.length >= 5000) pieces.push(flush());
    });
    yield* pieces;
    yield flush();
  }
  visitCounters(capture, (id, value, frame) => {
    part.push(JSON.stringify({ ph: 'C', pid: 1, name: describeName(capture, id).name, ts: round(capture.frames[frame].beginMs * 1000), args: { value } }));
  });
  yield flush();
  yield '\n]}\n';
}
