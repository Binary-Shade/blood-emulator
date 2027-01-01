// Build fresh disks from the cached Cuttlefish images. Never run the generator with its live output path.
const fs = require('node:fs');
const path = require('node:path');
const {execFileSync} = require('node:child_process');
const root = path.resolve(__dirname, '../../..');

const target = path.join(root, 'out/cf17-gpu');
const builder = fs.readFileSync(path.join(root, 'scripts/android-cf.js'), 'utf8');
const outputLine = "const out = path.join(root, 'out', version.out);";
if (!builder.includes(outputLine)) throw Error('Check android-cf.js output selection');
fs.mkdirSync(target); // Refuse to replace a bundle or follow an existing junction.
// The generated script lives one level below root, just like the original scripts directory.
const script = path.join(root, 'out/android-cf-gpu.cjs');
fs.writeFileSync(script, builder.replace(outputLine, "const out = path.join(root, 'out', 'cf17-gpu');"),
                 {flag:'wx'});
execFileSync(process.execPath, [script, '17', '--gpu'], {stdio:'inherit'});
const cfg = path.join(target, 'machine.cfg');
fs.writeFileSync(cfg, fs.readFileSync(cfg, 'utf8').replace(/^window=./m, 'window=0')
    .replace('127.0.0.1:6555', '127.0.0.1:6556') + 'gpu=gfxstream\n');

