/* SPDX-License-Identifier: GPL-2.0 */
/* Only for the offline harness. Provide the same user-copy boundary as Linux. */
#ifndef SH_TEST_UACCESS_H
#define SH_TEST_UACCESS_H
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <linux/types.h>
__u64 sh_test_time_ns(void);
#ifndef PAGE_SIZE
#define PAGE_SIZE 4096UL
#endif
#define __user
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define WRITE_ONCE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELAXED)
#define READ_ONCE(x) __atomic_load_n(&(x), __ATOMIC_RELAXED)
static inline int access_ok(const void *ptr, size_t size)
{
	return (uintptr_t)ptr <= (1ULL << 48) && size <= (1ULL << 48) - (uintptr_t)ptr;
}
size_t copy_from_user(void *dst, const void *src, size_t len);
size_t copy_to_user(void *dst, const void *src, size_t len);
#endif
