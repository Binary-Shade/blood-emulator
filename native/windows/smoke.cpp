#include "emu.h"
#include <windows.h>
#include <winhvplatform.h>
#include <psapi.h>
#include <cstdio>
#include <cstring>
#include "../../fixtures/serial.h"

uint32_t emu_handles() {
    DWORD handles=0;
    return GetProcessHandleCount(GetCurrentProcess(),&handles) ? handles : 0;
}

int32_t emu_echo(const Echo* in, Echo* out) {
    if (!in || !out || in->version != 1) return E_INVALIDARG;
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return HRESULT_FROM_WIN32(GetLastError());
    *out = *in;
    if (!CloseHandle(event)) return HRESULT_FROM_WIN32(GetLastError());
    return in->status;
}

enum class Result { error, marker, badByte, shortOutput, canceled };
struct Machine {
    WHV_PARTITION_HANDLE partition{};
    BYTE* ram{};
    bool mapped{}, vp{};
    volatile LONG stop{};
    HRESULT hr{};
    const char* stage = "start";
    WHV_RUN_VP_EXIT_CONTEXT exit{};
    WHV_REGISTER_VALUE regs[9]{};
    char bytes[4]{};
    unsigned used{};
    Result result = Result::error;

    static constexpr WHV_REGISTER_NAME names[] = {
        WHvX64RegisterCs, WHvX64RegisterDs, WHvX64RegisterEs, WHvX64RegisterSs,
        WHvX64RegisterRsp, WHvX64RegisterRflags, WHvX64RegisterRip,
        WHvX64RegisterCr0, WHvX64RegisterEfer
    };
    bool check(HRESULT code, const char* op) {
        if (FAILED(code) && SUCCEEDED(hr)) { hr = code; stage = op; }
        return SUCCEEDED(code);
    }
    template<size_t N> bool setup(const unsigned char (&code)[N]) {
        static_assert(N <= 0xf000);
        UINT32 count = 1;
        if (!check(WHvCreatePartition(&partition),"create") ||
            !check(WHvSetPartitionProperty(partition, WHvPartitionPropertyCodeProcessorCount,
                                           &count,sizeof count),"count") ||
            !check(WHvSetupPartition(partition),"setup")) return false;
        ram = static_cast<BYTE*>(VirtualAlloc(nullptr,65536,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
        if (!ram) return check(HRESULT_FROM_WIN32(GetLastError()),"allocate");
        memcpy(ram+0x1000,code,N);
        mapped = check(WHvMapGpaRange(partition,ram,0,65536,WHvMapGpaRangeFlagRead |
                       WHvMapGpaRangeFlagWrite | WHvMapGpaRangeFlagExecute),"map");
        if (!mapped) return false;
        vp = check(WHvCreateVirtualProcessor(partition,0,0),"createVP");
        if (!vp) return false;
        for (int i=0;i<4;i++) {
            regs[i].Segment.Limit = 0xffff;
            regs[i].Segment.Attributes = i ? 0x93 : 0x9b;
        }
        regs[4].Reg64 = 0xf000;
        regs[5].Reg64 = 2;
        regs[6].Reg64 = 0x1000;
        regs[7].Reg64 = 0x10;
        if (!check(WHvSetVirtualProcessorRegisters(partition,0,names,9,regs),"set") ||
            !check(WHvGetVirtualProcessorRegisters(partition,0,names,9,regs),"read")) return false;
        return check((regs[0].Segment.Base==0 && regs[6].Reg64==4096 &&
                      (regs[7].Reg64 & 0x80000001)==0) ? S_OK:E_FAIL,"realMode");
    }
    void cleanup() {
        if (vp) check(WHvDeleteVirtualProcessor(partition,0),"deleteVP");
        if (mapped) check(WHvUnmapGpaRange(partition,0,65536),"unmap");
        if (partition) check(WHvDeletePartition(partition),"delete");
        if (ram && !VirtualFree(ram,0,MEM_RELEASE)) check(HRESULT_FROM_WIN32(GetLastError()),"free");
    }
    void execute() {
        stage = "run";
        while (!InterlockedCompareExchange(&stop,0,0)) {
            if (!check(WHvRunVirtualProcessor(partition,0,&exit,sizeof exit),"run")) return;
            if (exit.ExitReason==WHvRunVpExitReasonCanceled) {
                result=Result::canceled;
                return;
            }
            if (exit.ExitReason==WHvRunVpExitReasonX64Halt) {
                result=used==3 ? Result::marker : Result::shortOutput;
                return;
            }
            if (exit.ExitReason!=WHvRunVpExitReasonX64IoPortAccess) return;
            const auto& io=exit.IoPortAccess;
            auto info=io.AccessInfo;
            if (io.PortNumber!=0x3f8 || !info.IsWrite || info.AccessSize!=1 ||
                info.StringOp || info.RepPrefix || !exit.VpContext.InstructionLength) return;
            if (used>=3 || BYTE(io.Rax)!="OK\n"[used]) {
                result=Result::badByte;
                return;
            }
            bytes[used++]=char(io.Rax);
            WHV_REGISTER_VALUE next{};
            next.Reg64=exit.VpContext.Rip+exit.VpContext.InstructionLength;
            if (!check(WHvSetVirtualProcessorRegisters(partition,0,names+6,1,&next),"advance")) return;
        }
    }
    static DWORD WINAPI run(void* self) {
        static_cast<Machine*>(self)->execute();
        return 0;
    }
    bool supervise(bool stalled) {
        HANDLE thread=CreateThread(nullptr,0,run,this,0,nullptr);
        if (!thread) return check(HRESULT_FROM_WIN32(GetLastError()),"thread");
        DWORD state=WaitForSingleObject(thread,2000);
        bool timeout=state==WAIT_TIMEOUT;
        HRESULT cancel=S_OK;
        if (state!=WAIT_OBJECT_0) {
            InterlockedExchange(&stop,1);
            for (int attempt=0;attempt<50 && state!=WAIT_OBJECT_0;attempt++) {
                auto code=WHvCancelRunVirtualProcessor(partition,0,0);
                if (FAILED(code)) cancel=code;
                state=WaitForSingleObject(thread,20);
            }
            // Never unmap live guest memory if the host cannot stop the VP.
            if (state!=WAIT_OBJECT_0) TerminateProcess(GetCurrentProcess(),124);
        }
        if (!CloseHandle(thread)) return check(HRESULT_FROM_WIN32(GetLastError()),"close");
        return check(cancel,"cancel") && timeout==stalled;
    }
};

struct Usage {
    DWORD handles{};
    SIZE_T commit{};
    bool sample() {
        PROCESS_MEMORY_COUNTERS_EX m{};
        if (!GetProcessHandleCount(GetCurrentProcess(),&handles) ||
            !GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&m),sizeof m))
            return false;
        commit=m.PrivateUsage;
        return true;
    }
};
template<size_t N>
bool cycle(const char* label, unsigned index, const BYTE (&code)[N], Result expected, const Usage* base) {
    Machine vm;
    LARGE_INTEGER start,end,hz;
    QueryPerformanceFrequency(&hz);
    QueryPerformanceCounter(&start);
    bool ok=vm.setup(code) && vm.supervise(expected==Result::canceled) && vm.result==expected;
    vm.cleanup();
    QueryPerformanceCounter(&end);
    Usage u;
    ok=u.sample() && ok && SUCCEEDED(vm.hr);
    if (base && (u.handles>base->handles || u.commit>base->commit+4*1024*1024)) ok=false;
    printf("{\"backend\":\"whp\",\"case\":\"%s\",\"index\":%u,\"status\":\"%s\","
           "\"marker\":\"%s\",\"exit\":%u,\"stage\":\"%s\",\"hr\":\"%08X\","
           "\"initial\":[%u,%u,%u,%u,%llu,%llu,%llu,%llu,%llu],"
           "\"cs\":%u,\"rip\":%llu,\"handles\":%lu,\"commit\":%zu,\"ms\":%.3f}\n",
           label,index,ok?"PASS":"FAIL",vm.used==3?"OK\\n":"",unsigned(vm.exit.ExitReason),
           vm.stage,unsigned(vm.hr),vm.regs[0].Segment.Selector,vm.regs[1].Segment.Selector,
           vm.regs[2].Segment.Selector,vm.regs[3].Segment.Selector,vm.regs[4].Reg64,
           vm.regs[5].Reg64,vm.regs[6].Reg64,vm.regs[7].Reg64,vm.regs[8].Reg64,
           vm.exit.VpContext.Cs.Selector,vm.exit.VpContext.Rip,u.handles,u.commit,
           1000.0*(end.QuadPart-start.QuadPart)/hz.QuadPart);
    fflush(stdout);
    return ok;
}

