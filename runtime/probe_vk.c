// probe_vk.h: what the texture probes share.
#include "probe_vk.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

const char *probe_name = "probe";
unsigned probe_checks;

int probe_wrong(const char *format, ...) {
    va_list a;
    va_start(a, format);
    printf("%s: FAIL ", probe_name);
    vprintf(format, a);
    printf("\n");
    va_end(a);
    return 0;
}

uint64_t probe_random(void) {   // splitmix64 (public domain, Vigna): a counter, stirred
    static uint64_t counter;
    uint64_t z = counter += 0x9e3779b97f4a7c15ull;
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ z >> 27) * 0x94d049bb133111ebull;
    return z ^ z >> 31;
}

uint32_t probe_below(uint32_t n) { return (uint32_t)((probe_random() >> 32) * n >> 32); }

void probe_noise(void *to, size_t n) {
    uint8_t *p = to;
    for (uint64_t r; n; n -= n < 8 ? n : 8, p += 8) r = probe_random(), memcpy(p, &r, n < 8 ? n : 8);
}

ProbeBuffer probe_buffer(size_t size) {
    ProbeBuffer b;
    b.at = vk_staging(size, &b.buffer, &b.memory);
    return b;
}

void probe_buffer_seen(const ProbeBuffer *b) { vmaInvalidateAllocation(vk_ctx()->vma, b->memory, 0, VK_WHOLE_SIZE); }

void probe_buffer_free(ProbeBuffer *b) {
    vmaDestroyBuffer(vk_ctx()->vma, b->buffer, b->memory);
    memset(b, 0, sizeof *b);
}

const ProbeUse PROBE_ANY = {VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT},
               PROBE_COPY_READ = {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT},
               PROBE_COPY_WRITE = {VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
               PROBE_FILL = {VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT},
               PROBE_CPU = {VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT};

void probe_barrier(VkCommandBuffer cb, ProbeUse before, ProbeUse after) {
    VkMemoryBarrier2 all = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, NULL, before.stage, before.access, after.stage, after.access};
    vkCmdPipelineBarrier2(cb, &(VkDependencyInfo){.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO, .memoryBarrierCount = 1,
                                                  .pMemoryBarriers = &all});
}

int probe_end(int right, char validation[64]) {
    vk_mem_shutdown();
    vk_shutdown();
    long errors = vk_validation_errors_total();
    vk_validation_summary(validation, errors);
    if (right && !errors) return 1;
    printf("%s: FAILED (%s, %s)\n", probe_name, right ? "checks passed" : "a check failed", validation);
    return 0;
}
