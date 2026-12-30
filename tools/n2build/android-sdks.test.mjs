// What native plugins bring of Android's own (lib/android-sdks.mjs): the manifest's android part, the plan and the lock. The
// Gradle part runs in CI's android job on tests/projects/android_sdk
//   node --test tools/n2build/android-sdks.test.mjs
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { test } from 'node:test';

import { ANDROID_LIBRARY_LOCK, fileChanges, libraryChanges, libraryLockError, planAndroidSdks, readAndroidPart, readLibraryLock, writeAndroidSdks, writeLibraryLock } from './lib/android-sdks.mjs';

const root = fs.mkdtempSync(path.join(os.tmpdir(), 'n2build-sdks-'));
process.on('exit', () => fs.rmSync(root, { recursive: true, force: true }));
let count = 0;
function project(files) {
  const dir = path.join(root, String(++count));
  for (const [name, text] of Object.entries(files)) {
    const file = path.join(dir, 'plugins', ...name.split('/'));
    fs.mkdirSync(path.dirname(file), { recursive: true });
    fs.writeFileSync(file, text);
  }
  return dir;
}
const part = (value) => readAndroidPart(value, (why) => { throw new Error(why); });
const plan = (dir, plugins, values) => planAndroidSdks({ projectDir: dir, values, plugins: Object.entries(plugins).map(([name, { settings, ...android }]) => ({ name, android: part(android), settings })) });

test('the android part names exact libraries, files in the plugin and nothing else', () => {
  assert.equal(part(undefined), null);
  assert.deepEqual(part({}), { dependencies: [], libraries: [], javaDirs: [], manifest: null, namespace: null });
  for (const text of ['com.a:b:1.2.3', 'com.google.android.gms:play-services-ads:23.6.0', 'a:b:1.0-rc01']) assert.deepEqual(part({ dependencies: [text] }).dependencies, [text]);
  for (const text of ['com.a:b', 'com.a:b:1.+', 'com.a:b:[1,2)', 'com.a:b:latest.release', 'com.a:b:1.0-SNAPSHOT', 'com.a:b:1.0@aar', "com.a:b:1'", '']) {
    assert.throws(() => part({ dependencies: [text] }), /is no exact library/, text);
  }
  for (const [value, why] of [[[], /must be an object/], [{ repositories: ['x'] }, /android\.repositories: not one of/], [{ libraries: 'a.aar' }, /must be a list/], [{ libraries: ['../a.aar'] }, /no \.aar/],
    [{ libraries: ['a.so'] }, /no \.aar/], [{ javaDirs: ['/java'] }, /no folder/], [{ javaDirs: ['C:/java'] }, /no folder/], [{ manifest: 'a/../../b.xml' }, /android\.manifest/],
    [{ namespace: 'ads' }, /android\.namespace/], [{ namespace: 'com.new' }, /android\.namespace/]]) {
    assert.throws(() => part(value), why, JSON.stringify(value));
  }
});

test('a plugin with Java or a manifest is a module; libraries and dependencies are the app\'s', () => {
  const dir = project({ 'ads/java/com/a/A.java': 'x', 'ads/M.xml': '<meta android:value="${appId}" b="${applicationId}"/>', 'ads/libs/a.aar': 'aar', 'jar/j.jar': 'jar' });
  const sdks = plan(dir, {
    ads: { settings: { appId: {} }, javaDirs: ['java'], manifest: 'M.xml', libraries: ['libs/a.aar'], dependencies: ['c:d:1'] },
    jar: { libraries: ['j.jar'], dependencies: ['c:d:1'] },
    plain: {},
  }, { ads: { appId: 'x' } });
  assert.deepEqual(sdks.modules.map((module) => [module.name, module.namespace, module.placeholders]), [['n2plugin-ads', 'com.n2engine.plugin.ads', { appId: 'x' }]]);
  assert.deepEqual([sdks.dependencies, Object.keys(sdks.files), sdks.placeholders], [['c:d:1'], ['plugins/ads/libs/a.aar', 'plugins/jar/j.jar'], { appId: 'x' }]);
  assert.equal(plan(dir, { plain: {} }), null);
  assert.equal(plan(dir, {}), null);
});

test('no plugin gets another\'s setting: a manifest\'s key must be set, and the app has only what all agree on', () => {
  const dir = project({ 'a/M.xml': '"${id}"', 'b/M.xml': '' });
  const both = (a, b) => plan(dir, { a: { settings: { id: {} } , libraries: [], javaDirs: [], dependencies: ['x:y:1'] }, b: { settings: { id: {} }, manifest: 'M.xml' } }, { a, b }).placeholders;
  assert.deepEqual(both({ id: '1' }, { id: '1' }), { id: '1' });
  assert.deepEqual(both({ id: '1' }, { id: '2' }), {});
  assert.deepEqual(both({}, { id: '2' }), {});
  assert.deepEqual(both({ id: '1' }, {}), {});
  assert.throws(() => plan(dir, { a: { settings: { id: {} }, manifest: 'M.xml' } }), /uses \$\{id\}, which the project does not set \(build\.pluginSettings\.a\.id\)/);
  assert.throws(() => plan(dir, { a: { manifest: 'M.xml' } }), /uses \$\{id\}, which is no setting of the plugin/);
  assert.throws(() => plan(dir, { b: { settings: { n2Icon: {} }, manifest: 'M.xml' } }, { b: { n2Icon: 'x' } }), /may be called n2Icon/);
});

