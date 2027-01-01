// Build a boot bundle from Google's Cuttlefish images (software rendering, no host GPU).
// usage: node scripts/android-cf.js 14|17 [--config-only] [--reset-data] [--gpu] [--density=N] [--audio] [--out=NAME]
// Shared settings are in guest/cf, version settings in guest/cf/VERSION.
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const {execFileSync} = require('node:child_process');
const root = path.resolve(__dirname, '..');
// From ci.android.com, target aosp_cf_x86_64_only_phone-userdebug. scripts/ci-url.sh prints links.
const versions = {
    14: {build: '17174556', cache: 'cf34', out: 'cf',
         sha256: '929a5faa1bddc56adfc8ca09c7936383499a450f6d0e957220b156d3060b3c21'},
    17: {build: '17174557', cache: 'cf16', out: 'cf17', sha256: '08fb01061d87741336e027e1e46cfb3c5244a484b62e07aa0550687937923d74', writable: true, dataMiB: 16384, machine: {cpus: 8, timeout_s: 300}},
};
const version = versions[process.argv[2]];
if (!version) throw Error('usage: node scripts/android-cf.js 14|17 [--config-only] [--reset-data] [--gpu] [--density=N] [--audio] [--out=NAME]');
const cache = path.join(root, '.tools', version.cache);
const outName = (process.argv.find(a => /^--out=[\w-]+$/.test(a)) || '--out=' + version.out).slice(6);
const out = path.join(root, 'out', outName);
const text = path.join(root, 'guest', 'cf');
const build = version.build;
const zip = path.join(cache, `aosp_cf_x86_64_only_phone-img-${build}.zip`);
// Git Bash puts GNU tar first on PATH. It cannot read zip files or drive letters.
const system32 = path.join(process.env.SystemRoot || 'C:\\Windows', 'System32');
const MiB = 1 << 20, SECTOR = 512;
const configOnly = process.argv.includes('--config-only');
const resetData = process.argv.includes('--reset-data');
// --gpu: render with the PC's graphics card through gfxstream. Needs a machine.exe with the gfxstream device.
// Values from Cuttlefish's crosvm_manager.cpp, mode gfxstream_guest_angle.
const bootOverrides = process.argv.includes('--gpu') ? {
    'androidboot.cpuvulkan.version': '0',
    'androidboot.hardware.egl': 'angle',
    'androidboot.hardware.vulkan': 'ranchu',
    'androidboot.hardware.gltransport': 'virtio-gpu-asg',
} : {};
const density = process.argv.find(a => /^--density=\d+$/.test(a));
if (density) bootOverrides['androidboot.lcd_density'] = density.split('=')[1];
// --audio: play through the virtio-snd card (card 0, device 0). The microphone stays simulated, so it only gives silence.
if (process.argv.includes('--audio')) bootOverrides['androidboot.audio.tinyalsa.ignore_output'] = 'false';
const withOverrides = list => [...list.filter(l => !(l.split('=')[0] in bootOverrides)), ...Object.entries(bootOverrides).map(([k, v]) => `${k}=${v}`)];
const img = name => path.join(cache, 'img', name);
const lines = name => fs.readFileSync(path.join(text, name), 'utf8')
    .split(/\r?\n/).map(s => s.trim()).filter(s => s && !s.startsWith('#'));

// ---- disks -----------------------------------------------------------------
const crcTable = Uint32Array.from({length: 256}, (_, n) => {
    for (let k = 0; k < 8; k++) n = n & 1 ? 0xedb88320 ^ (n >>> 1) : n >>> 1;
    return n;
});
const crc32 = b => ~b.reduce((c, v) => crcTable[(c ^ v) & 255] ^ (c >>> 8), ~0) >>> 0;
const LINUX_DATA = Buffer.from('af3dc60f838472478e793d69d8477de4', 'hex');

