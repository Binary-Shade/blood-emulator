// Optional gfxstream transport. Only the bus worker touches resources and guest rings.
#include "blob_window.h"
struct Gfx {
    WHV_PARTITION_HANDLE part{};
    U width = 0, height = 0, refreshRate = 0;
    BlobWindow window;
    std::map<U, Q> blobs;
    std::set<U> resources, contexts;
    U scanout = 0, errors = 0;
    bool loggedHighBacking = false;
    Q frames = 0, serial = 0;
    struct Reply {
        U head;
        Chain chain;
        std::vector<B> data;
    };
    std::map<Q, Reply> waiting;
    std::mutex lock;
    std::set<Q> complete;
    std::condition_variable *wake = nullptr;
    std::atomic<bool> ready{false};
#ifdef EMU_FRAME_TRACE
    static Q ns() {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    std::atomic<Q> exits{0}, exitTime{0};
    std::map<Q,Q> arrivals;
    Q since = ns(), notices = 0, flushNs = 0, delay = 0, polls = 0, published = 0;
    void report() {
        const Q now = ns();
        fprintf(stderr, "frame120 duration=%llu mmio=%llu mmioNs=%llu notify=%llu polls=%llu fences=%llu delayNs=%llu flushNs=%llu\n",
                now - since, exits.exchange(0), exitTime.exchange(0), notices, polls, published, delay, flushNs);
        since = now;
        notices = flushNs = delay = polls = published = 0;
    }
#endif
    static void callback(void *user, stream_renderer_fence *f) {
        auto &gpu = *static_cast<Gfx *>(user);
        std::lock_guard<std::mutex> guard(gpu.lock);
        gpu.complete.insert(f->fence_id);
        gpu.ready = true;
        if (gpu.wake)
            gpu.wake->notify_one();
#ifdef EMU_FRAME_TRACE
        gpu.arrivals[f->fence_id] = ns();
#endif
    }
    void start(WHV_PARTITION_HANDLE p, U w, U h) {
        // gfxstream ranks graphics queues, adapter type and Vulkan API version.
        // Preserve the renderer's optional process-level selection override.
        stream_renderer_param options[] = {{STREAM_RENDERER_PARAM_USER_DATA, uintptr_t(this)},
                                          {STREAM_RENDERER_PARAM_RENDERER_FLAGS,
                                           STREAM_RENDERER_FLAGS_USE_VK_BIT |
                                               STREAM_RENDERER_FLAGS_USE_SURFACELESS_BIT |
                                               STREAM_RENDERER_FLAGS_VULKAN_NATIVE_SWAPCHAIN_BIT},
                                          {STREAM_RENDERER_PARAM_FENCE_CALLBACK, uintptr_t(callback)},
                                          {STREAM_RENDERER_PARAM_WIN0_WIDTH, w},
                                          {STREAM_RENDERER_PARAM_WIN0_HEIGHT, h}};
        require(!stream_renderer_init(options, _countof(options)), "gfxstream init");
        width = w;
        height = h;
        part = p;
    }
    void unmap(U id) {
        window.unmap(id, [&](Q address, Q size) {
            return SUCCEEDED(WHvUnmapGpaRange(part, address, size));
        });
    }
    void stop() {
        if (!width)
            return;
        while (!window.byId.empty())
            unmap(window.byId.begin()->first);
        fprintf(stderr, "gfxstream flushes=%llu errors=%u fences=%llu pending=%zu\n", frames, errors,
                serial, waiting.size());
        stream_renderer_teardown();
        width = 0;
        part = nullptr;
    }
    static U send(const Chain &chain, const std::vector<B> &data) {
        U sent = 0;
        for (auto s : chain)
            if (s.write) {
                U n = std::min(s.len, U(data.size()) - sent);
                memcpy(s.data, data.data() + sent, n);
                sent += n;
            }
        require(sent == data.size(), "short gfx response");
        return sent;
    }
    bool poll(Ring &q, Memory m) {
        std::set<Q> ids;
        {
            std::lock_guard<std::mutex> guard(lock);
            ids.swap(complete);
            ready = false;
#ifdef EMU_FRAME_TRACE
            ++polls;
            for (Q id : ids) {
                delay += ns() - arrivals.at(id);
                arrivals.erase(id);
                ++published;
            }
#endif
        }
        bool signal = false;
        for (auto id : ids) {
            auto it = waiting.find(id);
            if (it == waiting.end())
                continue;
            auto &r = it->second;
            U bytes = send(r.chain, r.data);
            B *u = m.at(q.used, 6 + 8 * q.count);
            B *slot = u + 4 + 8 * (q.done % q.count);
            put(slot, r.head);
            put(slot + 4, bytes);
            ++q.done;
            MemoryBarrier();
            put(u + 2, q.done);
            waiting.erase(it);
            signal = true;
        }
        MemoryBarrier();
        return signal && !(get<H>(m.at(q.avail, 2)) & 1);
    }
    U command(Memory m, Chain &chain, U head, Q bar) {
        std::vector<B> in;
        for (auto s : chain)
            if (!s.write)
                in.insert(in.end(), s.data, s.data + s.len);
        require(in.size() >= 24, "gfx header");
        auto word = [&](U at) {
            require(at + 4 <= in.size(), "short GPU command");
            return get<U>(in.data() + at);
        };
        auto wide = [&](U at) {
            require(at + 8 <= in.size(), "short GPU value");
            return get<Q>(in.data() + at);
        };
        auto backing = [&](U at, U n) {
            require(n <= 65536 && at + 16ull * n <= in.size(), "GPU backing count");
            std::vector<iovec> iov;
            for (U i = 0; i < n; i++, at += 16) {
                U len = word(at + 8);
                require(len, "empty iovec");
                const auto address = wide(at);
                iov.push_back({m.at(address, len), len});
                if (!loggedHighBacking && address >= Machine::highBase) {
                    fprintf(stderr, "gfxstream high backing GPA=0x%llx\n", address);
                    loggedHighBacking = true;
                }
            }
            return iov;
        };
        U op = word(0), flags = word(4) & 3, ctx = word(16);
        std::vector<B> out(24);
        put(out.data(), 0x1100u);
        if (flags & 1)
            memcpy(out.data() + 4, in.data() + 4, 17);
        auto reply = [&](U code, U size) {
            out.resize(size);
            put(out.data(), code);
            return out.data() + 24;
        };
        auto check = [](int err) { require(err == 0, "renderer rejected command"); };
        try {
            switch (op) {
            case 0x100: {
                auto b = reply(0x1101, 408);
                put(b + 8, width);
                put(b + 12, height);
                put(b + 16, 1u);
                break;
            }
            case 0x10a: {
                require(refreshRate != 0, "unsupported");
                auto edid = makeEdid(width, height, refreshRate);
                auto b = reply(0x1104, 1056);
                put(b, U(edid.size()));
                memcpy(b + 8, edid.data(), edid.size());
                break;
            }
            case 0x108:
            case 0x109: {
                U id = word(24);
                if (op == 0x108) {
                    require(id < 2, "capset index");
                    id = id ? 9 : 3;
                }
                require(id == 3 || id == 9, "capset");
                U version = 0, size = 0;
                stream_renderer_get_cap_set(id, &version, &size);
                require(size && size < 4096, "capset length");
                if (op == 0x108) {
                    auto b = reply(0x1102, 40);
                    put(b, id);
                    put(b + 4, version);
                    put(b + 8, size);
                } else
                    stream_renderer_fill_caps(id, word(28), reply(0x1103, 24 + size));
                break;
            }
            case 0x200: {
                U n = word(24), init = word(28);
                require(n <= 64 && in.size() >= 32 + n && ctx && !contexts.count(ctx) &&
                            (init == 0 || init == 3 || init == 9),
                        "context args");
                std::string name((char *)in.data() + 32, n);
                check(stream_renderer_context_create(ctx, n, name.c_str(), init));
                contexts.insert(ctx);
                if (ctx < 20)
                    fprintf(stderr, "gfx context %u capset %u %s\n", ctx, init, name.c_str());
                break;
            }
            case 0x201:
                if (contexts.erase(ctx))
                    stream_renderer_context_destroy(ctx);
                break;
            case 0x202:
            case 0x203:
                require(contexts.count(ctx) && resources.count(word(24)), "context resource");
                if (op == 0x202)
                    stream_renderer_ctx_attach_resource(ctx, word(24));
                else
                    stream_renderer_ctx_detach_resource(ctx, word(24));
                break;
            case 0x207: {
                U n = word(24);
                require(contexts.count(ctx) && n >= 4 && 32ull + n <= in.size() && !(n % 4), "submit size");
                stream_renderer_command request{ctx, n, in.data() + 32};
                check(stream_renderer_submit_cmd(&request));
                break;
            }
            case 0x10c: {
                U id = word(24);
                auto iov = backing(56, word(36));
                struct stream_renderer_create_blob b{word(28), word(32), wide(40), wide(48)};
                require(id && !resources.count(id) && b.size && b.size <= Machine::gpuSize, "blob size");
                check(stream_renderer_create_blob(ctx, id, &b, iov.data(), U(iov.size()), nullptr));
                blobs[id] = b.size;
                resources.insert(id);
                break;
            }
            case 0x208: {
                U id = word(24);
                Q offset = wide(32);
                require(blobs.count(id), "unknown blob");
                U cache = window.map(id, blobs.at(id), bar, offset, [&](void *page, Q addr, Q size) {
                    return SUCCEEDED(WHvMapGpaRange(part, page, addr, size,
                                                    WHvMapGpaRangeFlagRead | WHvMapGpaRangeFlagWrite));
                });
                put(reply(0x1106, 32), cache);
                break;
            }
            case 0x209:
                unmap(word(24));
                break;
            case 0x102: {
                U id = word(24);
                unmap(id);
                blobs.erase(id);
                if (resources.erase(id))
                    stream_renderer_resource_unref(id);
                if (scanout == id)
                    scanout = 0;
                break;
            }
            case 0x101:
            case 0x204: {
                stream_renderer_resource_create_args a{};
                if (op == 0x101)
                    a = {word(24), 2, word(28), 2, word(32), word(36), 1, 1, 0, 0, 1};
                else {
                    require(in.size() >= 24 + sizeof a, "3D args");
                    memcpy(&a, in.data() + 24, sizeof a);
                }
                require(a.handle && !resources.count(a.handle) && a.width && a.height &&
                            Q(a.width) * a.height <= 64 * MiB && a.depth <= 2048,
                        "resource bounds");
                check(stream_renderer_resource_create(&a, nullptr, 0));
                resources.insert(a.handle);
                break;
            }
            case 0x106: {
                auto iov = backing(32, word(28));
                check(stream_renderer_resource_attach_iov(word(24), iov.data(), int(iov.size())));
                break;
            }
            case 0x107: {
                iovec *v = nullptr;
                int count = 0;
                stream_renderer_resource_detach_iov(word(24), &v, &count);
                break;
            }
            case 0x105:
            case 0x205:
            case 0x206: {
                bool two = op == 0x105;
                stream_renderer_box box{word(24), word(28), 0, word(32), word(36), 1};
                if (!two) {
                    require(in.size() >= 72, "transfer");
                    memcpy(&box, in.data() + 24, sizeof box);
                }
                U id = word(two ? 48 : 56), level = two ? 0 : word(60), stride = two ? 0 : word(64),
                  layer = two ? 0 : word(68);
                Q offset = wide(two ? 40 : 48);
                if (op == 0x206)
                    check(stream_renderer_transfer_read_iov(id, ctx, level, stride, layer, &box, offset,
                                                            nullptr, 0));
                else
                    check(stream_renderer_transfer_write_iov(id, ctx, level, stride, layer, &box, offset,
                                                             nullptr, 0));
                break;
            }
            case 0x103:
            case 0x10d:
                require(!word(40) && (!word(44) || resources.count(word(44))), "scanout");
                scanout = word(44);
                break;
            case 0x104:
                if (scanout && word(40) == scanout) {
#ifdef EMU_FRAME_TRACE
                    Q begin = ns();
#endif
                    stream_renderer_flush(scanout);
#ifdef EMU_FRAME_TRACE
                    flushNs += ns() - begin;
                    if ((frames + 1) % 120 == 0)
                        report();
#endif
                    if (!frames++)
                        fprintf(stderr, "gfxstream first flush id=%u\n", scanout);
                }
                break;
            default:
                throw std::runtime_error("unsupported");
            }
            if (flags & 1) {
                stream_renderer_fence f{flags, ++serial, ctx, in[20]};
                require(waiting.size() < depth, "fence overflow");
                check(stream_renderer_create_fence(&f));
                waiting.emplace(serial, Reply{head, chain, std::move(out)});
                return ~1u;
            }
        } catch (const std::runtime_error &e) {
            if (errors++ < 40)
                fprintf(stderr, "gfx op=%x ctx=%u arg=%u len=%zu: %s\n", op, ctx,
                        in.size() >= 28 ? word(24) : 0, in.size(), e.what());
            reply(0x1205, 24);
        }
        return send(chain, out);
    }
};

