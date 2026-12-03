#pragma once
#include <windows.h>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>

namespace place19 {
// Values 0..5 are the existing native pipeline stages. The following three
// name existing helpers. No DAW callback or Rust pool worker enters here.
constexpr int correctionHelper=6, projectionHelper=7, controlHelper=8;
constexpr const char *names[]{"source","control","projection","mechanics","correction","pickup","correction-helper","projection-helper","control-helper"};
struct Core { DWORD_PTR mask=0; DWORD_PTR awake=0; UCHAR id=0; };
struct Topology {
    std::array<Core,6> cores{};
    DWORD_PTR full=0;
    using Sets=BOOL(WINAPI *)(HANDLE,PULONG,ULONG,PULONG);
    using Info=BOOL(WINAPI *)(PSYSTEM_CPU_SET_INFORMATION,ULONG,PULONG,HANDLE,ULONG);
    Sets processSets=nullptr,threadSets=nullptr;
    bool complete=false;
    Topology() {
        if(GetActiveProcessorGroupCount()!=1 || GetActiveProcessorCount(0)!=12)return;
        auto module=GetModuleHandleW(L"kernel32.dll");
        if(!module)return;
        auto info=reinterpret_cast<Info>(GetProcAddress(module,"GetSystemCpuSetInformation"));
        processSets=reinterpret_cast<Sets>(GetProcAddress(module,"GetProcessDefaultCpuSets"));
        threadSets=reinterpret_cast<Sets>(GetProcAddress(module,"GetThreadSelectedCpuSets"));
        if(!info||!processSets||!threadSets)return;
        alignas(SYSTEM_CPU_SET_INFORMATION) BYTE bytes[8192]{};
        ULONG length=0;
        if(!info(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(bytes),sizeof(bytes),&length,GetCurrentProcess(),0))return;
        if(length>sizeof(bytes))return;
        std::array<Core,256> entries{}; int efficiency=-1;
        for(ULONG at=0;at<length;){
            if(length-at<sizeof(DWORD)*2)return;
            const auto &item=*reinterpret_cast<const SYSTEM_CPU_SET_INFORMATION *>(bytes+at);
            if(item.Size<sizeof(DWORD)*2 || item.Size>length-at)return;
            if(item.Type==CpuSetInformation){
                if(item.Size<sizeof(SYSTEM_CPU_SET_INFORMATION))return;
                const auto &cpu=item.CpuSet;
                if(cpu.Group || cpu.LogicalProcessorIndex>=sizeof(DWORD_PTR)*8 ||
                    (cpu.Allocated && !cpu.AllocatedToTargetProcess))return;
                if(efficiency<0)efficiency=cpu.EfficiencyClass;
                if(efficiency!=cpu.EfficiencyClass)return;
                const auto bit=DWORD_PTR(1)<<cpu.LogicalProcessorIndex;
                if(full&bit)return;
                full|=bit;
                auto &core=entries[cpu.CoreIndex]; core.id=cpu.CoreIndex;core.mask|=bit;
                if(!cpu.Parked)core.awake|=bit;
            }
            at+=item.Size;
        }
        int found=0;
        for(const auto &core:entries)if(core.mask){
            if(found>=6 || std::popcount(core.mask)!=2)return;
            cores[found++]=core;
        }
        complete=found==6;
    }
    bool eligible(HANDLE thread) const {
        if(!complete)return false;
        DWORD_PTR processMask=0,systemMask=0;
        GROUP_AFFINITY group{};
        ULONG processCount=0,threadCount=0;
        return GetProcessAffinityMask(GetCurrentProcess(),&processMask,&systemMask) &&
            processMask==full && systemMask==full &&
            GetThreadGroupAffinity(thread,&group) && !group.Group && group.Mask==full &&
            processSets(GetCurrentProcess(),nullptr,0,&processCount) && !processCount &&
            threadSets(thread,nullptr,0,&threadCount) && !threadCount;
    }
};
struct Placement {
    const char *mode=nullptr;
    DWORD_PTR oldMask=0;
    PROCESSOR_NUMBER oldIdeal{};
    bool hinted=false;
    explicit Placement(int role){
        if(role<0 || role>=9)return;
        mode=std::getenv("ASTER19_PLACEMENT");
        if(!mode)mode="pin-wide";
        const bool pin=std::strcmp(mode,"pin-critical")==0 || std::strcmp(mode,"pin-wide")==0;
        const bool hint=std::strcmp(mode,"hint-critical")==0 || std::strcmp(mode,"hint-wide")==0;
        if(!hint&&!pin)return;
        const bool wide=std::strcmp(mode,"pin-wide")==0 || std::strcmp(mode,"hint-wide")==0;
        // Keep the projection pair on separate physical cores, and keep both
        // away from mechanics. Then place the correction pair and pickup.
        constexpr int assigned[]{-1,-1,1,3,4,0,5,2,-1};
        int id=assigned[role];
        if(id<0 || (!wide && role!=2 && role!=3 && role!=projectionHelper))return;
        static const Topology topology;
        auto thread=GetCurrentThread();
        if(!topology.eligible(thread)){
            std::fprintf(stderr,"placement %s %s default (host affinity or topology)\n",mode,names[role]);return;
        }
        if(const char *rotate=std::getenv("ASTER19_PLACEMENT_ROTATE")){
            if(rotate[0]>='0'&&rotate[0]<='5'&&rotate[1]=='\0')id=(id+rotate[0]-'0')%6;
        }
        const Core core=topology.cores[id];
        const auto lane=std::countr_zero(core.awake?core.awake:core.mask);
        if(pin)oldMask=SetThreadAffinityMask(thread,core.mask);
        else{
            PROCESSOR_NUMBER preferred{};preferred.Number=static_cast<BYTE>(lane);
            hinted=SetThreadIdealProcessorEx(thread,&preferred,&oldIdeal)!=0;
        }
        std::fprintf(stderr,"placement %s %s physical %u mask 0x%llx preferred %u applied %d\n",
            mode,names[role],unsigned(core.id),static_cast<unsigned long long>(core.mask),unsigned(lane),int(hinted||oldMask));
    }
    ~Placement(){
        if(oldMask)SetThreadAffinityMask(GetCurrentThread(),oldMask);
        if(hinted)SetThreadIdealProcessorEx(GetCurrentThread(),&oldIdeal,nullptr);
    }
    Placement(const Placement &)=delete;
};

// Diagnostic only. One writer owns each ledger. Record the observed logical
// processor at the boundaries of each native job, then flush after shutdown.
struct Span {int64_t start,end; uint32_t first,last;};
static_assert(sizeof(Span)==24);
struct Trace {
    int role=-1;unsigned count=0;
    static constexpr unsigned capacity=140000;
    const char *prefix=nullptr;
    std::unique_ptr<Span[]> spans;
    explicit Trace(int r):role(r){
        if(role<0 || role>=9)return;
        prefix=std::getenv("ASTER19_PLACEMENT_TRACE");
        if(prefix && *prefix)spans.reset(new(std::nothrow) Span[capacity]);
    }
    void begin(){if(spans && count<capacity){
        LARGE_INTEGER q{}; QueryPerformanceCounter(&q);
        spans[count].start=q.QuadPart;spans[count].first=GetCurrentProcessorNumber();
    }}
    void end(){if(spans && count<capacity){
        LARGE_INTEGER q{};spans[count].last=GetCurrentProcessorNumber();QueryPerformanceCounter(&q);spans[count].end=q.QuadPart;++count;
    }}
    ~Trace(){
        if(count<512)return;
        char file[512];auto size=std::snprintf(file,sizeof(file),"%s-%s-%lu.place",prefix,names[role],GetCurrentThreadId());
        if(size<0 || size>=int(sizeof(file)))return;
        if(auto f=std::fopen(file,"wbx")){
            LARGE_INTEGER freq{};QueryPerformanceFrequency(&freq);
            std::fwrite(&freq.QuadPart,sizeof(int64_t),1,f);
            Topology topo;std::array<uint64_t,6> masks{};if(topo.complete)for(int j=0;j<6;++j)masks[j]=topo.cores[j].mask;
            std::fwrite(masks.data(),sizeof(uint64_t),masks.size(),f);std::fwrite(spans.get(),sizeof(Span),count,f);std::fclose(f);
        }
    }
};
}
