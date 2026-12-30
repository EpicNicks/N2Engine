// What native plugins bring of iOS's own (lib/ios-sdks.mjs, lib/plist.mjs): the manifest's ios part, the merged Info.plist
// and the frameworks. The rest runs in CI's apple job on tests/projects/ios_sdk
//   node --test tools/n2build/ios-sdks.test.mjs
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';

import { checkRemoteSdks, chooseSlice, frameworkFolders, iosSdkArgs, isDynamicFramework, planIosSdks, readIosPart, writeIosSdks } from './lib/ios-sdks.mjs';
import { parsePlist, writePlist } from './lib/plist.mjs';

const root = fs.mkdtempSync(path.join(os.tmpdir(), 'n2build-ios-'));
process.on('exit', () => fs.rmSync(root, { recursive: true, force: true }));
const OWN = path.join(path.dirname(fileURLToPath(import.meta.url)), '..', '..', 'players', 'ios', 'Info.plist.in');
let count = 0;
function tree(files, below = '') {
  const dir = path.join(root, String(++count));
  for (const [name, text] of Object.entries(files)) {
    const file = path.join(dir, below, ...name.split('/'));
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, text);
  }
  return dir;
}
const project = (files) => tree(files, 'plugins');
const part = (value) => readIosPart(value, (why) => { throw new Error(why); });
const plan = (dir, plugins, extra = {}) => planIosSdks({ projectDir: dir, ownPlist: OWN, plugins: Object.entries(plugins).map(([name, { settings, ...ios }]) => ({ name, ios: part(ios), settings })), ...extra });
const plist = (inner) => `<?xml version="1.0"?>\n<!DOCTYPE plist PUBLIC "x" "y">\n<plist version="1.0"><dict>${inner}</dict></plist>\n`;
const merged = (sdks) => parsePlist(plist(sdks.plist), 'merged');
/** A 64-bit Mach-O file of a type: 6 a dynamic library, 1 an object */
const machO = (type, more = '') => {
  const header = Buffer.alloc(32);
  header.writeUInt32LE(0xfeedfacf, 0);
  header.writeUInt32LE(type, 12);
  return Buffer.concat([header, Buffer.from(more)]);
};
const slices = (name, ...list) => plist(`<key>AvailableLibraries</key><array>${list.map(([folder, arch, variant, library = `${name}.framework`]) => `<dict><key>LibraryIdentifier</key><string>${folder}</string>`
  + `<key>LibraryPath</key><string>${library}</string><key>SupportedArchitectures</key><array><string>${arch}</string></array><key>SupportedPlatform</key><string>ios</string>`
  + `${variant ? `<key>SupportedPlatformVariant</key><string>${variant}</string>` : ''}</dict>`).join('')}</array>`);
/** The files of a <name>.xcframework with a Catalyst, a device and a simulator slice */
const xcframework = (name, binary) => ({
  [`${name}.xcframework/Info.plist`]: slices(name, ['cat', 'arm64', 'maccatalyst'], ['device', 'arm64'], ['sim', 'arm64', 'simulator']),
  ...Object.fromEntries(['device', 'sim', 'cat'].map((folder) => [`${name}.xcframework/${folder}/${name}.framework/${name}`, binary])),
});
const under = (prefix, files) => Object.fromEntries(Object.entries(files).map(([name, text]) => [`${prefix}/${name}`, text]));

test('a property list is read and written; what it does not know is an error', () => {
  const text = plist('<key>a &amp; b</key><string>x &#x41;<!-- no --></string><key>n</key><integer>7</integer><key>l</key><array><true/><false/><string/></array><key>d</key><dict/>');
  const value = parsePlist(text, 'x');
  assert.deepEqual([value['a & b'], value.n.text, value.l, value.d], ['x A', '7', [true, false, ''], {}]);
  assert.deepEqual(parsePlist(writePlist(value), 'y'), value);
  for (const [bad, why] of [['bplist00', /binary/], [plist('<key>a</key>'), /value is missing/], [plist('<string>a</string>'), /<key> before/], [plist('<key>a</key><true/><key>a</key><true/>'), /twice/],
    [plist('<key>a</key><string>&x;</string>'), /no character/], [plist('<key>a</key><thing/>'), /no value/], ['<plist><dict></plist>', /<key> before/], ['<!DOCTYPE p [<!ENTITY a "b">]>', /entities/], ['hello <', /not a property list/]]) {
    assert.throws(() => parsePlist(bad, 'x'), why, bad);
  }
});

