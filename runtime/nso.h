// NSO files, the Switch's executables (nso.c). A file has three segments, each packed with LZ4 or as it is, and an image size
// that includes the zeroed memory after them.
#pragma once
#include <stddef.h>
#include <stdint.h>

enum { NSO_TEXT, NSO_RODATA, NSO_DATA, NSO_SEGMENTS };

typedef struct {
    uint32_t at, size;            // in the image
    const uint8_t *stored;        // in the file
    uint32_t stored_size;
    int packed;
} NsoSegment;

typedef struct {
    NsoSegment segment[NSO_SEGMENTS];
    uint64_t image_size;          // in whole pages
} Nso;

// Both return NULL, or what is wrong with the file. The segments point into it.
const char *nso_open(Nso *nso, const uint8_t *file, size_t length);
const char *nso_unpack(const NsoSegment *segment, uint8_t *to);   // segment->size bytes

int lz4_unpack(const uint8_t *from, size_t length, uint8_t *to, size_t size);   // a block; 1 if it gives exactly size bytes
