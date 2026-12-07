/* Switch (libnx) and Switch 2 (libounce): the dynamic core's code cache in
 * the process's JIT memory, as DOSBox-X's dual rw/rx mapping: code is
 * written through the Jit's rw view and runs from its rx view.
 * switch_jit_publish makes a written range runnable: a cache flush where
 * both views share the memory (JitType_CodeMemory), else the copy the
 * kernel makes (kaihen, Switch 2). Where only the kind that unmaps the code
 * while it is written exists, cache_remap_rw/rx transition it.
 * Only dynamic_alloc_common.h includes this. */

#ifndef DOSBOX_DYN_JIT_SWITCH_H
#define DOSBOX_DYN_JIT_SWITCH_H

#include <stdio.h>
#include <stdlib.h>
#include <switch.h>
#ifdef __SWITCH2__
#include <kaihen.h>
#endif

static Jit switch_jit;
static bool switch_jit_ok = false;
static bool switch_jit_transitions = false; /* rw and rx never mapped at once */
static bool switch_jit_is_writable = false;

/* rw view, *rx the rx view; NULL without JIT memory */
static uint8_t *switch_jit_create(size_t size, uint8_t **rx) {
    size = (size + 0xFFF) & ~(size_t)0xFFF;
    Result rc = jitCreate(&switch_jit, size);
    if (R_FAILED(rc)) {
        LOG_MSG("dyncore: jitCreate failed: %08X", (unsigned)rc);
        return NULL;
    }
#ifndef __SWITCH2__
    if (switch_jit.type != JitType_CodeMemory) {
        /* writable only while not executable */
        switch_jit_transitions = true;
        if (R_FAILED(jitTransitionToWritable(&switch_jit))) {
            jitClose(&switch_jit);
            return NULL;
        }
        switch_jit_is_writable = true;
    }
#endif
    switch_jit_ok = true;
    *rx = (uint8_t *)jitGetRxAddr(&switch_jit);
    return (uint8_t *)jitGetRwAddr(&switch_jit);
}

/* written is an address of the rw view */
static void switch_jit_publish(const void *written, size_t size) {
    if (!switch_jit_ok || !size || switch_jit_transitions)
        return;
    const size_t offset = (size_t)((const uint8_t *)written - (const uint8_t *)jitGetRwAddr(&switch_jit));
    void *run = (uint8_t *)jitGetRxAddr(&switch_jit) + offset;
#ifdef __SWITCH2__
    if (switch_jit.type != JitType_CodeMemory) {
        Result rc = kaihenPublishJitAlias(&switch_jit, offset, (void *)written, size);
        if (R_FAILED(rc)) {
            /* what would run next is not the code that was translated */
            fprintf(stderr, "[dyncore] publishing code failed: %08X\n", (unsigned)rc);
            abort();
        }
        armICacheInvalidate(run, size);
        return;
    }
#endif
    armDCacheFlush((void *)written, size);
    armICacheInvalidate(run, size);
}

static void switch_jit_writable(bool writable) {
    if (!switch_jit_ok || !switch_jit_transitions || switch_jit_is_writable == writable)
        return;
    switch_jit_is_writable = writable;
    Result rc = writable ? jitTransitionToWritable(&switch_jit) : jitTransitionToExecutable(&switch_jit);
    if (R_FAILED(rc))
        E_Exit("dyncore: JIT transition failed: %08X", (unsigned)rc);
}

#endif
