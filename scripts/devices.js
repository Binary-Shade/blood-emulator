// Isolated M3 test harness. Never reuse or format the user's CLI volumes.
const fs = require('node:fs');
const path = require('node:path');
const {spawn} = require('node:child_process');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const root=path.resolve(__dirname,'..');
const source=path.join(root,'out',process.argv[2]);
const logs=path.join(root,'logs','Devices-'+Date.now());
const work=fs.mkdtempSync(path.join(root,'out','devices-'));
const disks=path.join(work,'instances');
fs.mkdirSync(logs,{recursive:true});
fs.mkdirSync(disks);
console.log('Logs',logs);
console.log('Test disks',disks);
for(const f of ['emu.dll','ctl.exe','m3.kernel','m3.initrd','instances/system.raw'])
    fs.copyFileSync(path.join(source,f),path.join(work,f));
const hash=f=>crypto.createHash('sha256').update(fs.readFileSync(path.join(disks,f))).digest('hex');
const base=hash('system.raw');
let seq=0;
async function boot(action,slot,locked=false){
    const id=++seq;
    const p=spawn(path.join(work,'ctl.exe'),['devices',action,slot],{cwd:work,windowsHide:true});
    let out='',log='',interrupted=false,timeout=false;
    const timer=setTimeout(()=>{timeout=true;p.kill()},20000);
    p.stdout.on('data',b=>out+=b);
    let second;
    p.stderr.on('data',b=>{
        log+=b;
        if(action==='interrupt-test' && !second && log.includes('M3_INTERRUPT')){
            second=boot('verify',slot,true).catch(e=>e).finally(()=>{interrupted=true;p.kill()});
        }
    });
    const code=await new Promise((resolve,reject)=>{
        p.once('error',reject);
        p.once('close',resolve);
    });
    clearTimeout(timer);
    fs.writeFileSync(path.join(logs,id+'.serial'),log);
    fs.writeFileSync(path.join(logs,id+'.json'),out);
    assert(!timeout,'boot timeout');
    if(second){const err=await second;if(err instanceof Error)throw err;}
    const result={id,action,slot,locked,interrupted,code};
    if(locked){
        assert.notEqual(code,0);
        assert.match(log,/disk already exists, missing or locked/);
        assert(!log.includes('M3_READY'));
    }else if(action==='interrupt-test'){
        assert(interrupted && !log.includes('M3_READY'));
    }else{
        assert.equal(code,0,log.slice(-900));
        assert.equal(JSON.parse(out).status,'PASS');
        for(const marker of ['M3_RO_RNG','M3_CONSOLE','M3_INPUT','M3_SCANOUT 640x480','M3_READY','M3_ENOSPC','reboot: Power down'])
            assert(log.includes(marker),marker);
        for(const marker of ['M3_CONSOLE','M3_INPUT','M3_SCANOUT 640x480'])
            assert.equal(log.split(marker).length,3,'device reset '+marker);
        assert(log.includes('M3_REBOUND'));
        result.recovered=log.includes('recovery complete');
        result.value=log.match(/M3_FILE ([a-f0-9]{64})/)[1];
        result.frame=hash(slot+'.ppm');
        fs.copyFileSync(path.join(disks,slot+'.ppm'),path.join(logs,'scanout.ppm'));
    }
    fs.appendFileSync(path.join(logs,'runs.jsonl'),JSON.stringify(result)+'\n');
    console.log('PASS',id,action,slot,locked?'exclusive lock':interrupted?'interrupted':'');
    return result;
}
async function run(){
    const a=await boot('create','a');
    const aHash=hash('a.raw');
    const b=await boot('create','b');
    assert.notEqual(a.value,b.value);
    await boot('interrupt-test','b');
    const restored=await boot('verify','b');
    assert.equal(restored.value,b.value);
    assert(restored.recovered,'ext4 journal recovery');
    assert.equal(hash('a.raw'),aHash);
    const bHash=hash('b.raw');
    for(let i=0;i<Number(process.argv[3]);i++){
        const r=await boot('verify','a');
        assert.equal(r.value,a.value);
        assert.equal(r.frame,b.frame);
    }
    assert.equal(hash('b.raw'),bHash);
    assert.equal(hash('system.raw'),base);
    console.log('PASS independent disks, persistence, interruption recovery and immutable base');
    // Only files created in this invocation's unique directory are discarded.
    for(const f of ['a.raw','a.ppm','b.raw','b.ppm','system.raw'])fs.unlinkSync(path.join(disks,f));
    fs.rmdirSync(disks);
    for(const f of ['emu.dll','ctl.exe','m3.kernel','m3.initrd'])fs.unlinkSync(path.join(work,f));
    fs.rmdirSync(work);
}
run().catch(err=>{console.error(err);process.exitCode=1});
