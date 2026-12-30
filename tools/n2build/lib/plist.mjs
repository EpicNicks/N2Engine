// Property lists as XML (Info.plist), which is all that n2build needs of them: no binary ones, no entities of their own.
//   parsePlist   text -> objects, lists, texts, booleans, and PlistValue for the kinds JSON has not
//   writePlist   the same back, as a document
//   plistInner   the inside of the top dictionary, for a document that has other keys
import { BuildError } from './report.mjs';

const ENTITIES = { amp: '&', lt: '<', gt: '>', quot: '"', apos: "'" };
const PLAIN = ['integer', 'real', 'date', 'data'];
const MAX_DEPTH = 32;

/** An integer, real, date or data, kept as it was written */
export class PlistValue {
  constructor(kind, text) {
    this.kind = kind;
    this.text = text;
  }
}

export function parsePlist(text, where) {
  const fail = (why) => { throw new BuildError(`${where}: ${why}`); };
  if (text.startsWith('bplist')) fail('a binary property list: convert it with plutil -convert xml1');
  if (/<!ENTITY|<!\[CDATA\[/.test(text)) fail('entities of its own and CDATA are not read');
  const source = text.replace(/^\uFEFF/, '').replace(/<!--[\s\S]*?-->/g, '').replace(/<\?[\s\S]*?\?>/g, '').replace(/<!DOCTYPE[^>]*>/, '');
  const tokens = [];
  const pattern = /<(\/?)([A-Za-z]+)((?:\s+[A-Za-z:]+\s*=\s*(?:"[^"]*"|'[^']*'))*)\s*(\/?)>|([^<]+)/gy;
  let match;
  let end = 0;
  while ((match = pattern.exec(source)) !== null) {
    end = pattern.lastIndex;
    if (match[5] !== undefined) tokens.push({ text: match[5] });
    else if (match[4]) tokens.push({ open: match[2] }, { close: match[2] });
    else tokens.push(match[1] ? { close: match[2] } : { open: match[2] });
  }
  if (end !== source.length) fail(`not a property list as XML, near ${JSON.stringify(source.slice(end, end + 30))}`);

  let at = 0;
  const skip = () => { while (tokens[at]?.text !== undefined && tokens[at].text.trim() === '') at++; };
  const decode = (raw) => raw.replace(/&([^;&]*);?/g, (all, name) => {
    const code = /^#x([0-9a-f]{1,6})$/i.test(name) ? parseInt(name.slice(2), 16) : /^#[0-9]{1,7}$/.test(name) ? Number(name.slice(1)) : null;
    if (code !== null && code > 0 && code <= 0x10ffff) return String.fromCodePoint(code);
    return Object.hasOwn(ENTITIES, name) ? ENTITIES[name] : fail(`${all} is no character`);
  });
  const content = (kind) => {
    const inner = tokens[at]?.text !== undefined ? decode(tokens[at++].text) : '';
    if (tokens[at++]?.close !== kind) fail(`<${kind}> is not closed`);
    return inner;
  };
  const value = (depth) => {
    skip();
    const kind = tokens[at++]?.open;
    if (depth > MAX_DEPTH) fail('nested too deep');
    if (kind === 'string') return content(kind);
    if (kind === 'true' || kind === 'false') {
      content(kind);
      return kind === 'true';
    }
    if (PLAIN.includes(kind)) return new PlistValue(kind, content(kind).trim());
    if (kind !== 'dict' && kind !== 'array') fail(kind === undefined ? 'a value is missing' : `<${kind}> is no value of a property list`);
    const list = [];
    const dict = new Map();
    for (;;) {
      skip();
      if (tokens[at]?.close === kind) break;
      if (kind === 'array') {
        list.push(value(depth + 1));
        continue;
      }
      if (tokens[at++]?.open !== 'key') fail('a dictionary has a <key> before each value');
      const key = content('key');
      if (dict.has(key)) fail(`${key} is there twice`);
      dict.set(key, value(depth + 1));
    }
    at++;
    return kind === 'array' ? list : Object.fromEntries(dict);
  };
  skip();
  if (tokens[at++]?.open !== 'plist') fail('no <plist>');
  const result = value(0);
  skip();
  if (tokens[at++]?.close !== 'plist') fail('more than one value in <plist>');
  skip();
  if (at !== tokens.length) fail('text after </plist>');
  return result;
}

const escape = (text) => text.replace(/[&<>]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' })[c]);

function element(value) {
  if (value instanceof PlistValue) return `<${value.kind}>${escape(value.text)}</${value.kind}>`;
  if (typeof value === 'boolean') return `<${value}/>`;
  if (Array.isArray(value)) return `<array>${value.map(element).join('')}</array>`;
  if (typeof value === 'object') return `<dict>${plistInner(value)}</dict>`;
  return `<string>${escape(value)}</string>`;
}

export function plistInner(dict) {
  return Object.entries(dict).map(([key, value]) => `<key>${escape(key)}</key>${element(value)}`).join('\n    ');
}

export function writePlist(dict) {
  return `<?xml version="1.0" encoding="UTF-8"?>\n<plist version="1.0">${element(dict)}</plist>\n`;
}
