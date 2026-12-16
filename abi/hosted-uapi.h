/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef HOSTED_UAPI_H
#define HOSTED_UAPI_H

/* Userspace management only. Guest hostcalls use hosted-abi.h. */
#define HOSTED_UAPI_VERSION "1"
#define HOSTED_CONTROL_PREFIX "v" HOSTED_UAPI_VERSION " "
#define HOSTED_SYSFS_PATH "/sys/devices/hosted_guest"

#endif
