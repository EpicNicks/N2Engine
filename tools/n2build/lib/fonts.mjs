// The font step of the cook (docs/text.html#stored-atlases): every .ttf and .otf under assets/ gets its finished atlas beside its
// .meta, .import/<path>.n2atlas, so that the player doesn't draw the glyphs as the font loads. The engine's own rasteriser makes
// it (../font-atlas.wasm, from text/), so the same font and settings always give the same bytes.
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';

export const ATLAS_EXTENSION = '.n2atlas';
const HEADER_SIZE = 40; // AtlasFileHeader (text/include/text/AtlasFile.hpp)
const METHOD_OFFSET = 12;
const KEY_OFFSET = 16;
const KEY_SIZE = 16;
const METHOD_DEFLATE = 1;

const DEFAULTS = { basePx: 48, spreadPx: 8, paddingPx: 2, charset: 'latin1', extraChars: '' };
const CHARSETS = ['ascii', 'latin1', 'all', 'arabic'];

/** build.targets.<target>.fontAtlases, else build.fontAtlases, else true. Throws an Error naming the key */
export function storesFontAtlases(project, target) {
  const own = target ? project?.build?.targets?.[target]?.fontAtlases : undefined;
  for (const [key, value] of [[`build.targets.${target}.fontAtlases`, own], ['build.fontAtlases', project?.build?.fontAtlases]]) {
    if (value !== undefined && typeof value !== 'boolean') throw new Error(`${key} must be true or false, not ${JSON.stringify(value)}`);
  }
  return own ?? project?.build?.fontAtlases ?? true;
}

/**
 * The atlas settings of a .meta's customData, as Font::ParseAtlasSettings reads them (engine/src/text/Font.cpp): a value the
 * engine would ignore is ignored here. The two have to agree, since an atlas of other settings is not used.
 */
export function atlasSettings(customData) {
  const font = customData?.font;
  const settings = { ...DEFAULTS };
  if (!font || typeof font !== 'object' || Array.isArray(font)) return settings;
  const whole = (value, low, high) => Number.isInteger(value) && value >= low && value <= high;
  if (typeof font.basePx === 'number' && font.basePx >= 4 && font.basePx <= 256) settings.basePx = Math.fround(font.basePx);
  if (whole(font.spreadPx, 1, 32)) settings.spreadPx = font.spreadPx;
  if (whole(font.paddingPx, 0, 16)) settings.paddingPx = font.paddingPx;
  if (CHARSETS.includes(font.charset)) settings.charset = font.charset;
  if (typeof font.extraChars === 'string') settings.extraChars = font.extraChars;
  settings.spreadPx = Math.min(settings.spreadPx, Math.max(1, Math.min(32, Math.trunc(settings.basePx / 2))));
  return settings;
}

let compiled = null;

/** One rasteriser for one font: a fresh memory, which is let go with it */
function rasterizer() {
  compiled ??= new WebAssembly.Module(fs.readFileSync(new URL('../font-atlas.wasm', import.meta.url)));
  let memory = null;
  const view = () => new DataView(memory.buffer);
  const stubs = {
    // The C++ runtime looks for its environment as it starts: there is none
    environ_sizes_get: (count, size) => { view().setUint32(count, 0, true); view().setUint32(size, 0, true); return 0; },
  };
  const imports = {};
  for (const { module, name } of WebAssembly.Module.imports(compiled)) (imports[module] ??= {})[name] = stubs[name] ?? (() => 0);
  const { exports } = new WebAssembly.Instance(compiled, imports);
  memory = exports.memory;
  exports._initialize?.();
  const put = (data) => {
    const at = exports.allocate(Math.max(1, data.length));
    if (at === 0) throw new Error('there is not enough memory for the font');
    new Uint8Array(memory.buffer).set(data, at);
    return at;
  };
  return { exports, put, result: () => Buffer.from(new Uint8Array(memory.buffer, exports.result(), exports.resultSize())) };
}

