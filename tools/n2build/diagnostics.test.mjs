// What n2build reads out of a plugin's compilers (lib/diagnostics.mjs), and installing over a library in use
// Run: node --test tools/n2build/diagnostics.test.mjs
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';

import { DiagnosticReader, diagnosticText, parseDiagnostic } from './lib/diagnostics.mjs';
import { buildPlugins, installPlugin } from './lib/plugins.mjs';
import { Reporter } from './lib/report.mjs';

const tmp = () => fs.mkdtempSync(path.join(os.tmpdir(), 'n2build-diagnostics-'));

function write(file, content = 'x') {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, content);
  return file;
}

function read(folders, lines, projectDir) {
  const found = [];
  const reader = new DiagnosticReader({ projectDir, folders, onDiagnostic: (diagnostic) => found.push(diagnostic) });
  for (const line of lines) typeof line === 'string' ? reader.read('stdout', line) : reader.read(...line);
  reader.end();
  return found;
}

test('a line of each compiler', () => {
  for (const [line, expected] of [
    // dotnet, as dotnet publish prints it through Ninja and through MSBuild
    ["C:\\game\\plugins\\ship\\src\\Dice.cs(10,5): error CS0246: The type 'Missing' could not be found [C:\\game\\plugins\\ship\\ship.csproj]",
      { severity: 'error', file: 'C:\\game\\plugins\\ship\\src\\Dice.cs', line: 10, column: 5, code: 'CS0246', message: "The type 'Missing' could not be found", project: 'C:\\game\\plugins\\ship\\ship.csproj' }],
    ['  1>/g/a.cs(3,1,3,9): warning CS0168: unused [/g/a.csproj::TargetFramework=net10.0] [/g/build/a.vcxproj]',
      { severity: 'warning', file: '/g/a.cs', line: 3, column: 1, code: 'CS0168', message: 'unused', project: '/g/a.csproj' }],
    ["/g/a.cs(4,2): error CS1002: ; expected", { severity: 'error', file: '/g/a.cs', line: 4, column: 2, code: 'CS1002', message: '; expected' }],
    // A folder with parentheses, as Windows has
    ['C:\\Program Files (x86)\\g\\a.cs(4,2): error CS1002: ; expected', { severity: 'error', file: 'C:\\Program Files (x86)\\g\\a.cs', line: 4, column: 2, code: 'CS1002', message: '; expected' }],
    // An error with no file of its own
    ['CSC : error CS5001: Program does not contain a static Main [/g/a.csproj]', { severity: 'error', tool: 'CSC', code: 'CS5001', message: 'Program does not contain a static Main', project: '/g/a.csproj' }],
    ['ship.obj : error LNK2019: unresolved external symbol foo', { severity: 'error', tool: 'ship.obj', code: 'LNK2019', message: 'unresolved external symbol foo' }],
    ['LINK : fatal error LNK1104: cannot open file \'ship.dll\'', { severity: 'error', tool: 'LINK', code: 'LNK1104', message: 'cannot open file \'ship.dll\'' }],
    ['/g/a.csproj : error NU1101: Unable to find package X', { severity: 'error', tool: '/g/a.csproj', code: 'NU1101', message: 'Unable to find package X' }],
    // MSVC, GCC and Clang
    ["D:\\g\\ship.cpp(3): fatal error C1083: Cannot open include file: 'x.h': No such file or directory", { severity: 'error', file: 'D:\\g\\ship.cpp', line: 3, code: 'C1083', message: "Cannot open include file: 'x.h': No such file or directory" }],
    ["../src/ship.cpp:12:5: error: 'x' was not declared in this scope", { severity: 'error', file: '../src/ship.cpp', line: 12, column: 5, message: "'x' was not declared in this scope" }],
    ['C:/g/ship.cpp:12:5: warning: unused variable \'x\' [-Wunused-variable]', { severity: 'warning', file: 'C:/g/ship.cpp', line: 12, column: 5, code: '-Wunused-variable', message: 'unused variable \'x\'' }],
    ['ship.cpp:7: fatal error: x.h: No such file or directory', { severity: 'error', file: 'ship.cpp', line: 7, message: 'x.h: No such file or directory' }],
  ]) assert.deepEqual(parseDiagnostic(line), expected, line);
});

