/*
 * DOSBox-X's config.h for the libretro core, in place of the one configure
 * writes (the core is built by libretro/Makefile on every platform the
 * buildbot has, without autotools). Based on configure's output for Linux,
 * with what a libretro core does not do left out: OpenGL output, KVM,
 * parallel/serial pass-through, ALSA, process priorities, screenshots.
 */
#ifndef DOSBOX_X_LIBRETRO_CONFIG_H
#define DOSBOX_X_LIBRETRO_CONFIG_H

#define C_SDL1 1
#define C_FPU 1
#define C_DYNREC 1
#define C_HAS_ATTRIBUTE 1
#define C_HAS_BUILTIN_EXPECT 1
#define C_ATTRIBUTE_ALWAYS_INLINE 1

#if defined(__x86_64__) || defined(_M_X64)
#define C_TARGETCPU X86_64
#define C_UNALIGNED_MEMORY 1
#define C_FPU_X86 1
#elif defined(__i386__) || defined(_M_IX86)
#define C_TARGETCPU X86
#define C_UNALIGNED_MEMORY 1
#define C_FPU_X86 1
#elif defined(__aarch64__) || defined(_M_ARM64)
#define C_TARGETCPU ARMV8LE
#define C_UNALIGNED_MEMORY 1
#elif defined(__arm__)
#define C_TARGETCPU ARMV7LE
#else
#undef C_DYNREC
#endif
/* Vita, 3DS, Wii U, iOS and tvOS: no executable memory the core can get
 * the way it does elsewhere, so the interpreter */
#if defined(VITA) || defined(_3DS) || defined(WIIU) || defined(IOS)
#undef C_DYNREC
#endif
/* Switch and Switch 2: the dynamic core runs in their JIT memory
 * (src/cpu/dyn_jit_switch.h) */

#if !defined(_WIN32) && !defined(HAVE_LIBNX) && !defined(__SWITCH2__) && \
    !defined(VITA) && !defined(_3DS) && !defined(WIIU)
#define C_HAVE_MMAP 1
#define C_HAVE_MPROTECT 1
#define C_HAVE_POSIX_MEMALIGN 1
#define DB_HAVE_CLOCK_GETTIME 1
#define DIRENT_HAS_D_TYPE 1
#define HAVE_PWD_H 1
#define HAVE_REALPATH 1
#define HAVE_NETINET_IN_H 1
#define HAVE_SYS_SOCKET_H 1
#endif
#if defined(__linux__) && !defined(__ANDROID__)
#define LINUX 1
#endif
#if defined(VITA) || defined(_3DS) || defined(WIIU)
#include <limits.h>
#ifndef PATH_MAX
#define PATH_MAX 1024 /* not in these C libraries */
#endif
#endif

#define HAVE_INTTYPES_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDIO_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TYPES_H 1
#if !defined(_WIN32)
#define HAVE_STRINGS_H 1
#define HAVE_UNISTD_H 1
#endif
#define STDC_HEADERS 1

#define PACKAGE "dosbox-x"
#define PACKAGE_BUGREPORT "https://github.com/joncampbell123/dosbox-x/issues"
#define PACKAGE_NAME "dosbox-x"
#define PACKAGE_STRING "dosbox-x 2026.12.01"
#define PACKAGE_TARNAME "dosbox-x"
#define PACKAGE_URL "https://dosbox-x.com"
#define PACKAGE_VERSION "2026.12.01"
#define VERSION "2026.12.01"

#if defined(MSB_FIRST)
#define WORDS_BIGENDIAN 1
#endif

#if C_ATTRIBUTE_ALWAYS_INLINE
#define INLINE inline __attribute__((always_inline))
#else
#define INLINE inline
#endif

#define DB_FASTCALL

#if C_HAS_ATTRIBUTE
#define GCC_ATTRIBUTE(x) __attribute__ ((x))
#else
#define GCC_ATTRIBUTE(x)
#endif

#if C_HAS_BUILTIN_EXPECT
#define GCC_UNLIKELY(x) __builtin_expect((x),0)
#define GCC_LIKELY(x) __builtin_expect((x),1)
#else
#define GCC_UNLIKELY(x) (x)
#define GCC_LIKELY(x) (x)
#endif

#if !defined(FLUIDINC)
#include <stdint.h>

typedef uintptr_t Bitu;
typedef intptr_t Bits;
#endif

#define HAS_CDIRECTLPT 0

/* libpng and zlib from vs/ (libretro/Makefile.common), for the BIOS logo and screenshots */
#define C_LIBPNG 1
/* MT-32 emulation (munt, src/libs/mt32) */
#define C_MT32 1

#endif /* DOSBOX_X_LIBRETRO_CONFIG_H */
