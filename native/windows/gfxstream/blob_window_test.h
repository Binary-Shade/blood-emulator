// The renderer owns real ring blobs. Model GPA publication locally without a VM.
static bool exerciseWindow(const struct stream_renderer_create_blob &blob) {
    if (stream_renderer_create_blob(1, 3, &blob, nullptr, 0, nullptr))
        return false;
    bool ok = false;
    try {
        BlobWindow window;
        constexpr Q base = Machine::gpuBase, limit = Machine::gpuSize;
        const Q size = blob.size;
        std::map<Q, void *> pages;
        auto publish = [&](void *page, Q address, Q bytes) {
            return bytes == size && pages.emplace(address, page).second;
        };
        auto revoke = [&](Q address, Q bytes) { return bytes == size && pages.erase(address) == 1; };
        auto reject = [](auto operation) {
            try {
                operation();
            } catch (const std::runtime_error &) {
                return;
            }
            throw std::runtime_error("invalid mapping accepted");
        };
        reject([&] { window.map(2, size, base, 1, publish); });
        reject([&] { window.map(2, size, base, limit - size + 4096, publish); });
        reject([&] { window.map(2, size, base, ~4095ull, publish); });
        reject([&] { window.map(2, size, base, 0, [](void *, Q, Q) { return false; }); });
        require(window.byId.empty() && window.byAddress.empty(), "map rollback");
        window.map(2, size, base, size, publish);
        reject([&] { window.map(2, size, base, 0, publish); });
        reject([&] { window.map(3, size, base, size - 4096, publish); });
        reject([&] { window.map(3, size, base, size + 4096, publish); });
        window.map(3, size, base, 0, publish);
        require(pages.size() == 2 && pages.at(base) != pages.at(base + size), "adjacent pages");
        reject([&] { window.unmap(2, [](Q, Q) { return false; }); });
        require(window.byId.size() == 2 && window.byAddress.size() == 2, "unmap rollback");
        window.unmap(2, revoke);
        window.unmap(3, revoke);
        window.map(3, size, base, size, publish);
        window.unmap(3, revoke);
        window.map(2, size, base, limit - size, publish);
        window.unmap(2, revoke);
        require(pages.empty() && window.byId.empty() && window.byAddress.empty(), "mapping leak");
        puts("PASS host-visible BAR bounds, overlap, rollback, reuse (simulated GPA publication)");
        ok = true;
    } catch (const std::exception &e) {
        fprintf(stderr, "BAR test failed: %s\n", e.what());
    }
    stream_renderer_resource_unref(3);
    return ok;
}
