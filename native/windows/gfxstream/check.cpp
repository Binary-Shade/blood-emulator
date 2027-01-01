#include "../machine.h"
#include <map>
#include <cstdio>
#include "renderer_api.h"
#include "virtgpu_gfxstream_protocol.h"
#include "blob_window.h"
#include "blob_window_test.h"

static void complete(void *event, stream_renderer_fence *fence) {
    if (fence->fence_id == 42)
        SetEvent(event);
}

template<class Caps>
static bool exercise(HANDLE event, uint32_t id) {
    uint32_t version = 0, bytes = 0;
    stream_renderer_get_cap_set(id, &version, &bytes);
    Caps caps{};
    if (bytes != sizeof caps)
        return false;
    stream_renderer_fill_caps(id, version, &caps);
    printf("Capset %u protocol %u, ring %u, buffer %u, alignment %u\n", id, caps.protocolVersion,
           caps.ringSize, caps.bufferSize, caps.blobAlignment);
    if (caps.protocolVersion != 1 || !caps.ringSize || !caps.bufferSize ||
        stream_renderer_context_create(1, 5, "probe", id))
        return false;
    struct stream_renderer_create_blob blob{STREAM_BLOB_MEM_HOST3D, STREAM_BLOB_FLAG_USE_MAPPABLE,
                                             0, uint64_t(caps.bufferSize) + caps.ringSize};
    bool ok = false;
    if (!stream_renderer_create_blob(1, 2, &blob, nullptr, 0, nullptr)) {
        stream_renderer_ctx_attach_resource(1, 2);
        void *page = nullptr;
        uint64_t size = 0;
        if (!stream_renderer_resource_map(2, &page, &size)) {
            printf("Mapped %llu bytes at page offset %zu\n", size, uintptr_t(page) % 4096);
            ok = page && size >= blob.size && !(uintptr_t(page) % 4096);
            if (stream_renderer_resource_unmap(2))
                ok = false;
        }
        if (ok)
            ok = exerciseWindow(blob);
        stream_renderer_ctx_detach_resource(1, 2);
        stream_renderer_resource_unref(2);
    }
    uint32_t placeholder = GFXSTREAM_PLACEHOLDER_COMMAND_VK;
    stream_renderer_command cmd{1, sizeof placeholder, reinterpret_cast<uint8_t *>(&placeholder)};
    stream_renderer_fence fence{STREAM_RENDERER_FLAG_FENCE, 42};
    ok = ok && !stream_renderer_submit_cmd(&cmd) && !stream_renderer_create_fence(&fence) &&
         WaitForSingleObject(event, 3000) == WAIT_OBJECT_0;
    stream_renderer_context_destroy(1);
    return ok;
}

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!event)
        return 1;
    stream_renderer_param params[] = {
        {STREAM_RENDERER_PARAM_USER_DATA, uintptr_t(event)},
        {STREAM_RENDERER_PARAM_RENDERER_FLAGS,
         STREAM_RENDERER_FLAGS_USE_VK_BIT | STREAM_RENDERER_FLAGS_USE_SURFACELESS_BIT |
         STREAM_RENDERER_FLAGS_VULKAN_NATIVE_SWAPCHAIN_BIT},
        {STREAM_RENDERER_PARAM_FENCE_CALLBACK, uintptr_t(complete)},
        {STREAM_RENDERER_PARAM_WIN0_WIDTH, 1280},
        {STREAM_RENDERER_PARAM_WIN0_HEIGHT, 720}};
    if (stream_renderer_init(params, _countof(params))) {
        CloseHandle(event);
        return 1;
    }
    bool ok = exercise<gfxstream::vulkanCapset>(event, VIRTGPU_CAPSET_GFXSTREAM_VULKAN) &&
              exercise<gfxstream::composerCapset>(event, VIRTGPU_CAPSET_GFXSTREAM_COMPOSER);
    stream_renderer_teardown();
    CloseHandle(event);
    puts(ok ? "PASS Vulkan and composer capsets, contexts, blobs, placeholders and fences" : "FAIL renderer check");
    return ok ? 0 : 1;
}
