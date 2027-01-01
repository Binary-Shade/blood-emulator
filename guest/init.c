// Freestanding x86-64 Linux PID 1, no libc.
#include "syscalls.h"
static long now(void) {
    struct time t;
    if(call(228,1,(U)&t,0,0)) return -1;
    return t.sec*1000000000+t.ns;
}
static int check(void) {
    if(call(165,(U)"proc",(U)"/proc",(U)"proc",0) ||
       call(165,(U)"sysfs",(U)"/sys",(U)"sysfs",0)) return 0;
    U online=0;
    if(call(204,0,sizeof online,(U)&online,0)<0) return 0;
    long start=now(),last=start;
    if(start<0) return 0;
    int count=0;
    for(U bit=1;bit && bit<=online;bit<<=1) {
        if(!(online&bit)) continue;
        if(call(203,0,sizeof bit,(U)&bit,0)) return 0;
        long sample=now();
        if(sample<last) return 0;
        // Arm a nonblocking CLOCK_MONOTONIC timerfd and keep the CPU busy.
        long timer=call(283,1,0x800,0,0);
        struct time spec[2]={{0,0},{0,5000000}};
        if(timer<0 || call(286,timer,0,(U)spec,0)) return 0;
        U expired=0;
        while(!expired) {
            for(volatile int j=0;j<100000;j++) {}
            long ret=call(0,timer,(U)&expired,sizeof expired,0);
            if((ret!=-11 && ret!=sizeof expired) || now()-sample>1000000000) return 0;
        }
        call(3,timer,0,0,0);
        last=now();
        if(last-sample<5000000) return 0;
        count++;
    }
    logline("M2_IDLE\n");
    struct time delay={0,200000000};
    if(call(35,(U)&delay,0,0,0) || now()-last<200000000) return 0;
    char line[]="M2_READY cpus=0\n";
    line[14]='0'+count;
    logline(line);
    return 1;
}
__attribute__((force_align_arg_pointer,noreturn)) void _start(void) {
    logline("M2_INIT\n");
    if(!check()) logline("M2_FAILED\n");
    call(169,0xfee1dead,672274793,0x4321fedc,0);
    for(;;) call(34,0,0,0,0);
}
