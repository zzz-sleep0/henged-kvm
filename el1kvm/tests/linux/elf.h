/* SPDX-License-Identifier: GPL-2.0 */
#include_next <elf.h>
#undef ELF64_ST_BIND
#undef ELF64_ST_TYPE
#undef ELF64_ST_VISIBILITY
#define ELF64_ST_BIND(x) ((x) >> 4)
#define ELF64_ST_TYPE(x) ((x) & 0xf)
#define ELF64_ST_VISIBILITY(x) ((x) & 3)
#undef ELF32_ST_TYPE
#define ELF32_ST_TYPE(x) ((x) & 0xf)