function sparseHeader(file) {
    const h = Buffer.alloc(28), fd = fs.openSync(file);
    fs.readSync(fd, h, 0, 28, 0);
    fs.closeSync(fd);
    return h.readUInt32LE(0) === 0xed26ff3a
        ? {head: h.readUInt16LE(8), chunkHead: h.readUInt16LE(10), block: h.readUInt32LE(12),
           blocks: h.readUInt32LE(16), chunks: h.readUInt32LE(20)} : null;
}
function contentSize(file) {
    const s = sparseHeader(file);
    return s ? s.block * s.blocks : fs.statSync(file).size;
}
// Copy an image to an offset, expanding Android sparse images. Holes stay unwritten (zero).
function writeImage(file, fdOut, offset) {
    const fd = fs.openSync(file), s = sparseHeader(file), buf = Buffer.alloc(8 * MiB);
    const copy = (from, to, len) => {
        while (len > 0) {
            const n = fs.readSync(fd, buf, 0, Math.min(len, buf.length), from);
            if (!n) throw Error('Unexpected end of ' + file);
            fs.writeSync(fdOut, buf, 0, n, to);
            from += n; to += n; len -= n;
        }
    };
    if (!s) copy(0, offset, fs.fstatSync(fd).size);
    else {
        let pos = s.head, block = 0;
        const h = Buffer.alloc(16);
        for (let i = 0; i < s.chunks; i++) {
            fs.readSync(fd, h, 0, 16, pos);
            const type = h.readUInt16LE(0), n = h.readUInt32LE(4), total = h.readUInt32LE(8);
            const to = offset + block * s.block, len = n * s.block;
            if (type === 0xcac1) copy(pos + s.chunkHead, to, len);
            else if (type === 0xcac2) {
                if (h.readUInt32LE(12)) {
                    const fill = Buffer.alloc(len, h.subarray(12, 16));
                    fs.writeSync(fdOut, fill, 0, len, to);
                }
            } else if (type !== 0xcac3 && type !== 0xcac4) throw Error('Bad sparse chunk in ' + file);
            if (type !== 0xcac4) block += n;
            pos += total;
        }
        if (block !== s.blocks) throw Error('Sparse block count mismatch in ' + file);
    }
    fs.closeSync(fd);
}
// parts: [name, sizeBytes, sourceFile?]. Writes to a temporary name, then renames.
function makeDisk(target, parts) {
    const temp = target + '.partial';
    fs.rmSync(temp, {force: true});
    fs.writeFileSync(temp, '');
    // Without the sparse flag NTFS zero-fills everything below the first high write.
    execFileSync(path.join(system32, 'fsutil.exe'), ['sparse', 'setflag', temp]);
    const table = Buffer.alloc(128 * 128), placed = [];
    let at = MiB;
    parts.forEach(([name, size, file], i) => {
        const len = Math.ceil(size / MiB) * MiB, e = table.subarray(i * 128);
        LINUX_DATA.copy(e, 0);
        crypto.createHash('md5').update(path.basename(target) + name).digest().copy(e, 16);
        e.writeBigUInt64LE(BigInt(at / SECTOR), 32);
        e.writeBigUInt64LE(BigInt((at + len) / SECTOR - 1), 40);
        e.write(name, 56, 72, 'utf16le');
        placed.push([file, at]);
        at += len;
    });
    const sectors = at / SECTOR + 2048, last = sectors - 1;
    const header = (self, other, entries) => {
        const h = Buffer.alloc(SECTOR);
        h.write('EFI PART', 0); h.writeUInt32LE(0x10000, 8); h.writeUInt32LE(92, 12);
        h.writeBigUInt64LE(BigInt(self), 24); h.writeBigUInt64LE(BigInt(other), 32);
        h.writeBigUInt64LE(34n, 40); h.writeBigUInt64LE(BigInt(last - 33), 48);
        crypto.createHash('md5').update(path.basename(target)).digest().copy(h, 56);
        h.writeBigUInt64LE(BigInt(entries), 72); h.writeUInt32LE(128, 80); h.writeUInt32LE(128, 84);
        h.writeUInt32LE(crc32(table), 88);
        h.writeUInt32LE(crc32(h.subarray(0, 92)), 16);
        return h;
    };
    const mbr = Buffer.alloc(SECTOR);
    mbr[450] = 0xee; mbr.writeUInt32LE(1, 454); mbr.writeUInt32LE(Math.min(sectors - 1, 0xffffffff), 458);
    mbr.writeUInt16LE(0xaa55, 510);
    const fd = fs.openSync(temp, 'r+');
    fs.ftruncateSync(fd, sectors * SECTOR);
    fs.writeSync(fd, mbr, 0, SECTOR, 0);
    fs.writeSync(fd, header(1, last, 2), 0, SECTOR, SECTOR);
    fs.writeSync(fd, table, 0, table.length, 2 * SECTOR);
    fs.writeSync(fd, table, 0, table.length, (last - 32) * SECTOR);
    fs.writeSync(fd, header(last, 1, last - 32), 0, SECTOR, last * SECTOR);
    for (const [file, offset] of placed) if (file) writeImage(file, fd, offset);
    fs.closeSync(fd);
    fs.renameSync(temp, target);
}

