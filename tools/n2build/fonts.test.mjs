// Font atlases in the package (lib/fonts.mjs, docs/text.html#stored-atlases)
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import zlib from 'node:zlib';

import { copyGameData, readProject } from './lib/build.mjs';
import { cookPack } from './lib/cook.mjs';
import { atlasSettings, cookFontAtlases, fontAtlas, storesFontAtlases } from './lib/fonts.mjs';

const root = fileURLToPath(new URL('../../', import.meta.url));
const FONT = fs.readFileSync(path.join(root, 'engine/assets/fonts/NotoSans-Regular.ttf'));
const SMALL = { font: { basePx: 16, spreadPx: 2, charset: 'ascii' } };
const HEADER = 40;

function project(t, build) {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'n2build-fonts-'));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  fs.mkdirSync(path.join(dir, 'assets/fonts'), { recursive: true });
  fs.mkdirSync(path.join(dir, '.import/fonts'), { recursive: true });
  fs.writeFileSync(path.join(dir, 'project.n2proj'), JSON.stringify({ name: 'Fonts', build }));
  fs.writeFileSync(path.join(dir, 'assets/fonts/body.ttf'), FONT);
  fs.writeFileSync(path.join(dir, '.import/fonts/body.ttf.meta'), JSON.stringify({ customData: SMALL }));
  return dir;
}
const cook = (dir, options = {}) => cookPack({ projectDir: dir, outFile: path.join(dir, 'out/game.n2pack'), format: 'zip', target: 'linux', game: 'Fonts', ...options });
const names = (manifest) => manifest.files.map((file) => file.path);

test('the rasteriser makes the file the engine test reads', () => {
  const fixture = fs.readFileSync(path.join(root, 'tests/assets/fonts/default-font-16.n2atlas'));
  const atlas = fontAtlas(FONT, atlasSettings(SMALL));
  const { file, characters } = atlas.make();
  assert.equal(characters, 96); // ASCII and U+FFFD
  assert.equal(fixture.subarray(16, 32).toString('hex'), atlas.key);
  assert.deepEqual(file.subarray(0, HEADER), fixture.subarray(0, HEADER));
  // Not the compressed bytes, which are the zlib's of this Node
  assert.deepEqual(zlib.inflateRawSync(file.subarray(HEADER)), zlib.inflateRawSync(fixture.subarray(HEADER)),
    'glyphs changed: raise kRasterizerVersion (text/include/text/AtlasFile.hpp) and make the fixture again (docs/text.html#stored-atlases)');
});

test('settings are read as the engine reads them', () => {
  const defaults = { basePx: 48, spreadPx: 8, paddingPx: 2, charset: 'latin1', extraChars: '' };
  for (const nothing of [undefined, null, {}, { font: 3 }, { font: [] }]) assert.deepEqual(atlasSettings(nothing), defaults);
  assert.deepEqual(atlasSettings({ font: { basePx: 20, spreadPx: 3, paddingPx: 0, charset: 'all', extraChars: 'é' } }),
    { basePx: 20, spreadPx: 3, paddingPx: 0, charset: 'all', extraChars: 'é' });
  assert.deepEqual(atlasSettings({ font: { basePx: 3, spreadPx: 1.5, paddingPx: 17, charset: 'utf8', extraChars: 5 } }), defaults);
  assert.equal(atlasSettings({ font: { basePx: 10 } }).spreadPx, 5); // at most half of basePx
});

test('the setting: the target over the project, on by default', () => {
  assert.equal(storesFontAtlases({}, 'web'), true);
  assert.equal(storesFontAtlases({ build: { fontAtlases: false } }, 'web'), false);
  assert.equal(storesFontAtlases({ build: { fontAtlases: false, targets: { web: { fontAtlases: true } } } }, 'web'), true);
  assert.equal(storesFontAtlases({ build: { targets: { web: { fontAtlases: false } } } }, 'linux'), true);
  assert.throws(() => storesFontAtlases({ build: { fontAtlases: 'no' } }, 'web'), /build\.fontAtlases must be true or false/);
  assert.throws(() => storesFontAtlases({ build: { targets: { web: { fontAtlases: 1 } } } }, 'web'), /build\.targets\.web\.fontAtlases/);
});