test('lines that are no diagnostic', () => {
  for (const line of [
    '', 'ninja: build stopped: subcommand failed.', '    0 Error(s)', '-- Configuring done (1.9s)', 'FAILED: csharp/ship.dll ',
    "ship.cpp:12:5: note: declared here", 'ship.cpp: In function \'int main()\':', '  Restored /g/a.csproj (in 256 ms).',
    'error: something with no place', `/g/a.cs(4,2): error CS1002: ${'x'.repeat(9000)}`,
  ]) assert.equal(parseDiagnostic(line), null, line.slice(0, 80));
});

test('files are named from the project, each diagnostic is given once', () => {
  const projectDir = tmp();
  const plugin = path.join(projectDir, 'plugins', 'ship');
  const file = write(path.join(plugin, 'src', 'Dice.cs'));
  const csproj = write(path.join(plugin, 'ship.csproj'));
  const outside = write(path.join(tmp(), 'n2plugin.hpp'));
  const dice = { severity: 'error', file: 'plugins/ship/src/Dice.cs', line: 1, column: 2, code: 'CS1', message: 'm' };
  // MSBuild writes them again in its summary
  assert.deepEqual(read([], [`${file}(1,2): error CS1: m [${csproj}]`, `${file}(1,2): error CS1: m [${csproj}]`], projectDir), [dice]);
  // Relative: from the project file's folder, else from the folders given
  assert.deepEqual(read([], [`${path.join('src', 'Dice.cs')}(1,2): error CS1: m [${csproj}]`], projectDir), [dice]);
  assert.deepEqual(read([projectDir, plugin], ['src/Dice.cs(1,2): error CS1: m'], projectDir), [dice]);
  assert.deepEqual(read([], [`${csproj} : error NU1: m`], projectDir), [{ severity: 'error', file: 'plugins/ship/ship.csproj', code: 'NU1', message: 'm' }]);
  assert.deepEqual(read([], [`${outside}:4:1: warning: w`], projectDir), [{ severity: 'warning', file: outside, line: 4, column: 1, message: 'w' }]);
  // Not there: no place to open, and the name is kept in the message
  assert.deepEqual(read([plugin], ['src/Gone.cs(1,2): error CS1: m', 'CSC : error CS2: n'], projectDir),
    [{ severity: 'error', code: 'CS1', message: 'src/Gone.cs: m' }, { severity: 'error', code: 'CS2', message: 'CSC: n' }]);
  assert.equal(diagnosticText(dice), 'plugins/ship/src/Dice.cs(1,2): error CS1: m');
  assert.equal(diagnosticText({ severity: 'error', message: 'm' }), 'error: m');
});

test('a project opened through a link still names its own files', () => {
  const real = tmp();
  const file = write(path.join(real, 'plugins', 'ship', 'a.cs'));
  const link = path.join(tmp(), 'link');
  fs.symlinkSync(real, link, 'junction');
  assert.equal(read([], [`${file}(1,2): error CS1: m`], link)[0].file, 'plugins/ship/a.cs');
  assert.equal(read([], [`${path.join(link, 'plugins', 'ship', 'a.cs')}(1,2): error CS1: m`], real)[0].file, 'plugins/ship/a.cs');
});

test('a CMake message: its lines joined, its file from the plugin\'s sources', () => {
  const projectDir = tmp();
  const plugin = path.join(projectDir, 'plugins', 'ship');
  write(path.join(plugin, 'CMakeLists.txt'));
  const lines = ['CMake Error at CMakeLists.txt:12 (message):', '  The C# plugin needs the .NET SDK, which is', '  not on the PATH', '', '  Install it.', '',
    'Call Stack (most recent call first):', '  CMakeLists.txt:3 (include)', ''].map((line) => ['stderr', line]);
  // The other stream comes in between
  lines.splice(2, 0, ['stdout', '-- Detecting']);
  const expected = { severity: 'error', file: 'plugins/ship/CMakeLists.txt', line: 12, message: 'The C# plugin needs the .NET SDK, which is not on the PATH\nInstall it.' };
  assert.deepEqual(read([plugin], lines, projectDir), [expected]);
  // The output may end with it, or another may follow
  assert.deepEqual(read([plugin], ['CMake Error at CMakeLists.txt:12 (message):', '  a', '', 'CMake Warning (dev) at CMakeLists.txt:13:', '  b'], projectDir),
    [{ ...expected, message: 'a' }, { ...expected, severity: 'warning', line: 13, message: 'b' }]);
});

