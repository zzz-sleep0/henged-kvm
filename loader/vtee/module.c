// SPDX-License-Identifier: GPL-2.0-only
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "service.h"
#include "kvm.h"

static bool kvm_probe;
module_param(kvm_probe, bool, 0444);
MODULE_PARM_DESC(kvm_probe, "Register /dev/kvm for discovery and fd tests only");

static DEFINE_MUTEX(pool_lock);
static struct vt_instances *pool;

static int service_open(struct inode *inode, struct file *file)
{
    struct vt_handle *h = kzalloc(vt_service_session_size(), GFP_KERNEL);
    int ret;

    if (!h)
        return -ENOMEM;
    mutex_lock(&pool_lock);
    ret = vt_service_open(pool, h);
    mutex_unlock(&pool_lock);
    if (ret) {
        kfree(h);
        return ret;
    }
    file->private_data = h;
    return 0;
}

static int service_release(struct inode *inode, struct file *file)
{
    struct vt_handle *h = file->private_data;

    mutex_lock(&pool_lock);
    vt_service_close(pool, h);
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
    ret = vt_service_dispatch(pool, file->private_data, &m);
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

static int __init service_init(void)
{
    int ret;

    pool = kzalloc(vt_service_pool_size(), GFP_KERNEL);
    if (!pool)
        return -ENOMEM;
    ret = misc_register(&service_device);
    if (!ret && kvm_probe) {
        ret = vt_kvm_register(pool, &pool_lock);
        if (ret)
            misc_deregister(&service_device);
    }
    if (ret)
        kfree(pool);
    return ret;
}

static void __exit service_exit(void)
{
    if (kvm_probe)
        vt_kvm_unregister();
    misc_deregister(&service_device);
    kfree(pool);
}

module_init(service_init);
module_exit(service_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("henged vTEE explicit-event test service");
