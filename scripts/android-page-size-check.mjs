#!/usr/bin/env node
// Fails when a 64-bit library in an APK or AAB cannot be loaded by a device with 16 KB memory pages (docs/android.html#pages)
//
//   node scripts/android-page-size-check.mjs <file.apk|file.aab>...
import { checkPageSizes } from '../tools/n2build/lib/android-pages.mjs';

const files = process.argv.slice(2);
if (files.length === 0) {
  console.error('usage: android-page-size-check.mjs <file.apk|file.aab>...');
  process.exit(2);
}
for (const file of files) {
  const { checked, problems } = checkPageSizes(file);
  console.log(`${file}: ${checked - problems.length} of ${checked} 64-bit libraries are ready for 16 KB pages`);
  for (const { name, problem } of problems) console.error(`::error::${name}: ${problem}`);
  if (checked === 0) console.error(`::error::${file} has no 64-bit library`);
  if (problems.length || checked === 0) process.exitCode = 1;
}
