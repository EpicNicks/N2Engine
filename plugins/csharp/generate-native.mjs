// Writes the C# form of plugins/include/n2plugin.h (docs/scripting-lua.html#native-csharp), so that the two cannot differ:
//
//   node plugins/csharp/generate-native.mjs            after every change of n2plugin.h; commit the result
//   node plugins/csharp/generate-native.mjs --check    exits 1 when a committed file is stale (CI)
//
//   plugins/csharp/Native.g.cs           the constants, structs and tables of functions, under their C names
//   tests/csharp-plugin/src/Layout.g.cs  every size and offset as the C# compiler has it, and
//   tests/csharp-plugin/Layout.g.h       as the C compiler has it: harness.c compares the two
//
// It reads the C that n2plugin.h is written in, not C at large, and stops at anything it does not know.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
const HEADER = path.join(root, 'plugins', 'include', 'n2plugin.h');

const SCALARS = { void: 'void', char: 'byte', int: 'int', float: 'float', double: 'double', int32_t: 'int', uint32_t: 'uint', int64_t: 'long', uint64_t: 'ulong', uint8_t: 'byte' };
const KEYWORDS = new Set(['as', 'object', 'fixed', 'in', 'out', 'ref', 'params', 'string', 'base', 'event', 'lock', 'checked', 'is', 'operator']);
const escape = (name) => (KEYWORDS.has(name) ? `@${name}` : name);

