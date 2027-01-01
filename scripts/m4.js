const fs = require('node:fs');
const path = require('node:path');
const {execFileSync,spawnSync} = require('node:child_process');
const root = path.resolve(__dirname,'..');
const dir = path.join(root,'out','m4');
const cache = path.join(root,'.tools','m4');
const image = path.join(cache,'system.img');
const digest = '053552725bf4ae25e2d3f7e6f1947203294aa9d73dc17fe1f3abe646e5d3bd8a';
async function hash(file) {
    const h = require('node:crypto').createHash('sha256');
    for await (const chunk of fs.createReadStream(file)) h.update(chunk);
    return h.digest('hex');
}
async function run(){
    const zip = path.join(cache,'system.zip');
    if(await hash(zip)!==digest) throw Error('Run scripts/m4-fetch.ps1 to obtain the pinned image');
    if(!fs.existsSync(image)){
        const stage = fs.mkdtempSync(path.join(cache,'extract-'));
        execFileSync('tar.exe',['-xf',zip,'-C',stage,'system.img']);
        fs.renameSync(path.join(stage,'system.img'),image);
        fs.rmdirSync(stage);
    }
    if(await hash(image)!=='30c87ee44412fee4f50173716a6bb7c6941d3021853f0adab4a249da8a9455ab')
        throw Error('Unexpected Android system.img digest');
    const work = fs.mkdtempSync(path.join(dir,'run-'));
    for(const f of ['android_probe.exe','emu.dll','m4.kernel','m4.initrd'])
        fs.copyFileSync(path.join(dir,f),path.join(work,f));
    fs.mkdirSync(path.join(work,'instances'));
    fs.linkSync(image,path.join(work,'instances','system.raw'));
    const log = path.join(root,'logs','M4-'+Date.now()+'.txt');
    fs.mkdirSync(path.dirname(log),{recursive:true});
    const boot = spawnSync(path.join(work,'android_probe.exe'),[],{cwd:work,windowsHide:true,timeout:25000,encoding:'utf8'});
    if(boot.error)throw boot.error;
    fs.writeFileSync(log,boot.stderr);
    console.log(log,boot.stderr.split('\n').slice(-26).join('\n'),boot.stdout);
    if(boot.status===0){
        for(const f of ['android_probe.exe','emu.dll','m4.kernel','m4.initrd','instances/b.raw','instances/system.raw'])
            fs.unlinkSync(path.join(work,f));
        fs.rmdirSync(path.join(work,'instances'));
        fs.rmdirSync(work);
    }
    process.exitCode = boot.status===0 ? 0 : 1;
}
run().catch(e=>{console.error(e);process.exitCode=1});
