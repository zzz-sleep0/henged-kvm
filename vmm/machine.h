/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_MACHINE_H
#define HOSTED_MACHINE_H
int console_attach(void);
int machine_run(int transport, int disk, unsigned long long sequence);
#endif