// ---- boot images -----------------------------------------------------------
function bootParts() {
    const boot = fs.readFileSync(img('boot.img')), init = fs.readFileSync(img('init_boot.img'));
    const v = fs.readFileSync(img('vendor_boot.img'));
    if (boot.readUInt32LE(40) !== 4 || v.readUInt32LE(8) !== 4) throw Error('Expected version 4 boot images');
    const page = v.readUInt32LE(12), up = n => Math.ceil(n / page) * page;
    const ramdisk = v.readUInt32LE(24), tail = 28 + 2048;
    const headSize = v.readUInt32LE(tail + 20), dtb = v.readUInt32LE(tail + 24);
    const table = v.readUInt32LE(tail + 36), config = v.readUInt32LE(tail + 48);
    const at = up(headSize), cfg = at + up(ramdisk) + up(dtb) + up(table);
    return {
        kernel: boot.subarray(4096, 4096 + boot.readUInt32LE(8)),
        // Vendor ramdisk first, then the generic one, as an Android bootloader does.
        ramdisk: Buffer.concat([v.subarray(at, at + ramdisk), init.subarray(4096, 4096 + init.readUInt32LE(12))]),
        cmdline: v.subarray(28, tail).toString().replace(/\0.*$/s, ''),
        bootconfig: v.subarray(cfg, cfg + config).toString().replace(/\0/g, '').split('\n').filter(Boolean),
    };
}
// The image is unsigned. Turning off dm-verity (flag 1) lets "adb remount" add files to /system,
// which scripts/android-arm.js needs. Files then live in a 3 GB overlay on the data disk.
const VBMETA_FLAGS = 120, HASHTREE_DISABLED = 1;
function vbmetaImage(name) {
    const d = fs.readFileSync(img(name + '.img'));
    if (name === 'vbmeta' && version.writable) d.writeUInt32BE(d.readUInt32BE(VBMETA_FLAGS) | HASHTREE_DISABLED, VBMETA_FLAGS);
    return d;
}
// Patch the flag in an existing system disk. Partition entries are in the GPT at sector 2.
function patchVbmeta(disk) {
    const fd = fs.openSync(disk, 'r+'), table = Buffer.alloc(128 * 128), flag = Buffer.alloc(4);
    fs.readSync(fd, table, 0, table.length, 2 * SECTOR);
    for (let i = 0; i < 128; i++) {
        const e = table.subarray(i * 128, i * 128 + 128), name = e.toString('utf16le', 56).replace(/\0.*$/s, '');
        if (name !== 'vbmeta_a' && name !== 'vbmeta_b') continue;
        const at = Number(e.readBigUInt64LE(32)) * SECTOR, magic = Buffer.alloc(4);
        fs.readSync(fd, magic, 0, 4, at);
        if (magic.toString('latin1') !== 'AVB0') throw Error('No vbmeta in ' + name);
        vbmetaImage('vbmeta').copy(flag, 0, VBMETA_FLAGS, VBMETA_FLAGS + 4);
        fs.writeSync(fd, flag, 0, 4, at + VBMETA_FLAGS);
    }
    fs.closeSync(fd);
}
// Digest over vbmeta and every chained vbmeta, as libavb computes it.
function vbmetaDigest() {
    const hash = crypto.createHash('sha256');
    let size = 0;
    const load = name => {
        const d = vbmetaImage(name);
        let at = 0;
        const foot = d.length - 64;
        if (d.toString('latin1', foot, foot + 4) === 'AVBf') at = Number(d.readBigUInt64BE(foot + 20));
        if (d.toString('latin1', at, at + 4) !== 'AVB0') throw Error('No vbmeta in ' + name);
        const auth = Number(d.readBigUInt64BE(at + 12)), aux = Number(d.readBigUInt64BE(at + 20));
        const blob = d.subarray(at, at + 256 + auth + aux);
        hash.update(blob); size += blob.length;
        const start = 256 + auth + Number(blob.readBigUInt64BE(96)), end = start + Number(blob.readBigUInt64BE(104));
        const chained = [];
        for (let p = start; p < end; p += 16 + Number(blob.readBigUInt64BE(p + 8)))
            if (blob.readBigUInt64BE(p) === 4n)
                chained.push(blob.toString('latin1', p + 16 + 76, p + 16 + 76 + blob.readUInt32BE(p + 20)));
        console.log('vbmeta', name, blob.length, chained.length ? 'chains ' + chained.join(' ') : '');
        chained.forEach(load);
    };
    load('vbmeta');
    return {digest: hash.digest('hex'), size};
}
// Bootconfig trailer: data (NUL padded), u32 size, u32 byte sum, magic. Total stays 4-byte aligned.
function withBootconfig(ramdisk, entries) {
    const body = Buffer.from(entries.join('\n') + '\n\0');
    const data = Buffer.concat([body, Buffer.alloc((-(ramdisk.length + body.length)) & 3)]);
    const tail = Buffer.alloc(8);
    tail.writeUInt32LE(data.length, 0);
    tail.writeUInt32LE(data.reduce((a, b) => (a + b) >>> 0, 0), 4);
    return Buffer.concat([ramdisk, data, tail, Buffer.from('#BOOTCONFIG\n')]);
}