/** {constants, structs}: a struct is {name, union, members: [{name, type, count}]}, types in C# */
export function parseHeader(source) {
  const text = source.replaceAll('\r\n', '\n').replace(/\/\*[\s\S]*?\*\//g, ' ');
  const end = text.indexOf('#if defined(_WIN32)');
  if (end < 0) throw new Error('n2plugin.h: the export macros are not where this script expects them');

  const constants = [];
  for (const [, name, value] of text.slice(0, end).matchAll(/^#define (N2_\w+)[ \t]+(\S.*?)[ \t]*$/gm)) {
    if (!/^[\w() *]+$/.test(value)) throw new Error(`n2plugin.h: the value of ${name} is not understood: ${value}`);
    // Without a u it is an int: the codes, log levels and planes
    constants.push({ name, type: /^\d+$/.test(value) ? 'int' : 'uint', value: value.replace(/(0[xX][0-9a-fA-F]+|\d+)u/g, '$1u') });
  }

  const code = text.slice(0, end).replace(/^[ \t]*#.*$/gm, '').replace(/extern "C" \{/, '');
  const types = new Map(Object.entries(SCALARS));
  const structs = [];

  const typeOf = (c) => {
    const pointers = (c.match(/\*/g) ?? []).length;
    const name = c.replace(/\*/g, ' ').split(/\s+/).filter((word) => word && word !== 'const' && word !== 'struct').join(' ');
    const type = types.get(name);
    if (!type) throw new Error(`n2plugin.h: the type '${c.trim()}' is not understood`);
    return type + '*'.repeat(pointers);
  };
  const functionType = (result, parameters) => {
    const list = parameters.split(',').map((parameter) => {
      const [, type, , array] = /^\s*([\s\S]*?)(\w+)\s*(\[\d+\])?\s*$/.exec(parameter) ?? [];
      if (!type?.trim()) throw new Error(`n2plugin.h: the parameter '${parameter.trim()}' is not understood`);
      return typeOf(type) + (array ? '*' : '');
    });
    return `delegate* unmanaged[Cdecl]<${[...list, typeOf(result)].join(', ')}>`;
  };
  const membersOf = (body, owner) => {
    const members = [];
    const rest = body.replace(/union\s*\{([^{}]*)\}\s*(\w+)\s*;/g, (_, inner, name) => {
      const type = `${owner}_${name}`;
      structs.push({ name: type, union: true, nested: { owner, member: name }, members: membersOf(inner, type) });
      types.set(type, type);
      return `${type} ${name};`;
    });
    for (const statement of rest.split(';').map((s) => s.trim()).filter(Boolean)) {
      const pointer = /^([\s\S]*?)\(\s*\*\s*(\w+)\s*\)\s*\(([\s\S]*)\)$/.exec(statement);
      if (pointer) {
        members.push({ name: pointer[2], type: functionType(pointer[1], pointer[3]) });
        continue;
      }
      const [first, ...others] = statement.split(',').map((part) => part.trim());
      const [, type, name, count] = /^([\s\S]*?)(\w+)\s*(?:\[(\d+)\])?$/.exec(first) ?? [];
      if (!type?.trim()) throw new Error(`n2plugin.h: the member '${statement}' of ${owner} is not understood`);
      members.push({ name, type: typeOf(type), count: count ? Number(count) : undefined });
      for (const other of others) {
        if (!/^\w+$/.test(other)) throw new Error(`n2plugin.h: the member '${statement}' of ${owner} is not understood`);
        members.push({ name: other, type: typeOf(type) });
      }
    }
    return members;
  };

  // One declaration at a time, in the header's order: a type is declared before it is used
  let rest = code;
  for (;;) {
    rest = rest.trim();
    if (!rest || rest === '}') break;
    let match;
    if ((match = /^typedef (struct|union) (\w+)\s*\{([\s\S]*?)\n\} (\w+);/.exec(rest))) {
      const [, kind, tag, body, name] = match;
      if (tag !== name) throw new Error(`n2plugin.h: struct ${tag} is called ${name}`);
      const members = membersOf(body, name);
      structs.push({ name, union: kind === 'union', members });
      types.set(name, name);
    } else if ((match = /^typedef ([\w ]+?)\(\*(\w+)\)\(([^()]*)\);/.exec(rest))) {
      types.set(match[2], functionType(match[1], match[3]));
    } else if ((match = /^typedef (\w+) (\w+);/.exec(rest))) {
      types.set(match[2], typeOf(match[1]));
    } else {
      throw new Error(`n2plugin.h: this declaration is not understood:\n${rest.slice(0, 200)}`);
    }
    rest = rest.slice(match[0].length);
  }
  return { constants, structs };
}

const PRIMITIVE = new Set(['byte', 'int', 'uint', 'long', 'ulong', 'float', 'double']);
const NOTE = '// Written by plugins/csharp/generate-native.mjs from plugins/include/n2plugin.h. Do not edit.\n';

export function writeNative({ constants, structs }) {
  const lines = [NOTE + '#nullable enable', '#pragma warning disable CS8981 // the C names', 'using System.Runtime.CompilerServices;',
    'using System.Runtime.InteropServices;', '', 'namespace N2.Native;', '',
    '/// <summary>The constants of n2plugin.h</summary>', 'public static class C', '{'];
  for (const { name, type, value } of constants) lines.push(`    public const ${type} ${name} = ${value};`);
  lines.push('}');
  for (const { name, union, members } of structs) {
    const arrays = members.filter((member) => member.count && !PRIMITIVE.has(member.type));
    lines.push('', `[StructLayout(LayoutKind.${union ? 'Explicit' : 'Sequential'})]`, `public unsafe struct ${name}`, '{');
    for (const member of members) {
      const offset = union ? '[FieldOffset(0)] ' : '';
      if (!member.count) lines.push(`    ${offset}public ${member.type} ${escape(member.name)};`);
      else if (PRIMITIVE.has(member.type)) lines.push(`    ${offset}public fixed ${member.type} ${escape(member.name)}[${member.count}];`);
      else lines.push(`    ${offset}public ${member.name}_array ${escape(member.name)};`);
    }
    for (const member of arrays) lines.push('', `    [InlineArray(${member.count})]`, `    public struct ${member.name}_array`, '    {', `        private ${member.type} _first;`, '    }');
    lines.push('}');
  }
  lines.push('', '#if N2_CSHARP_MONO', "// Mono's interpreter calls C through a function made for the call's shape. The build makes one for each delegate marked this way,",
    '// so there is one here for each shape in the tables above (N2CSharpMono.targets keeps them). Nothing uses the delegates.', 'internal static class MonoSignatures', '{');
  signaturesOf(structs).forEach(([result, ...parameters], index) => {
    lines.push(`    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] internal delegate ${result} S${index}(${parameters.map((type, at) => `${type} a${at}`).join(', ')});`);
  });
  lines.push('}', '#endif');
  return `${lines.join('\n')}\n`;
}

/** The distinct shapes of the tables' functions, and of the functions they take or give, as [result, ...parameters]: a pointer is
 * an int, as WebAssembly has it */
export function signaturesOf(structs) {
  const shapes = new Map();
  const start = 'delegate* unmanaged[Cdecl]<';
  // The type at the start of text, and what follows it
  const take = (text) => {
    if (!text.startsWith(start)) {
      const end = text.search(/[,>]|$/);
      return [text.slice(0, end), text.slice(end)];
    }
    let rest = text.slice(start.length);
    const types = [];
    for (;;) {
      const [type, after] = take(rest);
      types.push(type.trim());
      if (after[0] === '>') {
        const shape = types.map((t) => (/\*/.test(t) || t === 'uint' ? 'int' : t === 'ulong' ? 'long' : t));
        const signature = [shape.at(-1), ...shape.slice(0, -1)];
        shapes.set(signature.join(), signature);
        return ['void*', after.slice(1)];
      }
      rest = after.slice(1).trimStart();
    }
  };
  for (const { members } of structs) for (const { type } of members) take(type);
  return [...shapes].sort(([a], [b]) => (a < b ? -1 : 1)).map(([, signature]) => signature);
}

/** Each struct and member as [label, C expression of the offset, C expression of the size] */
export function writeLayouts({ structs }) {
  const c = [NOTE + '/* {"struct.member", offset, size}; a struct itself has its alignment for an offset */', 'static const n2_layout_entry N2_LAYOUT[] = {'];
  const cs = [NOTE + 'using N2.Native;', '', 'static unsafe partial class Layout', '{',
    '    private struct Aligned<T> where T : unmanaged { public byte First; public T Value; }', '',
    '    private static void All()', '    {'];
  for (const { name, nested, members } of structs) {
    // The type of an unnamed union: reached through the member that has it
    const at = nested ? `((${nested.owner} *)0)->${nested.member}` : null;
    if (!nested) c.push(`    {"${name}", N2_ALIGNOF(${name}), sizeof(${name})},`);
    cs.push('        {', `            ${name} s = default;`, '            byte* at = (byte*)&s;');
    if (!nested) cs.push(`            Aligned<${name}> a = default;`, `            Add("${name}", (byte*)&a.Value - (byte*)&a, sizeof(${name}));`);
    for (const { name: member, count } of members) {
      const label = `${nested ? `${nested.owner}.${nested.member}` : name}.${member}`;
      if (nested) c.push(`    {"${label}", offsetof(${nested.owner}, ${nested.member}.${member}) - offsetof(${nested.owner}, ${nested.member}), sizeof(${at}.${member})},`);
      else c.push(`    {"${label}", offsetof(${name}, ${member}), sizeof(((${name} *)0)->${member})},`);
      const field = `s.${escape(member)}`;
      const type = structs.find((s) => s.name === name).members.find((m) => m.name === member).type;
      const fixed = count && PRIMITIVE.has(type);
      cs.push(`            Add("${label}", (byte*)${fixed ? '' : '&'}${field} - at, ${fixed ? `sizeof(${type}) * ${count}` : `sizeof(${count ? `${name}.${member}_array` : type})`});`);
    }
    cs.push('        }');
  }
  c.push('};');
  cs.push('    }', '}');
  return { c: `${c.join('\n')}\n`, cs: `${cs.join('\n')}\n` };
}

/** The generated files' paths and contents */
export function generate(source) {
  const parsed = parseHeader(source);
  const layouts = writeLayouts(parsed);
  return new Map([
    [path.join(root, 'plugins', 'csharp', 'Native.g.cs'), writeNative(parsed)],
    [path.join(root, 'tests', 'csharp-plugin', 'src', 'Layout.g.cs'), layouts.cs],
    [path.join(root, 'tests', 'csharp-plugin', 'Layout.g.h'), layouts.c],
  ]);
}

if (import.meta.url === pathToFileURL(process.argv[1] ?? '').href) {
  const check = process.argv.includes('--check');
  let stale = 0;
  for (const [file, content] of generate(fs.readFileSync(HEADER, 'utf8'))) {
    const old = fs.existsSync(file) ? fs.readFileSync(file, 'utf8') : '';
    if (old.replaceAll('\r\n', '\n') === content) continue;
    const shown = path.relative(root, file).replaceAll('\\', '/');
    if (check) {
      console.error(`${shown} is stale: run node plugins/csharp/generate-native.mjs and commit the result`);
      stale = 1;
    } else {
      // In the endings the checkout has (.gitattributes: native), as the header does
      fs.writeFileSync(file, fs.readFileSync(HEADER, 'utf8').includes('\r\n') ? content.replaceAll('\n', '\r\n') : content);
      console.log(`wrote ${shown}`);
    }
  }
  process.exitCode = stale;
}
