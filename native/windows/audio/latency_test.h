// Scripted four-period guest. Tag each last frame in memory, then erase the
// entire render buffer before passing it to WASAPI. Never emits a test signal.
struct LatencyTrace : WasapiTrace {
    struct Point { double frame, ms; };
    struct Sample { double enter=0, copy=0, publish=0, frame=0; U reported=0; };
    std::array<Sample, 512> samples{};
    std::vector<Point> clock;
    std::atomic<U> callbacks{0};
    U opens=0, empty=0, minPadding=~0u, maxPadding=0;
    Q frequency=0, written=0;
    Sound &pcm;
    LARGE_INTEGER ticks{};
    explicit LatencyTrace(Sound &s): pcm(s) {
        QueryPerformanceFrequency(&ticks);
        clock.reserve(2048);
    }
    double now() const {
        LARGE_INTEGER q;
        QueryPerformanceCounter(&q);
        return double(q.QuadPart)*1000/ticks.QuadPart;
    }
    void opened(U primed,U capacity,Q hz,LONGLONG latency) override {
        ++opens;
        written=primed;
        frequency=hz;
        printf("capacity=%u target=%u GetStreamLatency=%.2fms clock=%llu\n",capacity,primed,
               double(latency)/10000,hz);
    }
    bool render(B *out,U frames,U padding) {
        bool underrun = pcm.render(out,frames,padding);
        for(U i=0;i<frames;i++){
            U id=get<U>(out+i*4);
            if(id && id<samples.size()){
                samples[id].copy=now();
                samples[id].frame=double(written+i+1);
            }
        }
        memset(out,0,4*frames);
        return underrun;
    }
    void submitted(U count,U padding,Q position,Q timestamp) override {
        written+=count;
        if(callbacks>=5) {
            if(!padding) ++empty;
            minPadding=std::min(minPadding,padding);
            maxPadding=std::max(maxPadding,padding);
        }
        if(timestamp && position)
            clock.push_back({double(position)*48000/frequency,double(timestamp)/10000});
        ++callbacks;
    }
    double played(double frame) const {
        for(size_t i=1;i<clock.size();i++){
            auto a=clock[i-1],b=clock[i];
            if(a.frame<=frame && frame<=b.frame && b.frame>a.frame)
                return a.ms+(frame-a.frame)*(b.ms-a.ms)/(b.frame-a.frame);
        }
        throw std::runtime_error("missing IAudioClock interval");
    }
    static void stats(const char *name,std::vector<double> times) {
        std::sort(times.begin(),times.end());
        double total=0;
        for(double x:times) total+=x;
        printf("%-26s mean=%6.2f p50=%6.2f p95=%6.2f min=%6.2f max=%6.2f ms\n",name,total/times.size(),
               times[times.size()/2],times[times.size()*95/100],times.front(),times.back());
    }
};
static void testLatency(U goal, U period) {
    Guest g;
    LatencyTrace trace(g.sound);
    std::condition_variable cv;
    std::mutex mutex;
    g.sound.wake=&cv;
    WasapiOutput output;
    output.start(trace,&trace,goal);
    for(int i=0;i<250&&trace.callbacks<10;i++)Sleep(10);
    require(trace.callbacks>=10,"no clocked output");
    U size=period*4;
    require(size<=16384 && size,"latency test period");
    std::vector<B> data(size);
    B *reply[4]{};
    auto queue=[&](U id){
        put(data.data()+size-4,id);
        trace.samples[id].enter=trace.now();
        reply[(id-1)%4]=g.queue((id-1)%4,data.data(),size);
    };
    g.control(0x101,size);
    g.control(0x102);
    for(U id=1;id<=4;id++)queue(id);
    g.control(0x104);
    const U total=std::min(400u,120000u/period);
    U consumed=0;
    std::unique_lock<std::mutex> lock(mutex);
    auto deadline=Sound::Clock::now()+std::chrono::seconds(6);
    while(consumed<total){
        require(Sound::Clock::now()<deadline,"latency test timeout");
        cv.wait_for(lock,std::chrono::milliseconds(5),[&]{return g.sound.ready.load();});
        g.pump();
        while(consumed<g.tx.done && consumed<total) {
            U slot=consumed%4;
            auto &sample=trace.samples[++consumed];
            sample.publish=trace.now();
            require(get<U>(reply[slot])==Sound::ok,"TX error");
            sample.reported=get<U>(reply[slot]+4);
            queue(consumed+4);
        }
    }
    g.control(0x105);
    Sleep(100);
    output.stop();
    require(trace.opens==1,"device changed during trace");
    std::vector<double> tx, reported, tail, delivery, dispatch, intervals;
    for(U id=10;id<=total;id++){
        const auto &s=trace.samples[id];
        require(s.frame>0,"missing frame marker");
        double played=trace.played(s.frame);
        tx.push_back(s.publish-s.enter);
        reported.push_back(double(s.reported)/192);
        tail.push_back(played-s.publish);
        delivery.push_back(played-s.enter);
        dispatch.push_back(s.publish-s.copy);
        intervals.push_back(s.publish-trace.samples[id-1].publish);
    }
    printf("period=%u samples=%zu underruns=%llu empty_padding=%u padding=%u..%u frames\n",period,
           tx.size(),g.sound.underruns,trace.empty,trace.minPadding,trace.maxPadding);
    LatencyTrace::stats("TX enqueue to completion",tx);
    LatencyTrace::stats("TX completion interval",intervals);
    LatencyTrace::stats("callback to completion",dispatch);
    LatencyTrace::stats("reported latency_bytes",reported);
    LatencyTrace::stats("completion to clock",tail);
    LatencyTrace::stats("enqueue to clock (end)",delivery);
    require(!g.sound.underruns,"guest queue starved");
}
