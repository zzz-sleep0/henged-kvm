// SPDX-License-Identifier: GPL-2.0-only
#ifndef HOSTED_MODEL_H
#define HOSTED_MODEL_H
#include <linux/types.h>
int hosted_model_init(void);
void hosted_model_reset(void);
void hosted_model_exit(void);
long hosted_model_call(u64 op, u64 id, u64 off);
#endif
