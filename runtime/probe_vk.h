// What the texture probes (tex_probe.c, tex_probe_tiles.c, astc_probe.c) share: saying what went wrong, random bytes that
// are the same in every run, buffers the CPU sees, barriers, and the last line.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "vk.h"

extern const char *probe_name;   // "probe-vkmem": what the lines begin with
extern unsigned probe_checks;    // conditions that held so far

int probe_wrong(const char *format, ...) __attribute__((format(printf, 1, 2)));   // prints the FAIL line; 0
// In a function that returns 1 for right and 0 for wrong
#define EXPECT(condition, ...) do { if (!(condition)) return probe_wrong(__VA_ARGS__); probe_checks++; } while (0)

uint64_t probe_random(void);
uint32_t probe_below(uint32_t n);   // 0 to n - 1
void probe_noise(void *to, size_t n);

typedef struct { uint8_t *at; VkBuffer buffer; VmaAllocation memory; } ProbeBuffer;
ProbeBuffer probe_buffer(size_t size);          // inside vk_upload_begin/end or outside
void probe_buffer_seen(const ProbeBuffer *b);   // after the GPU wrote it, before the CPU reads
void probe_buffer_free(ProbeBuffer *b);

typedef struct { VkPipelineStageFlags2 stage; VkAccessFlags2 access; } ProbeUse;
extern const ProbeUse PROBE_ANY, PROBE_COPY_READ, PROBE_COPY_WRITE, PROBE_FILL, PROBE_CPU;
void probe_barrier(VkCommandBuffer cb, ProbeUse before, ProbeUse after);

// Takes the renderer down and prints a FAIL line, or returns 1 with what the validation layer said
int probe_end(int right, char validation[64]);
