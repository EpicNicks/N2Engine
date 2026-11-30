// The game's icon (docs/build-targets.html#icon): build.icon, a res:// .png, or a target's own build.targets.<target>.icon
// over it. n2build turns it into what each platform takes, in the build tree's n2icon folder:
//   windows         app.ico and a one-line app.rc naming it GLFW_ICON, compiled into the executable
//   android         an adaptive launcher icon's resources (res/mipmap-*)
//   ios             an asset catalog with the AppIcon set
//   web             the page's PNGs, which scripts/web-package-finalize.mjs puts in the package
//   linux, macos    nothing: the player reads the PNG from the game's own files and gives it to the window or the Dock
// No image library: the PNG is read and written here with node's zlib.
import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';

import { BuildError } from './report.mjs';

export const ICON_SIZES = [16, 24, 32, 48, 64, 128, 256];
/** The pixels an icon needs to look sharp everywhere a target shows it */
const SHARP_PIXELS = { windows: 256, linux: 256, macos: 512, android: 432, ios: 1024, web: 192 };
/** Android's launcher icon layers, 108dp a side, by density */
export const ANDROID_FOREGROUNDS = { mdpi: 108, hdpi: 162, xhdpi: 216, xxhdpi: 324, xxxhdpi: 432 };
/** The part of the 108dp layer every launcher mask keeps: the picture is drawn this wide */
const ANDROID_CONTENT_DP = 66;
export const IOS_ICON_PIXELS = 1024;
/** The web package's icon files (scripts/web-package-finalize.mjs takes the same names) */
export const WEB_ICONS = [
  { name: 'favicon.png', size: 32, opaque: false },
  { name: 'apple-touch-icon.png', size: 180, opaque: true },
  { name: 'icon-192.png', size: 192, opaque: false },
];
export const MAX_ICON_PIXELS = 4096;
const MAX_ICON_BYTES = 32 * 1024 * 1024;
const PNG_SIGNATURE = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);

/**
 * The icon a target's build takes: build.targets.<target>.icon, else build.icon, else null. {value, key, own}: key names
 * the setting for messages, own whether it is the target's. The value is unchecked (iconFile checks it).
 */
export function effectiveIcon(project, settings, target) {
  if (settings?.icon !== undefined && settings.icon !== null) return { value: settings.icon, key: `build.targets.${target}.icon`, own: true };
  const shared = project?.build?.icon;
  return shared === undefined || shared === null ? null : { value: shared, key: 'build.icon', own: false };
}

/** Whether n2build and the players put an icon on this target's builds (a private target's own platform may not) */
export function appliesIcon(descriptor) {
  const kind = descriptor.package.kind;
  if (kind === 'desktop') return ['windows', 'linux', 'macos'].includes(descriptor.name);
  return ['android', 'ios', 'web'].includes(kind);
}

/** The file an icon setting names: a .png inside the assets folder. Throws a BuildError saying what is wrong. */
export function iconFile(projectDir, icon, where = 'build.icon') {
  if (typeof icon !== 'string' || !icon.startsWith('res://') || !icon.toLowerCase().endsWith('.png')) {
    throw new BuildError(`${where} must be a res:// path to a .png inside the assets folder`);
  }
  const assets = path.resolve(projectDir, 'assets');
  const file = path.resolve(assets, icon.slice('res://'.length));
  const relative = path.relative(assets, file);
  if (relative === '' || relative.startsWith('..') || path.isAbsolute(relative)) {
    throw new BuildError(`${where}: ${icon} leaves the assets folder`);
  }
  if (!fs.existsSync(file) || !fs.statSync(file).isFile()) throw new BuildError(`${where}: there is no file ${icon} (looked for ${file})`);
  return file;
}

function paeth(a, b, c) {
  const p = a + b - c;
  const pa = Math.abs(p - a);
  const pb = Math.abs(p - b);
  const pc = Math.abs(p - c);
  if (pa <= pb && pa <= pc) return a;
  return pb <= pc ? b : c;
}

