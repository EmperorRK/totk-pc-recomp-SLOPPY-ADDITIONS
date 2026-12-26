// The game's shaders as tools/shader_census.py wrote them, for the probes (probe_census.c).
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "nvn_obj.h"

typedef struct {
    const char *key;                    // 64 characters: names the code file
    const char *source;                 // the file of the game it is from; shaders of one file belong together
    int source_len, stage;              // GFX_STAGE_*
    uint32_t constants;                 // bytes of the constant bank behind the code
    uint32_t group[3];                  // of a compute shader
} CensusShader;
typedef struct { char *root, *text; CensusShader *shader; int n; } Census;      // shader: in order of source, then stage

int census_open(Census *c);             // 0: there is no census of any version above the exe, or nothing in it
void census_close(Census *c);
// A program of these shaders, one a stage, as the game hands it to NVN. It stays, as pipelines may name it. NULL: no file.
prog_t *census_program(const Census *c, const CensusShader *const *s, int n);
