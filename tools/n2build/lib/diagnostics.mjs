// What a plugin's compilers said, with file and line, read from their output (docs/build-targets.html#json):
//   parseDiagnostic    one line of dotnet/MSBuild, MSVC, GCC or Clang
//   DiagnosticReader   a build's lines, CMake's messages over several lines included: each diagnostic once, its file found
import fs from 'node:fs';
import path from 'node:path';

// The longest line looked at: a compiler's own messages are far shorter
const MAX_LINE = 8000;

const severityOf = (word) => (word.endsWith('error') ? 'error' : 'warning');

// Dice.cs(10,5): error CS0246: text [C:\game\plugins\ship\ship.csproj]     ship.cpp(3): fatal error C1083: text
const MSBUILD = /^\s*(?:\d+>)?\s*(\S.*?)\((\d+)(?:,(\d+))?(?:,\d+,\d+|-\d+)?\)\s*:\s+(fatal error|error|warning)(?:\s+([A-Za-z]+\d+))?\s*:\s*(.*)$/;
// CSC : error CS5001: text     ship.obj : error LNK2019: text     C:\game\plugins\ship\ship.csproj : error NU1101: text
const MSBUILD_NO_LINE = /^\s*(?:\d+>)?\s*(\S.*?)\s*:\s+(fatal error|error|warning)\s+([A-Za-z]+\d+)\s*:\s*(.*)$/;
// src/ship.cpp:12:5: error: text [-Werror=unused]
const GNU = /^(\S.*?):(\d+):(?:(\d+):)?\s+(fatal error|error|warning):\s+(.*)$/;
// The project MSBuild was building, after the message (once per project it went through)
const PROJECT = /\s+\[([^[\]]+\.[a-z]*proj)(?:::[^\]]*)?\]\s*$/i;
// CMake Error at CMakeLists.txt:12 (message):     its text follows, indented
const CMAKE = /^CMake (Error|Warning)(?: \(dev\))? at (.+?):(\d+)(?: \([^()]*\))?:\s*$/;

/**
 * The diagnostic a line holds, or null. file is as the tool wrote it; project is the .csproj a relative one is from. tool
 * is set for a line that names no line of a file (CSC, LINK, an object file, a project)
 * @returns {{severity: 'error'|'warning', file?: string, line?: number, column?: number, code?: string, message: string, project?: string, tool?: string} | null}
 */
export function parseDiagnostic(line) {
  if (line.length > MAX_LINE) return null;
  let text = line.trimEnd();
  let project;
  for (let match = PROJECT.exec(text); match; match = PROJECT.exec(text)) {
    text = text.slice(0, match.index);
    project = match[1]; // the innermost: the one whose compiler spoke
  }
  const from = project ? { project } : {};
  let match = MSBUILD.exec(text);
  if (match) {
    return { severity: severityOf(match[4]), file: match[1], line: Number(match[2]), ...(match[3] ? { column: Number(match[3]) } : {}),
      ...(match[5] ? { code: match[5] } : {}), message: match[6], ...from };
  }
  match = GNU.exec(text);
  if (match) {
    const option = /\s+\[(-W[^\]]+)\]$/.exec(match[5]);
    return { severity: severityOf(match[4]), file: match[1], line: Number(match[2]), ...(match[3] ? { column: Number(match[3]) } : {}),
      ...(option ? { code: option[1] } : {}), message: option ? match[5].slice(0, option.index) : match[5] };
  }
  match = MSBUILD_NO_LINE.exec(text);
  if (match) return { severity: severityOf(match[2]), tool: match[1], code: match[3], message: match[4], ...from };
  return null;
}

const isFile = (file) => fs.existsSync(file) && fs.statSync(file).isFile();

/** How a diagnostic reads in one line: plugins/ship/src/Dice.cs(10,5): error CS0246: text */
export function diagnosticText({ severity, file, line, column, code, message }) {
  const where = file ? `${file}${line ? `(${line}${column ? `,${column}` : ''})` : ''}: ` : '';
  return `${where}${severity}${code ? ` ${code}` : ''}: ${message}`;
}

/**
 * Reads the output of one plugin's build. A file inside the project is named from the project's folder, with '/'; another
 * one by its full path; one that is not there is left out, since nothing could open it.
 */
export class DiagnosticReader {
  /** folders: where a relative file name may be from, in the order tried */
  constructor({ projectDir, folders, onDiagnostic }) {
    this.projectDir = path.resolve(projectDir);
    this.folders = folders;
    this.onDiagnostic = onDiagnostic;
    this.seen = new Set();
    this.cmake = {}; // per stream: the CMake message being read
    this.errors = [];
  }

  read(stream, text) {
    const open = this.cmake[stream];
    if (open) {
      if (text.trim() === '' || /^\s/.test(text)) {
        if (text.trim() !== '') open.text.push(text.trim());
        else if (open.text.length > 0) open.text.push('');
        return;
      }
      this.endCMake(stream);
    }
    const start = CMAKE.exec(text);
    if (start) {
      this.cmake[stream] = { severity: start[1].toLowerCase(), file: start[2], line: Number(start[3]), text: [] };
      return;
    }
    const found = parseDiagnostic(text);
    if (found) this.add(found);
  }

  /** The output has ended */
  end() {
    for (const stream of Object.keys(this.cmake)) this.endCMake(stream);
  }

  endCMake(stream) {
    const { text, ...message } = this.cmake[stream];
    delete this.cmake[stream];
    // One line to a paragraph: CMake wraps them
    this.add({ ...message, message: text.join('\n').trim().split(/\n{2,}/).map((paragraph) => paragraph.replaceAll('\n', ' ')).join('\n') });
  }

  add({ severity, file, tool, project, line, column, code, message }) {
    const found = this.find(file ?? tool, project);
    const diagnostic = {
      severity,
      ...(found ? { file: found } : {}),
      ...(found && line ? { line } : {}),
      ...(found && line && column ? { column } : {}),
      ...(code ? { code } : {}),
      // A tool's or an object file's name still says who spoke
      message: found ? message : `${file ?? tool}: ${message}`,
    };
    const key = JSON.stringify(diagnostic);
    if (this.seen.has(key)) return; // MSBuild repeats them at the end
    this.seen.add(key);
    if (severity === 'error') this.errors.push(diagnostic);
    this.onDiagnostic(diagnostic);
  }

  find(name, project) {
    const file = path.isAbsolute(name) ? (isFile(name) ? path.normalize(name) : undefined)
      : [...(project ? [path.dirname(project)] : []), ...this.folders].map((folder) => path.resolve(folder, name)).find(isFile);
    if (!file) return undefined;
    // Both through their links: a project may be opened through one, and a compiler may name the real folder
    const relative = path.relative(fs.realpathSync.native(this.projectDir), fs.realpathSync.native(file));
    const inside = relative !== '' && !path.isAbsolute(relative) && relative.split(path.sep)[0] !== '..';
    return inside ? relative.split(path.sep).join('/') : file;
  }
}
