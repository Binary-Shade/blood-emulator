struct Input {
    struct Event {
        H type, code;
        U value;
    };
    std::deque<Event> events;
    B select = 0, sub = 0;
    U width=640,height=480;
    bool live=false;
    std::array<Q,10> contacts{};
    std::set<H> keys;
    U tracking=0;
    void key(H code,bool down){
        if(!code || (down && events.size()>2048))return;
        if(down?!keys.insert(code).second:!keys.erase(code))return;
        events.push_back({1,code,U(down)});
        events.push_back({});
    }
    void touch(Q id,bool down,U x,U y){
        auto find=[&](Q value){return std::find(contacts.begin(),contacts.end(),value);};
        auto it=find(id);
        if(!down && it==contacts.end())return;
        if(down && events.size()>2048)return;
        bool begin=it==contacts.end();
        if(begin){
            it=find(0);
            if(it==contacts.end())return;
            if(std::all_of(contacts.begin(),contacts.end(),[](Q v){return !v;}))
                events.push_back({1,330,1});
            *it=id;
        }
        events.push_back({3,47,U(it-contacts.begin())});
        if(down){
            if(begin)events.push_back({3,57,++tracking%65535});
            events.push_back({3,53,std::min(width-1,x)});
            events.push_back({3,54,std::min(height-1,y)});
        }else{
            *it=0;
            events.push_back({3,57,~0u});
            if(std::all_of(contacts.begin(),contacts.end(),[](Q v){return !v;}))
                events.push_back({1,330,0});
        }
        events.push_back({});
    }
    void release(){
        for(Q id:contacts)if(id)touch(id,false,0,0);
        while(!keys.empty())key(*keys.begin(),false);
    }
    void config(WHV_EMULATOR_MEMORY_ACCESS_INFO &m, U pos) {
        B config[136]{};
        require(pos <= sizeof config - m.AccessSize, "input config");
        if (m.Direction) {
            if (!pos)
                select = m.Data[0];
            if (pos == 1)
                sub = m.Data[0];
            return;
        }
        config[0] = select;
        config[1] = sub;
        auto bit = [&](U index) {
            config[8 + index / 8] |= B(1u << (index % 8));
            config[2] = std::max(config[2], B(index / 8 + 1));
        };
        if (select == 1) {
            const char *name=live?"Blood Touch Keyboard":"M3 Input";
            config[2]=B(strlen(name));
            memcpy(config+8,name,config[2]);
        }
        if (select == 0x10)
            bit(1); // direct touch
        if (select == 0x11 && sub == 1) {
            if(live){
                for(U key=1;key<=83;key++)bit(key);
                for(U key:{87,88,96,97,98,100,102,103,104,105,106,107,108,109,110,111,114,115,158,172,580})bit(key);
            }
            bit(30);
            bit(330);
        }
        if (select == 0x11 && sub == 3) {
            bit(47);
            bit(53);
            bit(54);
            bit(57);
        }
        if (select == 0x12) {
            config[2] = 20;
            put(config + 12, sub == 47 ? (live?9u:1u) : sub == 53 ? width-1 : sub == 54 ? height-1 : 65535u);
        }
        memcpy(m.Data, config + pos, m.AccessSize);
    }
    void inject() {
        require(events.empty(), "input pending");
        events = {{1, 30, 1},   {0, 0, 0},    {1, 30, 0},   {0, 0, 0},    {1, 330, 1}, {3, 47, 0},
                  {3, 57, 1},   {3, 53, 100}, {3, 54, 200}, {3, 47, 1},   {3, 57, 2},  {3, 53, 300},
                  {3, 54, 400}, {0, 0, 0},    {3, 47, 0},   {3, 53, 125}, {0, 0, 0},   {3, 57, ~0u},
                  {3, 47, 1},   {3, 57, ~0u}, {1, 330, 0},  {0, 0, 0}};
    }
    U send(Chain &c) {
        if (events.empty())
            return ~0u;
        require(c.size() == 1 && c.front().write && c.front().len >= 8, "input slot");
        put(c.front().data, events.front());
        events.pop_front();
        return 8;
    }
};
// One framed test exchange over the first virtconsole port.
struct Console {
    std::vector<B> received;
    std::deque<B> reply;
    bool complete = false;
    U transfer(Chain &c, U queue, Input &input) {
        U count = 0;
        if (queue == 0 && reply.empty())
            return ~0u;
        for (auto s : c) {
            require(s.write == (queue == 0), "console direction");
            if (!queue) {
                for (U i = 0; i < s.len && !reply.empty(); i++) {
                    s.data[i] = reply.front();
                    reply.pop_front();
                    count++;
                }
            } else {
                require(s.len <= 28 - received.size(), "console frame length");
                received.insert(received.end(), s.data, s.data + s.len);
                if (received.size() == 28) {
                    auto p = received.data();
                    require(get<U>(p) == 0x334d5545 && get<H>(p + 4) == 1 && get<H>(p + 6) == 1 &&
                                get<U>(p + 8) == 4 && get<U>(p + 12) == 1 && get<Q>(p + 16) == 1 &&
                                !memcmp(p + 24, "PING", 4) && !complete,
                            "console frame");
                    put(p + 6, H(2));
                    memcpy(p + 24, "PONG", 4);
                    reply.assign(received.begin(), received.end());
                    received.clear();
                    complete = true;
                    input.inject();
                }
            }
        }
        return count;
    }
};