/** A non-interlaced PNG as {width, height, rgba} (8 bits a channel; 16-bit channels keep their high byte) */
export function decodePng(data) {
  const bad = (why) => new BuildError(`not a PNG this can read: ${why}`);
  if (data.length < 8 || !data.subarray(0, 8).equals(PNG_SIGNATURE)) throw bad('no PNG signature');
  let offset = 8;
  let header = null;
  let palette = null;
  let transparency = null;
  const compressed = [];
  while (offset + 12 <= data.length) {
    const length = data.readUInt32BE(offset);
    const type = data.toString('latin1', offset + 4, offset + 8);
    if (offset + 12 + length > data.length) throw bad('a chunk runs past the end of the file');
    const body = data.subarray(offset + 8, offset + 8 + length);
    offset += 12 + length;
    if (type === 'IHDR') {
      if (body.length < 13) throw bad('a short header');
      header = {
        width: body.readUInt32BE(0), height: body.readUInt32BE(4), depth: body[8], color: body[9], interlace: body[12],
      };
    } else if (type === 'PLTE') palette = body;
    else if (type === 'tRNS') transparency = body;
    else if (type === 'IDAT') compressed.push(body);
    else if (type === 'IEND') break;
  }
  if (!header) throw bad('no header');
  const { width, height, depth, color, interlace } = header;
  const channels = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[color];
  const depths = { 0: [1, 2, 4, 8, 16], 2: [8, 16], 3: [1, 2, 4, 8], 4: [8, 16], 6: [8, 16] }[color];
  if (!channels || !depths.includes(depth)) throw bad(`colour type ${color} at ${depth} bits`);
  if (interlace !== 0) throw bad('it is interlaced: save it without interlacing');
  if (width === 0 || height === 0 || width > MAX_ICON_PIXELS || height > MAX_ICON_PIXELS) {
    throw bad(`it is ${width}x${height}; at most ${MAX_ICON_PIXELS}x${MAX_ICON_PIXELS}`);
  }
  if (color === 3 && !palette) throw bad('a palette image with no palette');
  const rowBytes = Math.ceil((width * channels * depth) / 8);
  const step = Math.max(1, (channels * depth) / 8);
  let raw;
  try {
    raw = zlib.inflateSync(Buffer.concat(compressed), { maxOutputLength: (rowBytes + 1) * height });
  } catch (error) {
    throw bad(`its image data does not unpack (${error.message})`);
  }
  if (raw.length < (rowBytes + 1) * height) throw bad('its image data is short');

  const rgba = Buffer.alloc(width * height * 4);
  let previous = Buffer.alloc(rowBytes);
  for (let y = 0; y < height; ++y) {
    const filter = raw[y * (rowBytes + 1)];
    if (filter > 4) throw bad(`an unknown row filter ${filter}`);
    const row = Buffer.from(raw.subarray(y * (rowBytes + 1) + 1, (y + 1) * (rowBytes + 1)));
    for (let i = 0; i < rowBytes; ++i) {
      const left = i >= step ? row[i - step] : 0;
      const up = previous[i];
      const upLeft = i >= step ? previous[i - step] : 0;
      const add = filter === 1 ? left : filter === 2 ? up : filter === 3 ? (left + up) >> 1 : filter === 4 ? paeth(left, up, upLeft) : 0;
      row[i] = (row[i] + add) & 0xff;
    }
    previous = row;
    for (let x = 0; x < width; ++x) {
      // The sample as stored (for tRNS) and as 8 bits
      const sample = (c) => {
        const index = x * channels + c;
        if (depth === 16) return row.readUInt16BE(index * 2);
        if (depth === 8) return row[index];
        const bit = index * depth;
        return (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
      };
      const byte = (value) => (depth === 16 ? value >> 8 : depth === 8 ? value : Math.round((value * 255) / ((1 << depth) - 1)));
      let r;
      let g;
      let b;
      let a = 255;
      if (color === 3) {
        const index = sample(0);
        if (index * 3 + 2 >= palette.length) throw bad('a colour outside its palette');
        [r, g, b] = [palette[index * 3], palette[index * 3 + 1], palette[index * 3 + 2]];
        if (transparency && index < transparency.length) a = transparency[index];
      } else if (color === 0 || color === 4) {
        const value = sample(0);
        r = g = b = byte(value);
        if (color === 4) a = byte(sample(1));
        else if (transparency && transparency.length >= 2 && value === transparency.readUInt16BE(0)) a = 0;
      } else {
        const values = [sample(0), sample(1), sample(2)];
        [r, g, b] = values.map(byte);
        if (color === 6) a = byte(sample(3));
        else if (transparency && transparency.length >= 6 && values.every((v, c) => v === transparency.readUInt16BE(c * 2))) a = 0;
      }
      rgba.set([r, g, b, a], (y * width + x) * 4);
    }
  }
  return { width, height, rgba };
}

/** The image centred on a transparent square of its longer side */
export function squared({ width, height, rgba }) {
  const side = Math.max(width, height);
  if (width === height) return { width, height, rgba };
  const out = Buffer.alloc(side * side * 4);
  const x = (side - width) >> 1;
  const y = (side - height) >> 1;
  for (let row = 0; row < height; ++row) {
    rgba.copy(out, ((row + y) * side + x) * 4, row * width * 4, (row + 1) * width * 4);
  }
  return { width: side, height: side, rgba: out };
}

/**
 * A square image at size x size: each pixel the average of the source area under it, weighted by alpha so transparent
 * pixels lend no colour (smaller), or of the nearest source pixels (larger)
 */
export function resized({ width, rgba }, size) {
  const out = Buffer.alloc(size * size * 4);
  const scale = width / size;
  for (let y = 0; y < size; ++y) {
    const y0 = y * scale;
    const y1 = (y + 1) * scale;
    for (let x = 0; x < size; ++x) {
      const x0 = x * scale;
      const x1 = (x + 1) * scale;
      const sum = [0, 0, 0];
      let alpha = 0;
      let area = 0;
      for (let sy = Math.floor(y0); sy < Math.min(width, Math.ceil(y1)); ++sy) {
        const h = Math.min(y1, sy + 1) - Math.max(y0, sy);
        for (let sx = Math.floor(x0); sx < Math.min(width, Math.ceil(x1)); ++sx) {
          const weight = h * (Math.min(x1, sx + 1) - Math.max(x0, sx));
          const i = (sy * width + sx) * 4;
          const a = rgba[i + 3] * weight;
          sum[0] += rgba[i] * a;
          sum[1] += rgba[i + 1] * a;
          sum[2] += rgba[i + 2] * a;
          alpha += a;
          area += weight;
        }
      }
      const at = (y * size + x) * 4;
      if (alpha > 0) for (let c = 0; c < 3; ++c) out[at + c] = Math.round(sum[c] / alpha);
      out[at + 3] = Math.round(alpha / area);
    }
  }
  return { width: size, height: size, rgba: out };
}

const CRC_TABLE = Array.from({ length: 256 }, (_, n) => {
  let c = n;
  for (let k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
  return c >>> 0;
});

function crc32(data) {
  let c = 0xffffffff;
  for (const byte of data) c = CRC_TABLE[(c ^ byte) & 0xff] ^ (c >>> 8);
  return (c ^ 0xffffffff) >>> 0;
}

/** An RGBA image as a PNG; opaque: as RGB, with no alpha channel (flattened images only) */
export function encodePng({ width, height, rgba }, { opaque = false } = {}) {
  const chunk = (type, body) => {
    const out = Buffer.alloc(12 + body.length);
    out.writeUInt32BE(body.length, 0);
    out.write(type, 4, 'latin1');
    body.copy(out, 8);
    out.writeUInt32BE(crc32(out.subarray(4, 8 + body.length)), 8 + body.length);
    return out;
  };
  const header = Buffer.alloc(13);
  header.writeUInt32BE(width, 0);
  header.writeUInt32BE(height, 4);
  header.set([8, opaque ? 2 : 6, 0, 0, 0], 8);
  const channels = opaque ? 3 : 4;
  const stride = width * channels + 1;
  const rows = Buffer.alloc(stride * height);
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) rgba.copy(rows, y * stride + 1 + x * channels, (y * width + x) * 4, (y * width + x) * 4 + channels);
  }
  return Buffer.concat([PNG_SIGNATURE, chunk('IHDR', header), chunk('IDAT', zlib.deflateSync(rows)), chunk('IEND', Buffer.alloc(0))]);
}

