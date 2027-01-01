// Uncompressed Linux newc archive.
const fs = require('fs');
const dir = process.argv[2];
const parts = [];
function add(path, mode, data = Buffer.alloc(0), major=0, minor=0) {
    const fields = [parts.length+1, mode,0,0,1,0,data.length,0,0,major,minor,path.length+1,0];
    const head = '070701'+fields.map(v=>v.toString(16).padStart(8,'0')).join('')+path+'\0';
    for(const b of [Buffer.from(head),data]) parts.push(b, Buffer.alloc((-b.length)&3));
}
for(const path of ['dev','sys','proc']) add(path,0o40755);
add('dev/console',0o20600,undefined,5,1);
const m3=process.argv[3]==='m3';
const m4=process.argv[3]==='m4';
if(m4)require('./m4')(dir,add);
if(m3)require('./m3')(dir,add);
add('init',0o100755,fs.readFileSync(dir+(m4?'/probe':m3?'/devices':'/init')));
add('TRAILER!!!',0);
fs.writeFileSync(dir+(m4?'/m4.initrd':m3?'/m3.initrd':'/initrd'),Buffer.concat(parts));