test('a pack holds each font and its atlas, and the log says what it costs', (t) => {
  const dir = project(t);
  const log = [];
  const first = cook(dir, { log: (line) => log.push(line) });
  assert.deepEqual(names(first).filter((name) => name.includes('fonts/')), ['.import/fonts/body.ttf.meta', '.import/fonts/body.ttf.n2atlas', 'assets/fonts/body.ttf']);
  assert.match(log.join('\n'), /^Font atlas: assets\/fonts\/body\.ttf, 96 characters, \d+\.\d KB compressed$/m);
  // The second time it comes from .n2/build, and is the same; a damaged one is made again
  const kept = path.join(dir, '.n2/build/font-atlases/fonts/body.ttf.json');
  assert.ok(fs.existsSync(kept));
  assert.deepEqual(cook(dir), first);
  fs.writeFileSync(kept, '{"characters": 96, "atlas": "AAAA"}');
  assert.deepEqual(cook(dir), first);
});

test('the engine\'s cache stays out of the package, and off means no atlas', (t) => {
  const dir = project(t, { fontAtlases: false });
  fs.mkdirSync(path.join(dir, '.n2/font-cache/fonts'), { recursive: true });
  fs.writeFileSync(path.join(dir, '.n2/font-cache/fonts/body.ttf.n2atlas'), 'the engine\'s');
  const manifest = cook(dir, { fontAtlases: readProject(dir, 'linux').fontAtlases });
  assert.ok(!names(manifest).some((name) => name.includes('n2atlas')));
  copyGameData(dir, path.join(dir, 'folder-off'), 'linux', null, { fontAtlases: false });
  assert.ok(!fs.existsSync(path.join(dir, 'folder-off/.import/fonts/body.ttf.n2atlas')));
  // A package that is a folder gets them too
  copyGameData(dir, path.join(dir, 'folder-on'), 'linux');
  assert.ok(fs.existsSync(path.join(dir, 'folder-on/.import/fonts/body.ttf.n2atlas')));
});

test('a font that can\'t be read has no atlas and stops nothing', () => {
  const log = [];
  const files = [{ name: 'assets/broken.otf', data: Buffer.from('not a font') }, { name: 'assets/notes.txt', data: Buffer.from('x') }];
  assert.deepEqual(cookFontAtlases({ projectDir: os.tmpdir(), files, log: (line) => log.push(line) }), []);
  assert.match(log.join('\n'), /^Font atlas: none for assets\/broken\.otf: \S+/);
});

test('an Arabic font gets its joined letters, unless the game leaves the module out', () => {
  const font = fs.readFileSync(path.join(root, 'tests/assets/fonts/Vazirmatn-subset.ttf'));
  const settings = atlasSettings({ font: { basePx: 16, spreadPx: 2, charset: 'arabic' } });
  const [joined, plain] = [true, false].map((forms) => ({ key: fontAtlas(font, settings, forms).key, ...fontAtlas(font, settings, forms).make() }));
  const glyphs = ({ file }) => zlib.inflateRawSync(file.subarray(HEADER)).readUInt32LE(8);
  assert.notEqual(joined.key, plain.key);
  assert.equal(joined.characters, plain.characters);
  assert.ok(glyphs(joined) > glyphs(plain), `${glyphs(joined)} glyphs, ${glyphs(plain)} without the joined ones`);
  // A font without Arabic is the same either way
  assert.equal(fontAtlas(FONT, atlasSettings(SMALL), true).key, fontAtlas(FONT, atlasSettings(SMALL), false).key);
});