/** One .ico entry as a 32-bit bitmap: header, BGRA rows bottom to top, and the (unused) 1-bit mask */
function bitmapEntry({ width, height, rgba }) {
  const header = Buffer.alloc(40);
  header.writeUInt32LE(40, 0);
  header.writeInt32LE(width, 4);
  header.writeInt32LE(height * 2, 8); // the colour rows and the mask's
  header.writeUInt16LE(1, 12);
  header.writeUInt16LE(32, 14);
  const pixels = Buffer.alloc(width * height * 4);
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const from = ((height - 1 - y) * width + x) * 4;
      pixels.set([rgba[from + 2], rgba[from + 1], rgba[from], rgba[from + 3]], (y * width + x) * 4);
    }
  }
  const mask = Buffer.alloc(Math.ceil(width / 32) * 4 * height);
  return Buffer.concat([header, pixels, mask]);
}

/**
 * A square image as an .ico: every ICON_SIZES size up to the image's own (at least the smallest), bitmaps below 256 and
 * a PNG at 256, as Windows expects
 */
export function encodeIco(image) {
  const sizes = ICON_SIZES.filter((size) => size <= image.width);
  if (sizes.length === 0) sizes.push(ICON_SIZES[0]);
  const entries = sizes.map((size) => {
    const scaled = size === image.width ? image : resized(image, size);
    return { size, data: size >= 256 ? encodePng(scaled) : bitmapEntry(scaled) };
  });
  const directory = Buffer.alloc(6 + 16 * entries.length);
  directory.writeUInt16LE(1, 2);
  directory.writeUInt16LE(entries.length, 4);
  let offset = directory.length;
  entries.forEach(({ size, data }, i) => {
    const at = 6 + 16 * i;
    directory.writeUInt8(size >= 256 ? 0 : size, at);
    directory.writeUInt8(size >= 256 ? 0 : size, at + 1);
    directory.writeUInt16LE(1, at + 4);
    directory.writeUInt16LE(32, at + 6);
    directory.writeUInt32LE(data.length, at + 8);
    directory.writeUInt32LE(offset, at + 12);
    offset += data.length;
  });
  return Buffer.concat([directory, ...entries.map((e) => e.data)]);
}