test('the ios part names files in the plugin, where a framework comes from, and Apple\'s frameworks by name', () => {
  assert.equal(part(undefined), null);
  assert.deepEqual(part({}), { infoPlist: null, frameworks: [], systemFrameworks: [], resources: [] });
  for (const [value, why] of [[[], /must be an object/], [{ pods: ['x'] }, /ios\.pods: not one of/], [{ infoPlist: '../a' }, /ios\.infoPlist/], [{ frameworks: ['A.framework'] }, /path names an/],
    [{ frameworks: [{ path: 'A.xcframework' }] }, /"from" must say/], [{ frameworks: [{ path: 'a/A.a', from: 'x' }] }, /path names an/], [{ frameworks: [{ path: 'A.framework', from: 'x', url: 'y' }] }, /url is neither/],
    [{ systemFrameworks: ['-lfoo'] }, /no name of Apple's/], [{ resources: ['/a'] }, /no path/], [{ resources: ['a.mm'] }, /nothing an app holds/], [{ resources: 'a' }, /must be a list/]]) {
    assert.throws(() => part(value), why, JSON.stringify(value));
  }
});

test('Info.plist keys of all plugins are merged: lists join, a contradiction names both, settings are filled in', () => {
  const dir = project({
    'a/i.plist': plist('<key>Id</key><string>app-${id}</string><key>Same</key><integer>1</integer><key>Items</key><array><string>x</string><dict><key>k</key><string>1</string></dict></array><key>D</key><dict><key>a</key><true/></dict>'),
    'b/i.plist': plist('<key>Same</key><integer>1</integer><key>Items</key><array><dict><key>k</key><string>1</string></dict><string>y</string></array><key>D</key><dict><key>b</key><true/></dict>'),
    'c/i.plist': plist('<key>D</key><dict><key>b</key><false/></dict>'),
    'own/i.plist': plist('<key>CFBundleName</key><string>x</string>'), 'scene/i.plist': plist('<key>UIApplicationSceneManifest</key><dict/>'),
    'pad/i.plist': plist('<key>UISupportedInterfaceOrientations~ipad</key><array/>'), 'env/i.plist': plist('<key>A</key><string>$(HOME)</string>'), 'key/i.plist': plist('<key>K$(HOME)</key><true/>'), 'list/i.plist': '<plist><array/></plist>',
  });
  const one = { infoPlist: 'i.plist' };
  const both = merged(plan(dir, { a: { ...one, settings: { id: {} } }, b: one }, { values: { a: { id: '7' } } }));
  assert.deepEqual([both.Id, both.Same.text, both.Items, both.D], ['app-7', '1', ['x', { k: '1' }, 'y'], { a: true, b: true }]);
  assert.throws(() => plan(dir, { b: one, c: one }), /plugins 'b' and 'c' set the Info\.plist key D\.b to different values/);
  assert.throws(() => plan(dir, { a: { ...one, settings: { id: {} } } }), /the project does not set \(build\.pluginSettings\.a\.id\)/);
  assert.throws(() => plan(dir, { a: one }), /is no setting of the plugin/);
  assert.throws(() => plan(dir, { a: { ...one, settings: { id: {} } } }, { values: { a: { id: '$(HOME)' } } }), /which Xcode would replace/);
  for (const [name, why] of [['own', /CFBundleName is the app's own/], ['scene', /UIApplicationSceneManifest is/], ['pad', /~ipad is/], ['env', /Xcode would replace/], ['key', /Xcode would replace/], ['list', /no dictionary/]]) {
    assert.throws(() => plan(dir, { [name]: one }), why, name);
  }
});

test('a framework is the plugin\'s own, or one in a folder of this machine, or an error that says where to get it', () => {
  const dir = project(under('a/F', xcframework('Ads', machO(6))));
  const sdks = tree(xcframework('Stats', Buffer.from('!<arch>\n and more than twenty bytes')));
  fs.mkdirSync(path.join(sdks, 'Stats.xcframework', 'sim', 'Stats.framework', 'Stats.bundle'));
  const ads = { path: 'F/Ads.xcframework', from: 'https://a' };
  const stats = { path: 'F/Stats.xcframework', from: 'https://b' };
  const found = plan(dir, { a: { frameworks: [ads, stats], systemFrameworks: ['StoreKit'] } }, { folders: [root, sdks] });
  assert.deepEqual(found.frameworks.map(({ path: file, dynamic, plugins }) => [path.basename(path.dirname(file)), path.basename(file), dynamic, plugins]),
    [['sim', 'Ads.framework', true, ['a']], ['sim', 'Stats.framework', false, ['a']]]);
  assert.deepEqual([found.systemFrameworks, found.resources.map((file) => path.basename(file))], [['StoreKit'], ['Stats.bundle']]);
  assert.throws(() => plan(dir, { a: { frameworks: [stats] } }), /needs Stats\.xcframework.*Get it from: https:\/\/b/s);
  assert.equal(path.basename(path.dirname(plan(dir, { a: { frameworks: [ads] } }, { simulator: false }).frameworks[0].path)), 'device');
  assert.throws(() => plan(dir, { a: { frameworks: [ads] } }, { architecture: 'x86_64' }), /has nothing for the simulator \(x86_64\)/);
  const env = { APPDATA: root, HOME: root, XDG_DATA_HOME: root, N2BUILD_FRAMEWORK_DIRS: [sdks, root].join(path.delimiter) };
  assert.deepEqual(frameworkFolders(env, process.platform), [sdks, root]);

  const library = tree({ 'L.xcframework/Info.plist': slices('L', ['sim', 'arm64', 'simulator', 'libL.a']) });
  assert.throws(() => chooseSlice(path.join(library, 'L.xcframework'), { simulator: true, architecture: 'arm64' }), /takes frameworks only/);
});

test('two plugins may bring the same framework, not two of one name', () => {
  const dir = project({ ...under('a', xcframework('Ads', machO(6))), ...under('b', xcframework('Ads', machO(6))), ...under('c', xcframework('Ads', machO(6, 'other'))) });
  const one = { frameworks: [{ path: 'Ads.xcframework', from: 'x' }] };
  assert.deepEqual(plan(dir, { a: one, b: one }).frameworks.map(({ plugins }) => plugins), [['a', 'b']]);
  assert.throws(() => plan(dir, { a: one, c: one }), /plugins 'a' and 'c' bring different frameworks called Ads\.framework/);
  const sound = project(under('a', xcframework('OpenALSoft', machO(6))));
  assert.throws(() => plan(sound, { a: { frameworks: [{ path: 'OpenALSoft.xcframework', from: 'x' }] } }), /which is the engine's own/);
});

test('dynamic or static is read from the library, of a file for several architectures too', () => {
  const fat = Buffer.alloc(64);
  fat.writeUInt32BE(0xcafebabe, 0);
  fat.writeUInt32BE(1, 4);
  fat.writeUInt32BE(64, 16);
  const dir = tree({ 'D.framework/D': machO(6), 'O.framework/O': machO(1), 'F.framework/F': Buffer.concat([fat, machO(6)]), 'S.framework/S': '!<arch>\n', 'E.framework/x': '' });
  assert.deepEqual(['D', 'O', 'F', 'S'].map((name) => isDynamicFramework(path.join(dir, `${name}.framework`))), [true, false, true, false]);
  assert.throws(() => isDynamicFramework(path.join(dir, 'E.framework')), /has no E, a framework's library/);
});

test('resources: one name once, and none of the app\'s own', () => {
  const dir = project({ 'a/r/x.txt': '1', 'a/B.bundle/y': '', 'b/X.txt': '2', 'b/game.n2pack': '', 'b/dir/z': '' });
  assert.deepEqual(plan(dir, { a: { resources: ['r/x.txt', 'B.bundle'] } }).resources.map((file) => path.basename(file)), ['x.txt', 'B.bundle']);
  assert.throws(() => plan(dir, { a: { resources: ['r/x.txt'] }, b: { resources: ['X.txt'] } }), /'a' and 'b' both bring a resource X\.txt/);
  assert.throws(() => plan(dir, { b: { resources: ['game.n2pack'] } }), /a file of the app's own/);
  assert.throws(() => plan(dir, { b: { resources: ['dir'] } }), /is not there/);
  fs.symlinkSync(root, path.join(dir, 'plugins', 'a', 'B.bundle', 'out'), 'junction');
  assert.throws(() => plan(dir, { a: { resources: ['B.bundle'] } }), /B\.bundle has a symbolic link in it/);
});

test('another plan configures again and starts with a new app; the same one touches nothing', () => {
  const dir = project({ 'a/x.txt': '1' });
  const treeDir = path.join(root, 'tree');
  const app = path.join(treeDir, 'players', 'ios', 'Debug-iphonesimulator', 'N2Game.app');
  const [none, some] = [plan(dir, {}), plan(dir, { a: { resources: ['x.txt'] } })];
  assert.deepEqual([none.plist, none.frameworks, none.resources], ['', [], []]);
  writeIosSdks({ treeDir, config: 'debug', sdks: some });
  fs.mkdirSync(app, { recursive: true });
  writeIosSdks({ treeDir, config: 'debug', sdks: some });
  assert.ok(fs.existsSync(app));
  writeIosSdks({ treeDir, config: 'debug', sdks: none });
  assert.equal(fs.existsSync(app), false);
  assert.notDeepEqual(iosSdkArgs({ treeDir, sdks: none }), iosSdkArgs({ treeDir, sdks: some }));
});

test('a build in GitHub Actions needs its frameworks committed, or a workflow that names folders for them', () => {
  const plugins = [{ name: 'a', ios: part({ frameworks: [{ path: 'A.framework', from: 'https://a' }] }) }];
  const remote = (isTracked, workflow) => checkRemoteSdks({ projectDir: root, plugins, isTracked, workflow });
  assert.throws(() => remote(() => false, ''), /git does not track.*https:\/\/a/s);
  remote(() => true, '');
  remote(() => false, 'env: { N2BUILD_FRAMEWORK_DIRS: sdks }');
});
