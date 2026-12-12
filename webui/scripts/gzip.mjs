// Compress dist/index.html for embedding in the firmware.
import { readFileSync, writeFileSync } from 'node:fs';
import { gzipSync } from 'node:zlib';
const html = readFileSync('dist/index.html');
const gz = gzipSync(html, { level: 9 });
writeFileSync('dist/index.html.gz', gz);
console.log(`index.html ${html.length} B -> index.html.gz ${gz.length} B`);
