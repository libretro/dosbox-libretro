/* Switch 2 (libounce): the dynrec's code cache in the process's JIT memory.
 * Code runs at the cache's addresses (the Jit's rx view) and is written
 * through CACHE_RW(pos) (its rw view); cache_publish makes a written range
 * runnable. Only dyn_cache.h includes this. */

#ifndef DOSBOX_DYN_CACHE_SWITCH2_H
#define DOSBOX_DYN_CACHE_SWITCH2_H

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <switch.h>
#include <kaihen.h>

static Jit switch2_jit;

/* NULL where the process gets no JIT, or only the kind that unmaps the code
 * while it is written: blocks are written while others run. */
static Bit8u *switch2_jit_create(size_t size) {
	Result rc = jitCreate(&switch2_jit, size);
	if (R_FAILED(rc)) {
		printf("[JIT] jitCreate failed: %08X\n", (unsigned)rc);
		return NULL;
	}
	if (switch2_jit.type != JitType_CodeMemory && switch2_jit.rw_addr == switch2_jit.src_addr) {
		printf("[JIT] no separate writable view of the code\n");
		jitClose(&switch2_jit);
		return NULL;
	}
	return (Bit8u *)switch2_jit.rx_addr;
}

#define CACHE_RW(pos) ((Bit8u *)(pos) - (Bit8u *)switch2_jit.rx_addr + (Bit8u *)switch2_jit.rw_addr)

/* mem is an address of the running view */
static void cache_publish(const Bit8u *mem, size_t size) {
	if (!size)
		return;
	const size_t offset = (size_t)(mem - (const Bit8u *)switch2_jit.rx_addr);
	void *written = (Bit8u *)switch2_jit.rw_addr + offset;
	if (switch2_jit.type == JitType_CodeMemory) {
		armDCacheFlush(written, size);
	} else {
		Result rc = kaihenPublishJitAlias(&switch2_jit, offset, written, size);
		if (R_FAILED(rc)) {
			/* what would run next is not the code that was translated */
			printf("[JIT] publishing code failed: %08X\n", (unsigned)rc);
			abort();
		}
	}
	armICacheInvalidate((void *)mem, size);
}

#endif