test('building a plugin reports the diagnostics beside the log, and the failure names the first error', async () => {
  const projectDir = tmp();
  const file = write(path.join(projectDir, 'plugins', 'ship', 'src', 'Dice.cs'));
  const buildDir = path.join(projectDir, 'tree');
  const plan = { name: 'ship', kind: 'build', system: 'linux', file: 'libship.so', library: path.join(buildDir, 'out', 'libship.so'), runtime: [], buildDir, outDir: path.join(buildDir, 'out'),
    runtimeDir: path.join(buildDir, 'n2runtime'), configureArgs: ['-S'], buildArgs: ['--build'] };
  const build = async (output, code, options = { projectDir }) => {
    const lines = [];
    const reporter = new Reporter({ json: true, out: (line) => lines.push(JSON.parse(line)), err: () => {} });
    const run = async (_command, args, { reporter: out }) => {
      if (args[0] !== '--build') return 0;
      for (const line of output) out.log('stdout', line);
      return code;
    };
    const error = await buildPlugins({ plans: [plan], cmake: 'cmake', env: {}, reporter, run, ...options }).then(() => null, (e) => e.message);
    return { error, logged: lines.filter((line) => line.type === 'log').length, diagnostics: lines.filter((line) => line.type === 'diagnostic') };
  };
  const one = `${file}(1,2): error CS1: first`;
  const failed = await build([one, `${file}(3,4): warning CS2: w`, `${file}(5,6): error CS3: second`], 1);
  assert.equal(failed.error, "The plugin 'ship' failed to build (2 errors, the first: plugins/ship/src/Dice.cs(1,2): error CS1: first)");
  assert.equal(failed.logged, 3, 'the lines are in the log as well');
  assert.deepEqual(failed.diagnostics.map(({ plugin, severity, line }) => [plugin, severity, line]), [['ship', 'error', 1], ['ship', 'warning', 3], ['ship', 'error', 5]]);
  assert.match((await build([one], 1)).error, /\(1 error: plugins\/ship\/src\/Dice\.cs\(1,2\): error CS1: first\)$/);
  assert.match((await build(['no reason'], 7)).error, /\(exit code 7; see the log above\)$/);
  assert.deepEqual((await build([one], 1, {})).diagnostics, [], 'only where the project is known');
});

test('without --json a diagnostic is in the log alone', () => {
  const said = [];
  new Reporter({ out: (line) => said.push(line), err: (line) => said.push(line) }).diagnostic('ship', { severity: 'error', message: 'm' });
  assert.deepEqual(said, []);
});

test('installing over a library that is loaded: it is moved aside, and deleted once it can be', () => {
  const projectDir = tmp();
  write(path.join(projectDir, 'plugins', 'a', 'CMakeLists.txt'));
  const source = write(path.join(projectDir, 'built.dll'), 'new');
  const folder = path.join(projectDir, 'plugins', 'a', 'bin', 'windows-x86_64');
  const target = write(path.join(folder, 'a.dll'), 'loaded');
  // As Windows does: a loaded library can be renamed, not replaced
  const windows = (from, to) => {
    if (fs.existsSync(to)) throw Object.assign(new Error('in use'), { code: 'EPERM' });
    fs.renameSync(from, to);
  };
  const install = (rename) => installPlugin({ projectDir, name: 'a', folder: 'windows-x86_64', file: 'a.dll', source, rename });
  assert.equal(install(windows), target);
  assert.equal(fs.readFileSync(target, 'utf8'), 'new');
  assert.equal(fs.readFileSync(`${target}.n2old-1`, 'utf8'), 'loaded');
  // What nobody uses any more goes; a file that only looks like it stays
  write(`${target}.n2old-mine`);
  install(fs.renameSync);
  assert.deepEqual(fs.readdirSync(folder).sort(), ['a.dll', 'a.dll.n2old-mine']);

  // The new one can't be put there: the old one is back in its place
  const broken = (from, to) => {
    if (from.endsWith('.n2new')) throw Object.assign(new Error('no'), { code: 'EACCES' });
    fs.renameSync(from, to);
  };
  assert.throws(() => install(broken), /could not be written \(EACCES\)/);
  assert.equal(fs.readFileSync(target, 'utf8'), 'new');
  assert.deepEqual(fs.readdirSync(folder).sort(), ['a.dll', 'a.dll.n2old-mine']);
});
