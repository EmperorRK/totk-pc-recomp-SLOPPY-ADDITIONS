// The game's shaders for the self-tests (--probe-shader, --probe-vkexec), as tools/shader_census.py --version <v> collected
// them: build/<v>/shaders in the nearest folder above the program that has one, with jobs.json and code/<key>.code. That of
// the running version is taken first; for a test any other will do.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "gfx.h"
#include "platform/platform.h"

typedef struct { const char *at; size_t n; } CensusText;    // in the file, not ended by 0
typedef struct { CensusText key, stage, c1, source; uint32_t local[3]; } CensusJob;
typedef struct { char folder[PLAT_PATH_MAX * 2]; char *text; CensusJob *job; size_t jobs; } Census;

int census_open(Census *c);              // 0: there is none
int census_is(CensusText t, const char *s);
const GfxShader *census_shader(const Census *c, const CensusJob *j);     // asked for with what the game would hand over; not from two threads at once