int32_t emu_smoke(uint32_t repeat) {
    if (!repeat || repeat>10000) return E_INVALIDARG;
    WHV_CAPABILITY cap{};
    UINT32 written=0;
    auto hr=WHvGetCapability(WHvCapabilityCodeHypervisorPresent,&cap,sizeof cap,&written);
    if (FAILED(hr) || !cap.HypervisorPresent) {
        printf("{\"backend\":\"whp\",\"status\":\"%s\",\"stage\":\"capability\",\"hr\":\"%08X\"}\n",
               FAILED(hr)?"FAIL":"SKIP",unsigned(hr));
        fflush(stdout);
        return FAILED(hr)?hr:S_FALSE;
    }
    for (unsigned i=1;i<=3;i++)
        if (!cycle("warmup",i,serial,Result::marker,nullptr)) return E_FAIL;
    Usage base;
    if (!base.sample()) return E_FAIL;
    for (unsigned i=1;i<=repeat;i++)
        if (!cycle("serial",i,serial,Result::marker,&base)) return E_FAIL;
    return cycle("wrong",1,wrong,Result::badByte,&base) &&
           cycle("early",1,early,Result::shortOutput,&base) &&
           cycle("stall",1,stall,Result::canceled,&base) ? S_OK:E_FAIL;
}