/** joinedForms: whether the game has the textshaping module, which needs the joined forms of Arabic letters.
 * {key (hex), make()}: make() returns {file (compressed), characters}, or throws an Error with the reason */
export function fontAtlas(font, settings, joinedForms = true) {
  const { exports, put, result } = rasterizer();
  const extra = Buffer.from(settings.extraChars, 'utf8');
  const args = [put(font), font.length, put(extra), extra.length, settings.basePx, settings.spreadPx, settings.paddingPx, CHARSETS.indexOf(settings.charset), joinedForms ? 1 : 0];
  exports.make(...args, 1);
  return {
    key: result().toString('hex'),
    make() {
      const made = exports.make(...args, 0) === 1;
      const stored = result();
      if (!made) throw new Error(stored.toString('utf8'));
      const header = Buffer.from(stored.subarray(0, HEADER_SIZE));
      header.writeUInt32LE(METHOD_DEFLATE, METHOD_OFFSET);
      return { file: Buffer.concat([header, zlib.deflateRawSync(stored.subarray(HEADER_SIZE), { level: 9 })]), characters: exports.characters() };
    },
  };
}

const sizeText = (bytes) => (bytes < 1e5 ? `${(bytes / 1e3).toFixed(1)} KB` : `${(bytes / 1e6).toFixed(2)} MB`);

/**
 * The atlases of a project's fonts as pack entries {name, data}. files: the pack's own (packFiles with their data). One that was
 * made before is taken from .n2/build/font-atlases, n2build's own folder: the engine's .n2/font-cache is not used, whose bytes
 * depend on the compiler. A font that can't be read has no atlas, with a line in the log: the player says what is wrong with it.
 */
export function cookFontAtlases({ projectDir, files, joinedForms = true, log = () => {} }) {
  const byName = new Map(files.map((file) => [file.name, file.data]));
  const entries = [];
  for (const { name, data } of files) {
    if (!/^assets\/.*\.(ttf|otf)$/i.test(name)) continue;
    const below = name.slice('assets/'.length);
    let customData = null;
    try {
      customData = JSON.parse(byName.get(`.import/${below}.meta`)?.toString('utf8') ?? 'null')?.customData;
    } catch {
      // The engine reads no settings from it either
    }
    const cache = path.join(projectDir, '.n2', 'build', 'font-atlases', `${below}.json`);
    try {
      const atlas = fontAtlas(data, atlasSettings(customData), joinedForms);
      let made = readCache(cache, atlas.key);
      if (!made) {
        made = atlas.make();
        writeCache(cache, made);
      }
      entries.push({ name: `.import/${below}${ATLAS_EXTENSION}`, data: made.file });
      log(`Font atlas: ${name}, ${made.characters} characters, ${sizeText(made.file.length)} compressed`);
    } catch (error) {
      log(`Font atlas: none for ${name}: ${error.message}`);
    }
  }
  return entries;
}

function readCache(file, key) {
  try {
    const { characters, atlas } = JSON.parse(fs.readFileSync(file, 'utf8'));
    const data = Buffer.from(atlas, 'base64');
    const body = zlib.inflateRawSync(data.subarray(HEADER_SIZE)); // throws for a file cut short
    const whole = data.subarray(KEY_OFFSET, KEY_OFFSET + KEY_SIZE).toString('hex') === key && body.length === data.readUInt32LE(32);
    return whole && Number.isInteger(characters) ? { file: data, characters } : null;
  } catch {
    return null;
  }
}

function writeCache(file, { file: data, characters }) {
  const temporary = `${file}.${process.pid}.tmp`;
  try {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(temporary, JSON.stringify({ characters, atlas: data.toString('base64') }));
    fs.renameSync(temporary, file);
  } catch {
    fs.rmSync(temporary, { force: true }); // made again at the next build
  }
}
