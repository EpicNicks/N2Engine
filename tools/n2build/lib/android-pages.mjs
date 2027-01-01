// 16 KB memory pages (docs/android.html#pages): newer 64-bit Android devices load only libraries laid out for them, and
// Google Play asks it of every app that targets Android 15 or later. The engine's Gradle build lays out what it compiles
// (players/android/app/build.gradle); a prebuilt library or one from an SDK has to come that way, so the finished APK or
// AAB is read and the libraries that are not are named. Used by n2build and scripts/android-page-size-check.mjs.
import fs from 'node:fs';
import zlib from 'node:zlib';
import { BuildError } from './report.mjs';

export const ANDROID_PAGE_SIZE = 16384;
// 32-bit devices keep pages of 4 KB. lib/<abi>/ in an APK, base/lib/<abi>/ (or another module's) in an AAB
const LIBRARY = /(?:^|\/)lib\/(?:arm64-v8a|x86_64)\/[^/]+\.so$/;
const PT_LOAD = 1;
const PT_GNU_RELRO = 0x6474e552;

/** Why a 64-bit library cannot be loaded with 16 KB pages, or null when it can */
export function pageSizeProblem(elf) {
  if (elf.length < 64 || elf.toString('latin1', 0, 4) !== '\x7fELF' || elf[4] !== 2 || elf[5] !== 1) return 'it is not a 64-bit library';
  const table = Number(elf.readBigUInt64LE(32));
  const entrySize = elf.readUInt16LE(54);
  const count = elf.readUInt16LE(56);
  if (entrySize < 56 || table + entrySize * count > elf.length) return 'its program headers are damaged';
  const segments = Array.from({ length: count }, (_, i) => table + i * entrySize).map((at) => ({
    type: elf.readUInt32LE(at), address: Number(elf.readBigUInt64LE(at + 16)), size: Number(elf.readBigUInt64LE(at + 40)), align: Number(elf.readBigUInt64LE(at + 48)),
  }));
  const loads = segments.filter(({ type }) => type === PT_LOAD);
  const align = Math.min(...loads.map((segment) => segment.align));
  if (align < ANDROID_PAGE_SIZE) return `it is aligned to ${align / 1024} KB`;
  // The loader write-protects whole pages: what follows this part on its last page would be protected with it
  for (const { address, size } of segments.filter(({ type }) => type === PT_GNU_RELRO)) {
    const end = address + size;
    const load = loads.find((segment) => address >= segment.address && address < segment.address + segment.size);
    if (end % ANDROID_PAGE_SIZE !== 0 && !(load && end >= load.address + load.size)) return 'its read-only data (RELRO) ends inside a 16 KB page';
  }
  return null;
}

/** The libraries of an APK or AAB that 16 KB devices cannot load, as {name, problem}, and how many were looked at */
export function checkPageSizes(file) {
  const handle = fs.openSync(file, 'r');
  const read = (at, length) => {
    const bytes = Buffer.alloc(length);
    if (at < 0 || fs.readSync(handle, bytes, 0, length, at) !== length) throw new BuildError(`${file} is not a whole zip file`);
    return bytes;
  };
  try {
    const { size } = fs.fstatSync(handle);
    const tailSize = Math.min(size, 22 + 0xffff);
    const tail = read(size - tailSize, tailSize);
    const end = tail.lastIndexOf(Buffer.from('PK\x05\x06', 'latin1'));
    if (end < 0 || end + 22 > tail.length) throw new BuildError(`${file} is not a zip file`);
    const directory = read(tail.readUInt32LE(end + 16), tail.readUInt32LE(end + 12));
    const problems = [];
    let checked = 0;
    for (let at = 0; at + 46 <= directory.length && directory.readUInt32LE(at) === 0x02014b50;) {
      const method = directory.readUInt16LE(at + 10);
      const nameLength = directory.readUInt16LE(at + 28);
      const name = directory.toString('utf8', at + 46, at + 46 + nameLength);
      if (LIBRARY.test(name)) {
        const header = directory.readUInt32LE(at + 42);
        const local = read(header, 30);
        const start = header + 30 + local.readUInt16LE(26) + local.readUInt16LE(28);
        const body = read(start, directory.readUInt32LE(at + 20));
        checked += 1;
        // A library that is stored is mapped from the APK itself. An AAB is never installed: Google Play makes the APKs
        const problem = pageSizeProblem(method === 8 ? zlib.inflateRawSync(body) : body)
          ?? (method === 0 && name.startsWith('lib/') && start % ANDROID_PAGE_SIZE !== 0 ? 'it does not start at a multiple of 16 KB in the APK' : null);
        if (problem) problems.push({ name, problem });
      }
      at += 46 + nameLength + directory.readUInt16LE(at + 30) + directory.readUInt16LE(at + 32);
    }
    return { checked, problems };
  } finally {
    fs.closeSync(handle);
  }
}

/** n2build's warning for an APK's check, or null */
export function pageSizeWarning(problems) {
  if (problems.length === 0) return null;
  return `Not ready for devices with 16 KB memory pages, which Google Play asks of updates from 1 February 2027: ${problems.map(({ name, problem }) => `${name} (${problem})`).join(', ')}. `
    + 'A prebuilt library has to be built again by whoever made it (docs/android.html#pages)';
}
