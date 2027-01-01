// Add the Digitalis ARM64 translator to the Android 17 guest in out/cf17, so ARM-only apps can run.
// usage: node scripts/android-arm.js [PORT]        Android must be running (scripts/android-run.ps1). It needs a restart afterwards.
// Files go to an overlay on the data disk, so run this again after --reset-data.
const {spawnSync} = require('node:child_process'), crypto = require('node:crypto'), fs = require('node:fs'), path = require('node:path');
const root = path.resolve(__dirname, '..'), cache = path.join(root, '.tools', 'digitalis');
const release = 'android17-2026-11-23-5d66dd11', name = `digitalis-prebuilts-${release}.tar.gz`;
const sha256 = '682125b347789f65559669d3cfccb6ce84b59900c9923b89d3c092a19b8e7725';
const url = `https://github.com/DigitalisX64/digitalis_prebuilts/releases/download/${release}/${name}`;
const archive = path.join(cache, 'd.tar.gz'), tree = path.join(cache, 'x', 'digitalis-prebuilts');
const props = {'ro.dalvik.vm.native.bridge': 'libberberis_arm64.so', 'ro.dalvik.vm.isa.arm64': 'x86_64', 'ro.enable.native.bridge.exec': '1',
    // Android limits games to 60 fps by default, also on a faster screen.
    'ro.surface_flinger.game_default_frame_rate_override': '120'};
const PROP_FILE = '/product/etc/build.prop';   // loaded last, so it wins over /system/build.prop

const port = process.argv[2] || '6555';
if (!/^\d{4,5}$/.test(port)) throw Error('usage: node scripts/android-arm.js [PORT]');
const serial = '127.0.0.1:' + port, adbExe = path.join(root, '.tools', 'platform-tools', 'adb.exe');
const adb = (...a) => { const r = spawnSync(adbExe, ['-P', '5047', ...a], {encoding: 'utf8', timeout: 90000}); return {ok: r.status === 0, text: ((r.stdout || '') + (r.stderr || '')).trim()}; };
const dev = (...a) => adb('-s', serial, ...a);
const must = (what, r) => { if (!r.ok) throw Error(`${what}: ${r.text}`); return r.text; };
const sleep = ms => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);

function check() {
    if (crypto.createHash('sha256').update(fs.readFileSync(archive)).digest('hex') !== sha256) throw Error('Unexpected digest for ' + archive);
    if (!fs.existsSync(tree)) {
        fs.mkdirSync(path.dirname(tree), {recursive: true});
        must('unpack', {ok: spawnSync(path.join(process.env.SystemRoot, 'System32', 'tar.exe'), ['-xf', archive, '-C', path.dirname(tree)]).status === 0, text: 'tar failed'});
    }
    for (const line of fs.readFileSync(path.join(tree, 'SHA256SUMS'), 'utf8').split('\n').filter(Boolean)) {
        const [, want, file] = line.match(/^([0-9a-f]{64}) [ *](.+)$/);
        if (crypto.createHash('sha256').update(fs.readFileSync(path.join(tree, file))).digest('hex') !== want) throw Error('Changed file ' + file);
    }
}

(async () => {
    if (!fs.existsSync(archive)) {
        fs.mkdirSync(cache, {recursive: true});
        const r = await fetch(url);
        if (!r.ok) throw Error(`download: HTTP ${r.status}`);
        fs.writeFileSync(archive, Buffer.from(await r.arrayBuffer()));
    }
    check();
    // adbd restarts once after boot and again for root, so wait for a working shell each time.
    const ready = want => {
        for (const end = Date.now() + 60000; Date.now() < end; sleep(500)) {
            const r = dev('shell', 'getprop sys.boot_completed; id -u');
            if (r.ok && r.text.split(/\s+/).join(' ') === want) return;
            adb('disconnect', serial); adb('connect', serial);
        }
        throw Error('Android is not reachable over adb');
    };
    if (!dev('shell', 'true').ok) adb('connect', serial);
    for (let i = 0; i < 20 && dev('shell', 'getprop sys.boot_completed').text !== '1'; i++) { sleep(1000); adb('disconnect', serial); adb('connect', serial); }
    dev('root'); ready('1 0');
    const mounted = must('remount', dev('remount'));
    if (!dev('shell', 'touch /system/etc/.w && rm /system/etc/.w').ok) throw Error('/system is not writable. Restart Android and run this again.\n' + mounted);
    for (const dir of ['bin', 'etc', 'lib64']) must('push ' + dir, dev('push', path.join(tree, 'system', dir) + '/.', `/system/${dir}/`));
    const lines = Object.entries(props).map(([k, v]) => `${k}=${v}`);
    must('labels and settings', dev('shell', [
        'set -e',
        'chown -R root:shell /system/bin/arm64 /system/bin/berberis_*; chmod 755 /system/bin/arm64 /system/bin/arm64/* /system/bin/berberis_*',
        'chown -R root:root /system/lib64/arm64 /system/lib64/libberberis_* /system/etc/binfmt_misc /system/etc/ld.config.arm64.txt /system/etc/init/berberis.rc',
        'chmod 755 /system/lib64/arm64 /system/etc/binfmt_misc; chmod 644 /system/lib64/arm64/* /system/lib64/libberberis_* /system/etc/binfmt_misc/* /system/etc/ld.config.arm64.txt /system/etc/init/berberis.rc',
        'restorecon -R /system/bin/arm64 /system/bin/berberis_* /system/lib64/arm64 /system/lib64/libberberis_* /system/etc/binfmt_misc /system/etc/ld.config.arm64.txt /system/etc/init/berberis.rc',
        ...Object.keys(props).map(k => `sed -i '/^${k.replace(/\./g, '\\.')}=/d' ${PROP_FILE}`),
        ...lines.map(l => `echo '${l}' >> ${PROP_FILE}`),
        'sync',
    ].join('\n')));
    console.log(must('result', dev('shell', `tail -3 ${PROP_FILE}; ls -lZ /system/lib64/libberberis_arm64.so /system/bin/arm64/linker64 /system/etc/ld.config.arm64.txt; ls /system/lib64/arm64 | wc -l`)));
    console.log('Done. Restart Android to use it.');
})().catch(e => { console.error(e.message); process.exit(1); });
