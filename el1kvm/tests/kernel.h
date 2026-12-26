/* SPDX-License-Identifier: GPL-2.0 */
/* Userspace substitutes only for the Linux services used by main.c. */
#ifndef SH_TEST_KERNEL_H
#define SH_TEST_KERNEL_H
#include "uaccess.h"
#include <assert.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/types.h>

#define FMODE_PREAD 1
#define FMODE_LSEEK 2
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((long)(p))
#define task_tgid_nr(t) 42

#define container_of(p, type, field) ((type *)((char *)(p) - offsetof(type, field)))
#define THIS_MODULE NULL
#define noop_llseek NULL
#define KVM_MINOR 232
#define module_misc_device(dev)
#define MODULE_DESCRIPTION(str)
#define MODULE_LICENSE(str)
#define BUILD_BUG_ON(x) _Static_assert(!(x), #x)
#define CAP_SYS_ADMIN 21
#define GFP_KERNEL_ACCOUNT 0
#define VM_SHARED 1
#define VM_EXEC 2
#define VM_MAYEXEC 4
#define VM_DONTDUMP 8
#define VM_DONTEXPAND 16

struct mm_struct { unsigned int refs; };
struct mutex { bool locked; };
typedef struct { unsigned int wakes; } wait_queue_head_t;
typedef long atomic_long_t;
#define atomic_long_set(p, v) __atomic_store_n((p), (v), __ATOMIC_RELAXED)
#define atomic_long_read_acquire(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define atomic_long_inc_return_release(p) __atomic_add_fetch((p), 1, __ATOMIC_RELEASE)
static void init_waitqueue_head(wait_queue_head_t *q) { q->wakes = 0; }
static void wake_up_interruptible(wait_queue_head_t *q) { q->wakes++; }
static void test_wait(unsigned int ns);
typedef int64_t ktime_t;
#define TASK_INTERRUPTIBLE 1
#define HRTIMER_MODE_ABS 0
#define DEFINE_WAIT(name) bool name = false
static int prepare_to_wait_event(wait_queue_head_t *q, bool *wait, int state)
{
	assert(q && state == TASK_INTERRUPTIBLE);
	*wait = true;
	return 0;
}
static void finish_wait(wait_queue_head_t *q, bool *wait) { assert(q && *wait); *wait = false; }
static int schedule_hrtimeout(ktime_t *deadline, int mode)
{
	ktime_t now = sh_test_time_ns();

	assert(mode == HRTIMER_MODE_ABS);
	if (*deadline > now)
		test_wait(*deadline - now);
	return sh_test_time_ns() >= (__u64)*deadline ? 0 : -EINTR;
}
struct vm_area_struct {
	unsigned long vm_pgoff, vm_start, vm_end, vm_flags;
	void *mapped;
};
struct inode;
struct file {
	const struct file_operations *ops;
	void *private_data;
	unsigned int refs, f_mode;
	loff_t pos;
};
struct file_operations {
	void *owner;
	loff_t (*llseek)(struct file *, loff_t, int);
	ssize_t (*read)(struct file *, char *, size_t, loff_t *);
	long (*unlocked_ioctl)(struct file *, unsigned int, unsigned long);
	int (*release)(struct inode *, struct file *);
	int (*mmap)(struct file *, struct vm_area_struct *);
};
struct miscdevice {
	unsigned int minor, mode;
	const char *name;
	const struct file_operations *fops;
};

static struct mm_struct owner, other;
static struct { struct mm_struct *mm; } task = { &owner }, *current = &task;
static struct file *fds[12];
static bool admin = true;
static enum { OK, NO_MEMORY, NO_PAGE, NO_FD, NO_FILE, INTERRUPTED } fail;

