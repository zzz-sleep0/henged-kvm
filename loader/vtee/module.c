// SPDX-License-Identifier: GPL-2.0-only
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "service.h"

static DEFINE_MUTEX(pool_lock);
static struct vt_instances pool;

static int service_open(struct inode *inode, struct file *file)
{
    struct vt_handle *h = kzalloc(sizeof(*h), GFP_KERNEL);
    bool opened;

    if (!h)
        return -ENOMEM;
    mutex_lock(&pool_lock);
    opened = vt_open_group(&pool, VT_MAX_CPUS, 1000000000, 0, VT_SUPPORTED, h);
    mutex_unlock(&pool_lock);
    if (!opened) {
        kfree(h);
        return -ENOSPC;
    }
    file->private_data = h;
    return 0;
}

static int service_release(struct inode *inode, struct file *file)
{
    struct vt_handle *h = file->private_data;

    mutex_lock(&pool_lock);
    vt_close(&pool, *h);
    mutex_unlock(&pool_lock);
    kfree(h);
    return 0;
}

static long service_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
    struct hvtest_msg m;
    void __user *user = (void __user *)arg;
    int ret;

    if (cmd != HV_IOCTL)
        return -ENOTTY;
    if (copy_from_user(&m, user, sizeof(m)))
        return -EFAULT;
    mutex_lock(&pool_lock);
    ret = vt_service_dispatch(&pool, *(struct vt_handle *)file->private_data, &m);
    mutex_unlock(&pool_lock);
    if (ret)
        return ret;
    return copy_to_user(user, &m, sizeof(m)) ? -EFAULT : 0;
}

static const struct file_operations service_ops = {
    .owner = THIS_MODULE,
    .open = service_open,
    .release = service_release,
    .unlocked_ioctl = service_ioctl,
};
static struct miscdevice service_device = {
    .minor = MISC_DYNAMIC_MINOR,
    .name = "henged-vtee",
    .fops = &service_ops,
    .mode = 0600,
};
module_misc_device(service_device);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("henged vTEE explicit-event test service");