test('refused: a bad or shared namespace, Kotlin, what is missing or leads outside', () => {
  const dir = project({ 'a-b/M.xml': '', 'a_b/M.xml': '', '3d/M.xml': '', 'new/M.xml': '', 'k/java/A.kt': '', 'out/x': '' });
  assert.throws(() => plan(dir, { 'a-b': { manifest: 'M.xml' }, a_b: { manifest: 'M.xml' } }), /'a-b' and 'a_b' have the same Android namespace/);
  for (const name of ['3d', 'new']) {
    assert.throws(() => plan(dir, { [name]: { manifest: 'M.xml' } }), /needs another Android namespace/);
    assert.equal(plan(dir, { [name]: { manifest: 'M.xml', namespace: 'com.x.y' } }).modules[0].namespace, 'com.x.y');
  }
  assert.throws(() => plan(dir, { 'a-b': { manifest: 'M.xml', namespace: 'com.n2engine.player' } }), /needs another/);
  assert.throws(() => plan(dir, { k: { javaDirs: ['java'] } }), /Kotlin is not compiled/);
  assert.throws(() => plan(dir, { k: { libraries: ['sdk.aar'] } }), /needs plugins\/k\/sdk\.aar, which is not there/);
  fs.mkdirSync(path.join(dir, 'elsewhere'));
  fs.symlinkSync(path.join(dir, 'elsewhere'), path.join(dir, 'plugins', 'out', 'java'), 'junction');
  assert.throws(() => plan(dir, { out: { javaDirs: ['java'] } }), /leads outside plugins\/out/);
});

test('the lock: what is new, gone, or has another version or checksum is named', () => {
  const locked = { 'a:b:1': { 'b.jar': '1' }, 'a:c:1': { 'c.jar': '1' }, 'a:d:1': { 'd.jar': '1' }, 'a:e:1': { 'e.jar': '1' } };
  assert.deepEqual(libraryChanges(locked, structuredClone(locked)), []);
  assert.deepEqual(libraryChanges(locked, { 'a:b:1': { 'b.jar': '2' }, 'a:c:2': { 'c.jar': '1' }, 'a:d:1': { 'd.jar': '1' }, 'a:f:1': {} }),
    ['a:b:1 has another checksum than the lock\'s', 'a:c is now 2, not 1', 'a:f:1 is new', 'a:e:1 is no longer used']);
  assert.deepEqual(fileChanges({ x: '1', y: '1', z: '1' }, { x: '1', y: '2', w: '1' }), ['w is new', 'y has another checksum than the lock\'s', 'z is no longer used']);
  assert.match(libraryLockError(['a is new'], false).message, /no plugins\/n2plugins\.android\.lock\.json yet:\n {2}a is new\n.*--accept-dependencies/s);
  const dir = project({ 'a/x': '' });
  assert.equal(readLibraryLock(dir), null);
  writeLibraryLock(dir, { libraries: locked, files: { x: '1' } });
  assert.deepEqual(readLibraryLock(dir), { libraries: locked, files: { x: '1' } });
  fs.writeFileSync(path.join(dir, 'plugins', ANDROID_LIBRARY_LOCK), '{"format": 2}');
  assert.throws(() => readLibraryLock(dir), /does not know/);
});

test('the Gradle tree gets the plugins as data, and nothing of the build before', () => {
  const dir = project({ 'ads/java/A.java': '' });
  const gradleDir = path.join(dir, 'gradle');
  const template = path.join(import.meta.dirname, '..', '..', 'players', 'android');
  const write = (sdks) => writeAndroidSdks({ gradleDir, template, sdks, lock: null, accept: false });
  fs.mkdirSync(gradleDir);
  write(plan(dir, { ads: { javaDirs: ['java'] } }));
  const data = JSON.parse(fs.readFileSync(path.join(gradleDir, 'n2plugins.json'), 'utf8'));
  assert.deepEqual([data.modules[0].name, data.accept, data.lock], ['n2plugin-ads', false, null]);
  assert.deepEqual(fs.readdirSync(path.join(gradleDir, 'plugins', 'n2plugin-ads')).sort(), ['AndroidManifest.xml', 'build.gradle']);
  write(null);
  assert.deepEqual(fs.readdirSync(gradleDir), []);
});
