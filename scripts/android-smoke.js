// Check the running Android guest with the smoke APK over adb.
// usage: node scripts/android-smoke.js first|again [serial]
// Taps made after a run (by hand or by android-window-check.ps1) are not in state.json, so "again" reports them as a mismatch.
//   first: install, launch, tap, type. again: after a reboot, check that the app and its counters are still there.
const { spawnSync } = require('child_process');
const fs = require('fs'), path = require('path');
const root = path.join(__dirname, '..');
const adbExe = path.join(root, '.tools/platform-tools/adb.exe');
const stateFile = path.join(root, 'out/smoke/state.json');
const mode = process.argv[2], serial = process.argv[3] || '127.0.0.1:6555';
if (!['first', 'again'].includes(mode)) { console.error('usage: android-smoke.js first|again [serial]'); process.exit(2); }

const PORT = '5047'; // own adb server, so other adb sessions are left alone
const raw = (args, timeout = 30000, encoding = 'utf8') => spawnSync(adbExe, ['-P', PORT, ...args], { encoding, timeout, maxBuffer: 64 << 20 });
const adb = (...args) => { const r = raw(['-s', serial, ...args]); return ((r.stdout || '') + (r.stderr || '')).trim(); };
const sh = cmd => adb('shell', cmd);
const sleep = ms => Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
const until = (fn, ms) => { const end = Date.now() + ms; for (;;) { const v = fn(); if (v || Date.now() > end) return v; sleep(300); } };
let failed = 0;
const check = (name, ok, detail = '') => { console.log(`${ok ? 'PASS' : 'FAIL'} ${name}${detail ? ': ' + detail : ''}`); if (!ok) failed++; return ok; };
const log = () => sh('logcat -d -v raw -s SMOKE:I');
const finish = () => { raw(['disconnect', serial]); raw(['kill-server']); process.exit(failed ? 1 : 0); };

const t0 = Date.now();
const booted = until(() => { raw(['connect', serial], 5000); return sh('getprop sys.boot_completed') === '1'; }, 40000);
if (!check('adb connects and Android is booted', booted, booted ? `${Date.now() - t0} ms` : raw(['devices']).stdout)) finish();
sh('input keyevent KEYCODE_WAKEUP; wm dismiss-keyguard; logcat -c');

if (mode === 'first') {
  const t = Date.now(), out = adb('install', '-r', path.join(root, 'out/smoke/smoke.apk'));
  if (!check('install APK', /Success/.test(out), `${Date.now() - t} ms ${out.split('\n').pop()}`)) finish();
}
check('app is installed', sh('pm path emulator.smoke').startsWith('package:'));
sh('am force-stop emulator.smoke');
const start = sh('am start -W -n emulator.smoke/.Main');
check('launch app', /Status: ok/.test(start), (start.match(/TotalTime: \d+/) || [start.slice(-200)])[0]);
const line = until(() => (log().match(/start launches=(\d+) taps=(\d+)/)), 8000);
if (!check('app reports its counters', !!line, line ? line[0] : '')) finish();
let launches = +line[1], taps = +line[2];
if (mode === 'again') {
  const old = JSON.parse(fs.readFileSync(stateFile));
  check('counters survived the reboot', launches === old.launches + 1 && taps === old.taps, `before ${JSON.stringify(old)}, now launches=${launches} taps=${taps}`);
}
// A tap sent while the lock screen is still closing goes to the lock screen, so wait for the app to have focus.
check('app has focus', !!until(() => { const w = sh('dumpsys window | grep -E "mCurrentFocus|isKeyguardShowing"'); return /mCurrentFocus=.*emulator\.smoke/.test(w) && /isKeyguardShowing=false/.test(w); }, 10000));
sh('input tap 640 400');
const tap = until(() => log().match(/tap taps=(\d+) saved=true/), 5000);
if (check('injected tap is counted and saved', tap && +tap[1] === taps + 1, tap ? tap[0] : log())) taps++;
sh('input keyevent KEYCODE_A');
check('injected key arrives', !!until(() => /key code=29 action=1/.test(log()), 5000));
const shot = raw(['-s', serial, 'exec-out', 'screencap', '-p'], 20000, 'buffer').stdout;
fs.writeFileSync(path.join(root, `out/smoke/${mode}.png`), shot);
check('screenshot', shot.length > 1000 && shot.readUInt32BE(0) === 0x89504e47, `${shot.length} bytes`);
fs.writeFileSync(stateFile, JSON.stringify({ launches, taps }));
sh('sync');
finish();
