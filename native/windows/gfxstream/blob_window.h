// Included by the GPU transport inside vio. Keep mappings indexed by guest address
// so the two neighbouring ranges are sufficient to check for overlap.
struct BlobWindow {
    struct Range { U id; Q size; };
    std::map<Q, Range> byAddress;
    std::map<U, Q> byId;

    template<class Map> U map(U id, Q size, Q bar, Q offset, Map publish) {
        require(bar == Machine::gpuBase && !byId.count(id), "blob BAR");
        require(size && size <= Machine::gpuSize && !(offset % 4096) && !(size % 4096) &&
                    offset <= Machine::gpuSize - size, "blob range");
        const Q address = bar + offset;
        auto next = byAddress.lower_bound(address);
        if (next != byAddress.end())
            require(address + size <= next->first, "blob overlaps next mapping");
        if (next != byAddress.begin()) {
            auto prev = std::prev(next);
            require(prev->first + prev->second.size <= address, "blob overlaps prior mapping");
        }

        U cache = 0;
        void *page = nullptr;
        Q bytes = 0;
        require(!stream_renderer_resource_map_info(id, &cache), "blob cache mode");
        require(!stream_renderer_resource_map(id, &page, &bytes), "blob backing");
        try {
            require(page && !(uintptr_t(page) % 4096) && bytes >= size, "blob backing alignment or size");
            // Allocate both records before publishing pages. Roll back if WHP rejects them.
            byId.emplace(id, address);
            byAddress.emplace_hint(next, address, Range{id, size});
            require(publish(page, address, size), "WHP mapping");
        } catch (...) {
            byId.erase(id);
            byAddress.erase(address);
            stream_renderer_resource_unmap(id);
            throw;
        }
        return cache & 15u;
    }

    template<class Unmap> void unmap(U id, Unmap revoke) {
        auto it = byId.find(id);
        if (it == byId.end())
            return;
        auto range = byAddress.find(it->second);
        // A failed revoke must retain both the backing and its address reservation.
        require(revoke(range->first, range->second.size), "WHP unmap");
        byAddress.erase(range);
        byId.erase(it);
        require(!stream_renderer_resource_unmap(id), "renderer unmap");
    }
};
