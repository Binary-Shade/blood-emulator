// Pin the five runtime packages from the MSYS2 UCRT64 repository.
const fs=require('node:fs'), path=require('node:path'), crypto=require('node:crypto');
const {execFileSync:exec}=require('node:child_process');
const root=path.resolve(__dirname,'../../.tools/net');
const dest=path.resolve(process.argv[2],'net');
// Git Bash puts GNU tar first on PATH, and that one reads D: as a host name.
const tar=path.join(process.env.SystemRoot||'C:\\Windows','System32','tar.exe');
const libs={'libslirp':'libslirp-0.dll','glib2':'libglib-2.0-0.dll','gettext-runtime':'libintl-8.dll','libiconv':'libiconv-2.dll','pcre2':'libpcre2-8-0.dll'};
fs.mkdirSync(root,{recursive:true});
fs.mkdirSync(dest,{recursive:true});
const hash=f=>fs.existsSync(f)&&crypto.createHash('sha256').update(fs.readFileSync(f)).digest('hex');
for(const [name,expected] of Object.entries(require('./net.lock.json'))){
    const pkg=Object.keys(libs).find(x=>name.startsWith('mingw-w64-ucrt-x86_64-'+x+'-'));
    const file=path.join(root,name);
    if(hash(file)!==expected){
        exec('curl.exe',['-fsSL','--retry','2','--max-time','300','https://mirror.msys2.org/mingw/ucrt64/'+name,'-o',file],{stdio:'inherit'});
        if(hash(file)!==expected)throw Error('Package digest mismatch: '+name);
    }
    const files=['ucrt64/bin/'+libs[pkg],'ucrt64/share/licenses/'+pkg];
    if(pkg==='libslirp')files.push('ucrt64/include/slirp');
    exec(tar,['-xf',file,'-C',root,...files],{stdio:'inherit'});
    const dll=path.join(dest,libs[pkg]);
    if(hash(dll)!==hash(path.join(root,files[0])))fs.copyFileSync(path.join(root,files[0]),dll);
    fs.cpSync(path.join(root,files[1]),path.join(dest,'licenses',pkg),{recursive:true});
}