/** The image over an opaque white background (an iOS or home-screen icon may not be see-through) */
export function flattened({ width, height, rgba }) {
  const out = Buffer.alloc(rgba.length);
  for (let i = 0; i < rgba.length; i += 4) {
    const alpha = rgba[i + 3] / 255;
    for (let c = 0; c < 3; ++c) out[i + c] = Math.round(rgba[i + c] * alpha + 255 * (1 - alpha));
    out[i + 3] = 255;
  }
  return { width, height, rgba: out };
}

/** A square image drawn content pixels wide in the middle of a transparent canvas x canvas square */
export function centred(image, canvas, content) {
  const scaled = resized(image, content);
  const out = Buffer.alloc(canvas * canvas * 4);
  const at = (canvas - content) >> 1;
  for (let row = 0; row < content; ++row) {
    scaled.rgba.copy(out, ((row + at) * canvas + at) * 4, row * content * 4, (row + 1) * content * 4);
  }
  return { width: canvas, height: canvas, rgba: out };
}

/**
 * The icon read and checked: {file, image (square), warnings}. where names the setting in messages; target is the build's,
 * for the size it wants
 */
export function loadIcon(projectDir, icon, { where = 'build.icon', target = 'windows' } = {}) {
  const file = iconFile(projectDir, icon, where);
  if (fs.statSync(file).size > MAX_ICON_BYTES) throw new BuildError(`${where}: ${icon} is over ${MAX_ICON_BYTES} bytes`);
  let source;
  try {
    source = decodePng(fs.readFileSync(file));
  } catch (error) {
    throw new BuildError(`${where}: ${icon}: ${error.message}`);
  }
  const warnings = [];
  if (source.width !== source.height) warnings.push(`The icon ${icon} is ${source.width}x${source.height}: it is centred on a transparent square`);
  const image = squared(source);
  const sharp = SHARP_PIXELS[target] ?? 256;
  if (image.width < sharp) warnings.push(`The icon ${icon} is ${image.width} pixels: ${sharp} or more looks sharp on ${target}`);
  return { file, image, warnings };
}

/** Where a build tree keeps what n2build makes of the icon */
export function iconTreeDir(treeDir) {
  return path.join(treeDir, 'n2icon');
}

