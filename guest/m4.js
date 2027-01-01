const fs = require('node:fs');
const path = require('node:path');
const {execFileSync} = require('node:child_process');
const apk = path.resolve(__dirname,'../.tools/m4/linux-lts.apk');
const hash = require('node:crypto').createHash('sha256').update(fs.readFileSync(apk)).digest('hex');
if(hash !== '4d8c853938f32f29dbd102c1db74f38f3af6836776898fc1c3ebbaa5964eab9c')
    throw Error('Unexpected linux-lts-6.12.123-r0.apk');
const extract = file => execFileSync('tar.exe',['-xOf',apk,file],{maxBuffer:32<<20});
module.exports = (dir,add) => {
    fs.writeFileSync(dir+'/m4.kernel',extract('boot/vmlinuz-lts'));
    add('android',0o40755);
    const base='lib/modules/6.12.123-0-lts/';
    const rows=extract(base+'modules.dep').toString().trim().split('\n');
    const loaded=new Set();
    function include(file){
        if(loaded.has(file))return;
        const deps=rows.find(row=>row.startsWith(file+':')).split(':')[1];
        for(const dep of deps.trim().split(/\s+/).filter(Boolean).reverse())include(dep);
        const name=path.basename(file,'.gz');
        add(name,0o100644,require('node:zlib').gunzipSync(extract(base+file)));
        add('mod'+loaded.size,0o100644,Buffer.from('/'+name+'\0'));
        loaded.add(file);
    }
    const drivers=process.argv[4]==='pci-test' ? ['virtio_pci','virtio_console','virtio-gpu','evdev','virtio_input'] : ['crc32c_generic','ext4','virtio_mmio','virtio_blk'];
    for(const driver of drivers)
        include(rows.find(row=>row.includes('/'+driver+'.ko.gz:')).split(':')[0]);
};


