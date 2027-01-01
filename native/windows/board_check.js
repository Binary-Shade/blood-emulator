const fs=require('node:fs');
const path=require('node:path');
const assert=require('node:assert/strict');
const run=process.argv[2];
const boot=require('node:child_process').spawn(path.resolve(__dirname,'../../out/Release/machine.exe'),[run],{windowsHide:true,timeout:20000});
let log='',sent=false,clicked=false;
boot.stderr.on('data',chunk=>{
    log+=chunk;
    if(!clicked && log.includes('BOARD_INPUT_READY')){
        clicked=true;
        require('node:child_process').execFileSync(path.resolve(__dirname,'../../out/Release/device_test.exe'),
            ['--window-test',String(boot.pid)],{windowsHide:true});
    }
    if(!sent && log.includes('abcdefghijklmnopqrstuvwxyz')){
        sent=true;
        boot.stdin.write('Q');
    }
});
boot.on('close',code=>{
    fs.writeFileSync(path.join(run,'boot.log'),log);
    console.log(log.split('\n').slice(-10).join('\n'));
    assert.equal(code,0);
    assert.match(log,/BOARD_PASS/);
    assert.match(log,/BOARD_SENSORS_PASS/);
    if(clicked)assert.match(log,/BOARD_INPUT_PASS/);
    assert.match(log,/UART IRQ4=[1-9]/);
    assert(log.includes('abcdefghijklmnopqrstuvwxyz'.repeat(10).slice(0,256)));
    for(const [n,file] of ['kernel','shell','logcat'].entries())
        assert.equal(fs.readFileSync(path.join(run,file+'.log'),'utf8'),'HVC'+n+'!');
    const file=fs.readFileSync(path.join(run,'logs/scanout.ppm'));
    const header='P6\n1280 720\n255\n';
    assert.equal(file.subarray(0,header.length).toString(),header);
    assert.equal(file.length,header.length+1280*720*3);
    for(let y=0,i=header.length;y<720;y++)
        for(let x=0;x<1280;x++,i+=3)
            if(file[i] !== (x&255) || file[i+1] !== (y&255) || file[i+2] !== 90)
                assert.fail('Pixel mismatch at '+x+','+y);
    console.log('PASS 921600 pixels, HVC 0/1/2 and bidirectional COM1');
});
