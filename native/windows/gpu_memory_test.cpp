// Isolated WHP experiment. No Android disks, display, or Release dependencies.
#include "board.h"
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
struct Probe {
    static constexpr Q gpa = 0x140000000ull;
    WHV_PARTITION_HANDLE part{};
    B *ram{};
    bool vp = false, mapped = false;
    ~Probe() {
        if (vp)
            WHvDeleteVirtualProcessor(part, 0);
        if (mapped)
            WHvUnmapGpaRange(part, gpa, 4096);
        if (part)
            WHvDeletePartition(part);
        if (ram)
            VirtualFree(ram, 0, MEM_RELEASE);
    }
    void start() {
        U one = 1;
        wh(WHvCreatePartition(&part), "create");
        wh(WHvSetPartitionProperty(part, WHvPartitionPropertyCodeProcessorCount, &one, 4), "cpu");
        wh(WHvSetupPartition(part), "setup");
        ram = (B *)VirtualAlloc(nullptr, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        require(ram, "allocate RAM");
        // PAE: code below 2 MiB is identity mapped, VA 2 MiB selects one page at GPA 5 GiB.
        put(ram + 0x1000, Q(0x2001));
        put(ram + 0x2000, Q(0x83));
        put(ram + 0x2008, Q(0x3003));
        put(ram + 0x3000, gpa | 3);
        // mov eax,[0x200000]; inc eax; mov [0x200000],eax; out 0x80,eax
        const B code[] = {0xa1, 0, 0, 0x20, 0, 0x40, 0xa3, 0, 0, 0x20, 0, 0xe7, 0x80, 0xf4};
        memcpy(ram + 0x4000, code, sizeof code);
        wh(WHvMapGpaRange(part, ram, 0, 65536,
                          WHvMapGpaRangeFlagRead | WHvMapGpaRangeFlagWrite | WHvMapGpaRangeFlagExecute),
           "low RAM");
        wh(WHvCreateVirtualProcessor(part, 0, 0), "VP");
        vp = true;
        WHV_REGISTER_NAME names[] = {WHvX64RegisterCs,     WHvX64RegisterDs,  WHvX64RegisterSs,
                                     WHvX64RegisterCr0,    WHvX64RegisterCr3, WHvX64RegisterCr4,
                                     WHvX64RegisterRflags, WHvX64RegisterRip};
        WHV_REGISTER_VALUE r[8]{};
        for (int i = 0; i < 3; i++) {
            r[i].Segment.Limit = 0xffffffff;
            r[i].Segment.Selector = i ? 16 : 8;
            r[i].Segment.Attributes = i ? 0xc093 : 0xc09b;
        }
        r[3].Reg64 = 0x80000011;
        r[4].Reg64 = 0x1000;
        r[5].Reg64 = 0x30;
        r[6].Reg64 = 2;
        r[7].Reg64 = 0x4000;
        wh(WHvSetVirtualProcessorRegisters(part, 0, names, 8, r), "registers");
    }
    WHV_RUN_VP_EXIT_CONTEXT run() {
        WHV_RUN_VP_EXIT_CONTEXT e{};
        wh(WHvRunVirtualProcessor(part, 0, &e, sizeof e), "run");
        return e;
    }
    void exchange(void *page, U expected) {
        require(!(uintptr_t(page) & 4095), "page alignment");
        WHV_REGISTER_NAME name = WHvX64RegisterRip;
        WHV_REGISTER_VALUE rip{};
        rip.Reg64 = 0x4000;
        wh(WHvSetVirtualProcessorRegisters(part, 0, &name, 1, &rip), "rewind");
        auto fault = run();
        require(fault.ExitReason == WHvRunVpExitReasonMemoryAccess && fault.MemoryAccess.Gpa == gpa,
                "unmapped access did not exit at 5 GiB");
        wh(WHvMapGpaRange(part, page, gpa, 4096, WHvMapGpaRangeFlagRead | WHvMapGpaRangeFlagWrite),
           "runtime map");
        mapped = true;
        auto done = run();
        require(done.ExitReason == WHvRunVpExitReasonX64IoPortAccess &&
                    done.IoPortAccess.PortNumber == 0x80 && U(done.IoPortAccess.Rax) == expected + 1,
                "guest read");
        wh(WHvUnmapGpaRange(part, gpa, 4096), "runtime unmap");
        mapped = false;
        require(get<U>((B *)page) == expected + 1, "guest write");
    }
};
#define PROC(fn)                                                                                        \
    auto fn = reinterpret_cast<PFN_##fn>(GetProcAddress(lib, #fn));                                     \
    require(fn != nullptr, #fn)
#define CHECKVK(call) require((call) == VK_SUCCESS, #call)
static void checkGpu(Probe &vm) {
    auto lib = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    require(lib, "Vulkan loader");
    PROC(vkCreateInstance);
    PROC(vkEnumeratePhysicalDevices);
    PROC(vkGetPhysicalDeviceProperties);
    PROC(vkGetPhysicalDeviceQueueFamilyProperties);
    PROC(vkGetPhysicalDeviceMemoryProperties);
    PROC(vkCreateDevice);
    PROC(vkGetDeviceQueue);
    PROC(vkCreateBuffer);
    PROC(vkGetBufferMemoryRequirements);
    PROC(vkAllocateMemory);
    PROC(vkBindBufferMemory);
    PROC(vkMapMemory);
    PROC(vkUnmapMemory);
    PROC(vkCreateCommandPool);
    PROC(vkAllocateCommandBuffers);
    PROC(vkBeginCommandBuffer);
    PROC(vkCmdFillBuffer);
    PROC(vkCmdCopyBuffer);
    PROC(vkCmdPipelineBarrier);
    PROC(vkEndCommandBuffer);
    PROC(vkQueueSubmit);
    PROC(vkQueueWaitIdle);
    PROC(vkDestroyBuffer);
    PROC(vkFreeMemory);
    PROC(vkDestroyCommandPool);
    PROC(vkDestroyDevice);
    PROC(vkDestroyInstance);
    VkInstance instance{};
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    CHECKVK(vkCreateInstance(&ci, nullptr, &instance));
    U n = 0;
    CHECKVK(vkEnumeratePhysicalDevices(instance, &n, nullptr));
    std::vector<VkPhysicalDevice> devices(n);
    CHECKVK(vkEnumeratePhysicalDevices(instance, &n, devices.data()));
    VkPhysicalDevice gpu{};
    Q best = 0;
    for (auto candidate : devices) {
        VkPhysicalDeviceProperties prop{};
        vkGetPhysicalDeviceProperties(candidate, &prop);
        U count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
        std::vector<VkQueueFamilyProperties> queues(count);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, queues.data());
        bool graphics = false;
        for (auto &q : queues)
            graphics |= (q.queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
        VkPhysicalDeviceMemoryProperties mem{};
        vkGetPhysicalDeviceMemoryProperties(candidate, &mem);
        constexpr U flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        bool coherent = false;
        for (U i=0; i<mem.memoryTypeCount; ++i)
            coherent |= (mem.memoryTypes[i].propertyFlags & flags) == flags;
        if (!graphics || !coherent) continue;
        Q rank = prop.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 :
                 prop.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
        Q score = (rank << 32) | prop.apiVersion;
        if (score > best) {
            gpu = candidate;
            best = score;
        }
    }
    require(gpu, "no Vulkan graphics queue with coherent host memory");
    VkPhysicalDeviceProperties selected{};
    vkGetPhysicalDeviceProperties(gpu, &selected);
    printf("Selected %s device %04x\n", selected.deviceName, selected.deviceID);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, nullptr);
    std::vector<VkQueueFamilyProperties> families(n);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu, &n, families.data());
    U family = 0;
    while (family < n && !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
        ++family;
    require(family < n, "graphics queue");
    float priority = 1.f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = family;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    VkDevice device{};
    CHECKVK(vkCreateDevice(gpu, &di, nullptr, &device));
    VkQueue queue{};
    vkGetDeviceQueue(device, family, 0, &queue);
    VkPhysicalDeviceMemoryProperties types{};
    vkGetPhysicalDeviceMemoryProperties(gpu, &types);
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex = family;
    VkCommandPool pool{};
    CHECKVK(vkCreateCommandPool(device, &pi, nullptr, &pool));
    VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    ca.commandPool = pool;
    ca.commandBufferCount = 1;
    unsigned passed = 0;
    for (U i = 0; i < types.memoryTypeCount; i++) {
        auto flags = types.memoryTypes[i].propertyFlags;
        if ((flags & 6) != 6)
            continue; // HOST_VISIBLE | HOST_COHERENT
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = 8192;
        bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkBuffer buffer{};
        CHECKVK(vkCreateBuffer(device, &bi, nullptr, &buffer));
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(device, buffer, &req);
        if (!(req.memoryTypeBits & (1u << i))) {
            vkDestroyBuffer(device, buffer, nullptr);
            continue;
        }
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.memoryTypeIndex = i;
        ai.allocationSize = req.size;
        VkDeviceMemory memory{};
        CHECKVK(vkAllocateMemory(device, &ai, nullptr, &memory));
        CHECKVK(vkBindBufferMemory(device, buffer, memory, 0));
        void *page{};
        CHECKVK(vkMapMemory(device, memory, 0, VK_WHOLE_SIZE, 0, &page));
        printf("Vulkan memory type %u flags 0x%x page offset %zu\n", i, flags, uintptr_t(page) & 4095);
        U marker = 0x71230000 + i;
        auto submit = [&](bool fill) {
            VkCommandBuffer cmd{};
            CHECKVK(vkAllocateCommandBuffers(device, &ca, &cmd));
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            CHECKVK(vkBeginCommandBuffer(cmd, &begin));
            if (fill)
                vkCmdFillBuffer(cmd, buffer, 0, 8192, marker);
            else {
                VkBufferCopy copy{0, 4096, 4};
                vkCmdCopyBuffer(cmd, buffer, buffer, 1, &copy);
            }
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1,
                                 &barrier, 0, nullptr, 0, nullptr);
            CHECKVK(vkEndCommandBuffer(cmd));
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            CHECKVK(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE));
            CHECKVK(vkQueueWaitIdle(queue));
        };
        submit(true);
        require(get<U>((B *)page) == marker, "GPU fill");
        vm.exchange(page, marker);
        submit(false);
        require(get<U>((B *)page + 4096) == marker + 1, "GPU read of guest result");
        printf("PASS GPU fill -> guest increment -> GPU copy, type %u\n", i);
        ++passed;
        vkUnmapMemory(device, memory);
        vkDestroyBuffer(device, buffer, nullptr);
        vkFreeMemory(device, memory, nullptr);
    }
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroyInstance(instance, nullptr);
    FreeLibrary(lib);
    require(passed != 0, "no coherent host-visible buffer memory");
}
int main() {
    try {
        Probe vm;
        vm.start();
        B *pages;
        // Use independent backing to avoid a second GPA alias of low RAM.
        pages = (B *)VirtualAlloc(nullptr, 8192, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        require(pages, "test pages");
        for (U i = 0; i < 100; i++) {
            B *p = pages + 4096 * (i % 2);
            put(p, i * 7);
            vm.exchange(p, i * 7);
            if (i)
                require(get<U>(pages + 4096 * ((i + 1) % 2)) == (i - 1) * 7 + 1, "stale backing");
        }
        VirtualFree(pages, 0, MEM_RELEASE);
        puts("PASS 100 WHP map/unmap cycles at GPA 5 GiB");
        checkGpu(vm);
        return 0;
    } catch (const std::exception &e) {
        fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
