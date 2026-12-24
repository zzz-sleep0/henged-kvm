// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include "ram.h"

static void check_backing(void)
{
    const size_t page = 4096;
    const uint64_t base = 0x40000000;
    void *storage = NULL;
    assert(posix_memalign(&storage, page, 2 * page) == 0);
    unsigned char *buf = storage;
    struct vt_ram *a = calloc(1, vt_ram_size());
    struct vt_ram *b = calloc(1, vt_ram_size());
    uint64_t addr;
    assert(buf && a && b);
    buf[17] = 'A';
    buf[page + 17] = 'B';
    assert(!vt_ram_set(a, 0, base, page, (uintptr_t)buf, page));
    assert(!vt_ram_set(b, 0, base, page, (uintptr_t)(buf + page), page));
    assert(!vt_ram_lookup(a, base + 17, 1, &addr));
    assert(*(unsigned char *)(uintptr_t)addr == 'A');
    *(unsigned char *)(uintptr_t)addr = 'X';
    assert(!vt_ram_lookup(b, base + 17, 1, &addr));
    assert(*(unsigned char *)(uintptr_t)addr == 'B' && buf[17] == 'X');
    assert(!vt_ram_set(a, 0, 0, 0, 0, page));
    assert(vt_ram_lookup(a, base + 17, 1, &addr) == -ENOENT);
    assert(!vt_ram_lookup(b, base + 17, 1, &addr));
    assert(*(unsigned char *)(uintptr_t)addr == 'B');
    free(a);
    free(b);
    free(buf);
    puts("PASS userspace backing: same GPA, distinct pages, write and unmap isolation");
}

int main(void)
{
    const uint64_t p = 4096, base = 0x40000000;
    struct vt_ram *ram = calloc(1, vt_ram_size());
    uint64_t addr = 0;
    unsigned int i;
    assert(ram);
    check_backing();
    assert(vt_ram_set(ram, 0, base, p, p, p) == 0);
    assert(vt_ram_set(ram, 1, base + p, p, 2*p, p) == 0);
    assert(vt_ram_lookup(ram, base + p - 1, 1, &addr) == 0 && addr == 2*p - 1);
    assert(vt_ram_lookup(ram, base + p - 1, 2, &addr) == -ENOENT);
    assert(vt_ram_set(ram, 0, base + p, p, p, p) == -EEXIST);
    assert(vt_ram_lookup(ram, base, p, &addr) == 0 && addr == p);
    assert(vt_ram_set(ram, 0, base + 2*p, p, p, p) == 0);
    assert(vt_ram_lookup(ram, base, 1, &addr) == -ENOENT);
    assert(vt_ram_set(ram, 0, 0, 0, 0, p) == 0);
    assert(vt_ram_lookup(ram, base + 2*p, 1, &addr) == -ENOENT);
    assert(vt_ram_set(ram, 1, 0, 0, 0, p) == 0);
    for (i = 0; i < vt_ram_capacity(); i++)
        assert(vt_ram_set(ram, i, base + i*p, p, (i+1)*p, p) == 0);
    for (i = 0; i < vt_ram_capacity(); i++)
        assert(!vt_ram_lookup(ram, base + i*p, p, &addr) && addr == (i+1)*p);
    free(ram);
    puts("PASS RAM table: adjacency, move rollback, deletion, lookup and full capacity");
}