/** Where a build tree keeps its icon resource (windows) */
export function iconResourcePath(treeDir) {
  return path.join(iconTreeDir(treeDir), 'app.rc');
}

export const androidIconDir = (treeDir) => path.join(iconTreeDir(treeDir), 'res');
export const iosIconCatalog = (treeDir) => path.join(iconTreeDir(treeDir), 'Assets.xcassets');
export const webIconDir = (treeDir) => path.join(iconTreeDir(treeDir), 'web');

// Unchanged files are left alone, so a build tool that goes by timestamps redoes nothing for nothing
function writeIfChanged(file, content) {
  const data = Buffer.isBuffer(content) ? content : Buffer.from(content, 'utf8');
  if (fs.existsSync(file) && fs.readFileSync(file).equals(data)) return;
  fs.mkdirSync(path.dirname(file), { recursive: true });
  fs.writeFileSync(file, data);
}

/**
 * Writes the tree's app.ico and app.rc. The .rc carries the icon's hash, so a new picture under the same name is
 * compiled again.
 */
export function writeIconResource(treeDir, image) {
  const rc = iconResourcePath(treeDir);
  const ico = encodeIco(image);
  writeIfChanged(path.join(path.dirname(rc), 'app.ico'), ico);
  const hash = crypto.createHash('sha256').update(ico).digest('hex');
  writeIfChanged(rc, `// Written by n2build from the project's icon (${hash})\nGLFW_ICON ICON "app.ico"\n`);
  return rc;
}

/**
 * Android's launcher icon, @mipmap/n2_icon: an adaptive icon (every device the player runs on, Android 8 or newer, takes
 * one) of the picture on white. Written only when the project has an icon; the folder of a dropped one is removed.
 */
export function writeAndroidIcon(treeDir, image) {
  const dir = androidIconDir(treeDir);
  if (!image) {
    fs.rmSync(dir, { recursive: true, force: true });
    return null;
  }
  for (const [density, size] of Object.entries(ANDROID_FOREGROUNDS)) {
    const layer = centred(image, size, Math.round((size * ANDROID_CONTENT_DP) / 108));
    writeIfChanged(path.join(dir, `mipmap-${density}`, 'n2_icon_foreground.png'), encodePng(layer));
  }
  writeIfChanged(path.join(dir, 'mipmap-anydpi-v26', 'n2_icon.xml'), [
    '<?xml version="1.0" encoding="utf-8"?>',
    '<!-- Written by n2build from the project\'s icon -->',
    '<adaptive-icon xmlns:android="http://schemas.android.com/apk/res/android">',
    '    <background android:drawable="@android:color/white" />',
    '    <foreground android:drawable="@mipmap/n2_icon_foreground" />',
    '</adaptive-icon>',
    '',
  ].join('\n'));
  return dir;
}

/** iOS's asset catalog with one 1024 pixel AppIcon, which Xcode scales to every size; opaque, as app icons must be */
export function writeIosIcon(treeDir, image) {
  const catalog = iosIconCatalog(treeDir);
  const info = { author: 'xcode', version: 1 };
  const set = path.join(catalog, 'AppIcon.appiconset');
  const scaled = image.width === IOS_ICON_PIXELS ? image : resized(image, IOS_ICON_PIXELS);
  writeIfChanged(path.join(catalog, 'Contents.json'), `${JSON.stringify({ info }, null, 2)}\n`);
  writeIfChanged(path.join(set, 'icon-1024.png'), encodePng(flattened(scaled), { opaque: true }));
  writeIfChanged(path.join(set, 'Contents.json'), `${JSON.stringify({
    images: [{ filename: 'icon-1024.png', idiom: 'universal', platform: 'ios', size: '1024x1024' }], info,
  }, null, 2)}\n`);
  return catalog;
}

/** The web page's icons, for web-package-finalize to copy into the package */
export function writeWebIcons(treeDir, image) {
  const dir = webIconDir(treeDir);
  for (const { name, size, opaque } of WEB_ICONS) {
    const scaled = size === image.width ? image : resized(image, size);
    writeIfChanged(path.join(dir, name), encodePng(opaque ? flattened(scaled) : scaled, { opaque }));
  }
  return dir;
}
