#ifndef LAME_CONFIG_H
#define LAME_CONFIG_H

/*
 * Portable Android (Bionic) and POSIX build configuration for official LAME 3.100.
 * - Encoder-only: mpglib MP3 decoder and frame analyzer hooks are disabled.
 * - Multi-instance safe: USE_FAST_LOG is disabled (avoids non-thread-safe lazy log_table)
 *   and TAKEHIRO_IEEE754_HACK is disabled (avoids strict-aliasing UB across toolchains).
 */

#include <stdint.h>

#define PACKAGE "lame"
#define PACKAGE_NAME "lame"
#define PACKAGE_TARNAME "lame"
#define PACKAGE_VERSION "3.100"
#define PACKAGE_STRING "lame 3.100"
#define PACKAGE_BUGREPORT "lame-dev@lists.sf.net"
#define VERSION "3.100"

#define LAME_LIBRARY_BUILD 1
#define NOANALYSIS 1
#define STDC_HEADERS 1

#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_GETTIMEOFDAY 1
#define HAVE_INTTYPES_H 1
#define HAVE_LIMITS_H 1
#define HAVE_MEMORY_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRINGS_H 1
#define HAVE_STRING_H 1
#define HAVE_STRCHR 1
#define HAVE_MEMCPY 1
#define HAVE_STRTOL 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_UNISTD_H 1
#define TIME_WITH_SYS_TIME 1

#define HAVE_INT8_T 1
#define HAVE_UINT8_T 1
#define HAVE_INT16_T 1
#define HAVE_UINT16_T 1
#define HAVE_INT32_T 1
#define HAVE_UINT32_T 1
#define HAVE_INT64_T 1
#define HAVE_UINT64_T 1

#define HAVE_IEEE754_FLOAT32_T 1
typedef float ieee754_float32_t;

#define HAVE_IEEE754_FLOAT64_T 1
typedef double ieee754_float64_t;

#define SIZEOF_SHORT __SIZEOF_SHORT__
#define SIZEOF_UNSIGNED_SHORT __SIZEOF_SHORT__
#define SIZEOF_INT __SIZEOF_INT__
#define SIZEOF_UNSIGNED_INT __SIZEOF_INT__
#define SIZEOF_LONG __SIZEOF_LONG__
#define SIZEOF_UNSIGNED_LONG __SIZEOF_LONG__
#define SIZEOF_LONG_LONG __SIZEOF_LONG_LONG__
#define SIZEOF_UNSIGNED_LONG_LONG __SIZEOF_LONG_LONG__
#define SIZEOF_FLOAT __SIZEOF_FLOAT__
#define SIZEOF_DOUBLE __SIZEOF_DOUBLE__
#define SIZEOF_LONG_DOUBLE __SIZEOF_LONG_DOUBLE__

#endif /* LAME_CONFIG_H */
