// A setting that is asked for far more often than it changes, from any thread. Looking a setting up compares names and
// takes cfg.c's lock; this remembers the answer until some setting changes (cfg_version).
#pragma once
#include <stdint.h>

#include "cfg.h"

typedef struct {
    const char *name;
    int32_t value;
    uint32_t known;   // the version the value belongs to plus one; 0 before the first look
} CfgLiveBool;

static inline int cfg_live_bool(CfgLiveBool *s) {
    uint32_t now = (uint32_t)cfg_version() + 1;
    if (__atomic_load_n(&s->known, __ATOMIC_ACQUIRE) != now) {
        __atomic_store_n(&s->value, cfg_bool(s->name), __ATOMIC_RELAXED);
        __atomic_store_n(&s->known, now, __ATOMIC_RELEASE);   // after the value, so nobody pairs it with the old one
    }
    return __atomic_load_n(&s->value, __ATOMIC_RELAXED);
}