// ---- main ------------------------------------------------------------------
fs.mkdirSync(out, {recursive: true});
if (!fs.existsSync(img('super.img'))) {
    const h = crypto.createHash('sha256'), fd = fs.openSync(zip), b = Buffer.alloc(8 * MiB);
    for (let n; (n = fs.readSync(fd, b, 0, b.length));) h.update(b.subarray(0, n));
    fs.closeSync(fd);
    if (h.digest('hex') !== version.sha256) throw Error('Unexpected digest for ' + zip);
    const stage = path.join(cache, 'img.partial');
    fs.rmSync(stage, {recursive: true, force: true});
    fs.mkdirSync(stage);
    execFileSync(path.join(system32, 'tar.exe'), ['-xf', zip, '-C', stage]);   // checks member CRCs
    fs.renameSync(stage, path.join(cache, 'img'));
}
const system = path.join(out, 'system.img'), data = path.join(out, 'data.img');
if (!fs.existsSync(system) && !configOnly) {
    const parts = [];
    for (const name of ['boot', 'init_boot', 'vendor_boot', 'pvmfw', 'vbmeta', 'vbmeta_system', 'vbmeta_system_dlkm',
                        'vbmeta_vendor_dlkm'].filter(n => fs.existsSync(img(n + '.img'))))
        for (const slot of ['a', 'b'])
            parts.push([`${name}_${slot}`, contentSize(img(name + '.img')), img(name + '.img')]);
    parts.push(['super', contentSize(img('super.img')), img('super.img')]);
    makeDisk(system, parts);
}
if (version.writable && !configOnly) patchVbmeta(system);
// Blank partitions. Android formats and encrypts them on first boot. The key for userdata is
// stored in metadata, so both live on one disk and are reset together.
if (resetData) fs.rmSync(data, {force: true});
if (!fs.existsSync(data))
    makeDisk(data, [['misc', MiB], ['frp', MiB], ['metadata', 64 * MiB], ['userdata', (version.dataMiB || 4096) * MiB]]);

const boot = bootParts(), avb = vbmetaDigest();
fs.writeFileSync(path.join(out, 'kernel'), boot.kernel);
fs.writeFileSync(path.join(out, 'initrd'), withBootconfig(boot.ramdisk, withOverrides([...boot.bootconfig, ...lines(path.join(process.argv[2], 'bootconfig.txt')),
    'androidboot.vbmeta.hash_alg=sha256', `androidboot.vbmeta.size=${avb.size}`, `androidboot.vbmeta.digest=${avb.digest}`])));
const cmdline = [boot.cmdline, ...lines('cmdline.txt')].join(' ');
if (cmdline.length > 1900) throw Error('cmdline is too long for this kernel');
fs.writeFileSync(path.join(out, 'machine.cfg'),
    ['# Generated by scripts/android-cf.js', ...lines('machine.txt').map(l => version.writable && l === 'disk=03,system.img,ro' ? 'disk=03,system.img,rw' : l).map(l => version.machine?.[l.split('=')[0]] ? `${l.split('=')[0]}=${version.machine[l.split('=')[0]]}` : l), 'cmdline=' + cmdline, ''].join('\n'));
for (const f of fs.readdirSync(out)) console.log(String(fs.statSync(path.join(out, f)).size).padStart(12), f);
