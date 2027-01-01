const fs=require('fs'), path=require('path'), {execFileSync:exec}=require('child_process');
const cache=path.resolve(__dirname,'../.tools/m3');
const lock=require('./m3.lock.json');
const kernel=Object.keys(lock).find(x=>x.startsWith('linux-virt-'));
fs.mkdirSync(cache,{recursive:true});
for(const [file,hash] of Object.entries(lock)){
    const dest=path.join(cache,file);
    if(!fs.existsSync(dest))exec('curl.exe',['-fsSL','https://dl-cdn.alpinelinux.org/alpine/v3.22/main/x86_64/'+file,'-o',dest]);
    if(require('crypto').createHash('sha256').update(fs.readFileSync(dest)).digest('hex')!==hash)throw Error('Digest mismatch '+file);
}
const extract=(apk,file)=>exec('tar.exe',['-xOf',path.join(cache,apk),file],{maxBuffer:32<<20});
module.exports=(dir,add)=>{
    fs.writeFileSync(dir+'/m3.kernel',extract(kernel,'boot/vmlinuz-virt'));
    for(const d of ['etc','lib','data','tmp','run'])add(d,0o40755);
    for(const [apk,file,name] of [
        ['musl','lib/ld-musl-x86_64.so.1','lib/ld-musl-x86_64.so.1'],
        ['e2fsprogs-1','sbin/mke2fs','mkfs'],['e2fsprogs-1','etc/mke2fs.conf','etc/mke2fs.conf'],
        ['e2fsprogs-libs','usr/lib/libe2p.so.2.3','lib/libe2p.so.2'],
        ['e2fsprogs-libs','usr/lib/libext2fs.so.2.4','lib/libext2fs.so.2'],
        ['libblkid','usr/lib/libblkid.so.1.1.0','lib/libblkid.so.1'],
        ['libuuid','usr/lib/libuuid.so.1.3.0','lib/libuuid.so.1'],
        ['libcom_err','usr/lib/libcom_err.so.2.1','lib/libcom_err.so.2']
    ])add(name,0o100755,extract(Object.keys(lock).find(x=>x.startsWith(apk)),file));
    for(const file of Object.keys(lock)){
        if(/^(linux-|e2fsprogs-|libuuid-|libblkid-|libcom_err-|musl-)/.test(file))continue;
        const libs=exec('tar.exe',['-tf',path.join(cache,file)]).toString().split(/\r?\n/);
        const lib=libs.find(x=>/\.so\.\d+\./.test(x))||libs.find(x=>/\.so\.\d+$/.test(x));
        add('lib/'+path.basename(lib).match(/^.+\.so\.\d+/)[0],0o100755,extract(file,lib));
    }
    const base='lib/modules/6.12.123-0-virt/';
    const deps=extract(kernel,base+'modules.dep').toString().trim().split('\n');
    const loaded=new Set();
    function include(file){
        if(loaded.has(file))return;
        loaded.add(file);
        const row=deps.find(x=>x.startsWith(file+':'));
        for(const dependency of row.split(':')[1].trim().split(/\s+/).filter(Boolean).reverse())include(dependency);
        const name=path.basename(file,'.gz');
        add(name,0o100644,require('zlib').gunzipSync(extract(kernel,base+file)));
        add('mod'+(index++),0o100644,Buffer.from('/'+name+'\0'));
    }
    let index=0;
    for(const driver of ['crc32c_generic','ext4','virtio_blk','virtio-rng','evdev','virtio_input','virtio-gpu']){
        include(deps.find(x=>x.includes('/'+driver+'.ko.gz:')).split(':')[0]);
    }
};