static bool capable(int cap) { return cap == CAP_SYS_ADMIN && admin; }
static void mmgrab(struct mm_struct *mm) { mm->refs++; }
static void mmdrop(struct mm_struct *mm) { assert(mm->refs); mm->refs--; }
static void mutex_init(struct mutex *m) { m->locked = false; }
static int mutex_lock_killable(struct mutex *m)
{
	if (fail == INTERRUPTED)
		return -EINTR;
	assert(!m->locked);
	m->locked = true;
	return 0;
}
static void mutex_lock(struct mutex *m) { assert(!m->locked); m->locked = true; }
static void mutex_unlock(struct mutex *m) { assert(m->locked); m->locked = false; }
static void *kzalloc(size_t len, int flags)
{
	assert(flags == GFP_KERNEL_ACCOUNT);
	return fail == NO_MEMORY ? NULL : calloc(1, len);
}
static void *vmalloc_user(size_t len) { return fail == NO_PAGE ? NULL : calloc(1, len); }
#define vfree free
#define kfree free
static void vm_flags_set(struct vm_area_struct *v, unsigned long flags) { v->vm_flags |= flags; }
static void vm_flags_clear(struct vm_area_struct *v, unsigned long flags) { v->vm_flags &= ~flags; }
static int remap_vmalloc_range(struct vm_area_struct *v, void *ptr, unsigned long off)
{
	assert(!off && ptr);
	v->mapped = ptr;
	return 0;
}
static struct file *get_file(struct file *f) { f->refs++; return f; }
static void fput(struct file *f)
{
	assert(f->refs);
	if (--f->refs == 0) {
		f->ops->release(NULL, f);
		free(f);
	}
}
static int reserved_fd;
static int get_unused_fd_flags(int flags)
{
	assert(!reserved_fd && flags == O_CLOEXEC);
	for (size_t i = 1; fail != NO_FD && i < ARRAY_SIZE(fds); i++) {
		if (!fds[i]) {
			reserved_fd = i;
			return i;
		}
	}
	return -EMFILE;
}
static void put_unused_fd(int fd) { assert(fd == reserved_fd); reserved_fd = 0; }
static void fd_install(int fd, struct file *f)
{
	assert(fd == reserved_fd && !fds[fd] && f->f_mode == (FMODE_PREAD | FMODE_LSEEK));
	fds[fd] = f;
	reserved_fd = 0;
}
static struct file *anon_inode_getfile(const char *name, const struct file_operations *ops,
				       void *data, int flags)
{
	struct file *f;

	assert(name && ops && data && flags == O_RDONLY);
	if (fail == NO_FILE)
		return (struct file *)(long)-ENFILE;
	f = calloc(1, sizeof(*f));
	assert(f);
	f->ops = ops;
	f->private_data = data;
	f->refs = 1;
	return f;
}
static ssize_t simple_read_from_buffer(char *dst, size_t len, loff_t *pos, const void *src, size_t n)
{
	if (*pos < 0)
		return -EINVAL;
	if ((size_t)*pos >= n || !len)
		return 0;
	if (len > n - *pos)
		len = n - *pos;
	if (copy_to_user(dst, (const char *)src + *pos, len))
		return -EFAULT;
	*pos += len;
	return len;
}
static loff_t fixed_size_llseek(struct file *f, loff_t off, int whence, loff_t n)
{
	if (whence == SEEK_CUR)
		off += f->pos;
	else if (whence == SEEK_END)
		off += n;
	else if (whence != SEEK_SET)
		return -EINVAL;
	if (off < 0 || off > n)
		return -EINVAL;
	f->pos = off;
	return off;
}
static int anon_inode_getfd(const char *name, const struct file_operations *ops,
			    void *data, int flags)
{
	assert(name && ops && data && flags == (O_RDWR | O_CLOEXEC));
	if (fail != NO_FD) {
		for (unsigned int i = 1; i < ARRAY_SIZE(fds); i++) {
			if (fds[i])
				continue;
			fds[i] = malloc(sizeof(*fds[i]));
			assert(fds[i]);
			*fds[i] = (struct file){ .ops = ops, .private_data = data, .refs = 1 };
			return i;
		}
	}
	return -EMFILE;
}
#endif
