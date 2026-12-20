// SPDX-License-Identifier: GPL-2.0-only
/* One exclusive VMM fd. The CPU0 worker retains its switch frame during I/O.
 * Lock order: control -> io. Never hold either over userspace or a wait.
 */
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/kfifo.h>
#include <linux/mm.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/poll.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "hosted-gpu.h"
#include "gpu-ring.h"
#include "io.h"
#include "virtio.h"

enum io_phase { IO_IDLE, IO_READY, IO_SENT, IO_DONE };

struct hosted_io {
	struct mutex lock;
	wait_queue_head_t poll;
	struct hosted_vm *vm;
	struct hosted_bus bus;
	struct hosted_gpu_info gpu;
	bool gpu_valid, gpu_enabled, gpu_buffers, gpu_exit, gpu_mapped, gpu_broken;
	struct hosted_gpu_ring_state rings[HGPU_MAX_SESSIONS];
	struct hosted_gpu_ring_state *attaching;
	struct hgpu_packet gpu_msg;
	u64 gpu_pages;
	struct hvi_exit access;
	u64 slot;
	long result;
	bool opened, started, live;
	atomic_t rx_kick;
	enum io_phase phase;
	u64 serial, next_serial, dropped;
	DECLARE_KFIFO(tx, u8, 65536);
	DECLARE_KFIFO(rx, u8, 4096);
};

static struct hosted_io backend;
static DEFINE_MUTEX(exit_lock);
static_assert(sizeof(struct hgpu_packet) <= HIO_CONSOLE_MAX);
static_assert(sizeof(struct hgpu_pages) == PAGE_SIZE);
static_assert(sizeof(struct hosted_io_header) == 24);
static_assert(sizeof(struct hvi_exit) <= HIO_CONSOLE_MAX);
static_assert(sizeof(struct hvi_reply) <= HIO_CONSOLE_MAX);

static int io_open(struct inode *inode, struct file *file)
{
	struct hosted_io *io = &backend;
	int rc = 0;

	/* Management opens never attach to the vCPU or reset its queues. */
	if ((file->f_flags & O_ACCMODE) != O_RDWR) {
		file->private_data = NULL;
		return 0;
	}
	mutex_lock(&io->lock);
	if (io->opened || io->live) {
		rc = -EBUSY;
	} else {
		memset(&io->bus, 0, sizeof(io->bus));
		io->gpu_valid = false;
		io->gpu_enabled = false;
		io->gpu_buffers = false;
		io->gpu_broken = false;
		io->opened = true;
		io->started = false;
		kfifo_reset(&io->tx);
		kfifo_reset(&io->rx);
		atomic_set(&io->rx_kick, 0);
		file->private_data = io;
	}
	mutex_unlock(&io->lock);
	return rc;
}

static int io_release(struct inode *inode, struct file *file)
{
	struct hosted_io *io = file->private_data;

	if (!io)
		return 0;
	hosted_io_detach(io);
	mutex_lock(&io->lock);
	WRITE_ONCE(io->opened, false);
	wake_up(&io->vm->vcpus[0].wait);
	if (!io->live)
		hvi_release(&io->bus);
	mutex_unlock(&io->lock);
	return 0;
}

/* Published before RUN and immutable while vCPUs are live. */
long hosted_io_gpu_info(struct hosted_io *io, u64 index)
{
	if (!io || !io->gpu_valid)
		return -ENODEV;
	switch (index) {
	case 0: return io->gpu.device_id;
	case 1: return io->gpu.chip_id;
	case 2: return io->gpu.mmu_enabled;
	case 3: return io->gpu.gpu_id;
	case 4: return io->gpu.gmem_bytes;
	default: return -EINVAL;
	}
}

bool hosted_io_started(struct hosted_io *io)
{
	return io->started;
}

void hosted_io_begin(struct hosted_io *io)
{
	mutex_lock(&io->lock);
	io->dropped = 0;
	io->started = true;
	io->live = true;
	hvi_reset(&io->bus);
	mutex_unlock(&io->lock);
}

/* The caller holds exit_lock and io->lock. No userspace memory is touched
 * under io->lock. Do not abandon GPU imports on a concurrent stop: we must
 * wait for the VMM to finish pinning or the entire VM must be stopped. */
static long exchange_exit(struct hosted_io *io, bool gpu)
{
	struct hosted_vcpu *vcpu = &io->vm->vcpus[0];
	long rc;

	if (gpu && io->gpu_broken)
		return -ESHUTDOWN;
	if (io->next_serial >= S64_MAX / PAGE_SIZE)
		return -ESHUTDOWN;
	io->gpu_exit = gpu;
	io->serial = ++io->next_serial;
	WRITE_ONCE(io->phase, IO_READY);
	mutex_unlock(&io->lock);
	wake_up(&io->poll);
	wait_event_timeout(vcpu->wait, READ_ONCE(io->phase) == IO_DONE ||
			   (!gpu && READ_ONCE(vcpu->request) != HOSTED_FORCE_NONE) ||
			   !READ_ONCE(io->opened), 5 * HZ);
	mutex_lock(&io->lock);
	if (io->phase == IO_DONE)
		rc = io->result;
	else if (gpu)
		rc = -ESHUTDOWN;
	else
		rc = HOSTED_EBUSY;
	/* A userspace WAIT timeout is a normal guest errno. A lost reply or
	 * an unretired submission must never allow an in-place RAM reset. */
	if (gpu && rc == -ESHUTDOWN)
		io->gpu_broken = true;
	WRITE_ONCE(io->phase, IO_IDLE);
	io->gpu_exit = false;
	return rc;
}

static struct page *gpu_page(const struct hosted_map *map, u64 gpa)
{
	u64 phys;

	if (!IS_ALIGNED(gpa, PAGE_SIZE) || hosted_gpa_to_hpa(map, gpa, &phys))
		return NULL;
	return phys_to_page(phys);
}

/* Only a single mapping of the exact page list during ALLOC or RING_ATTACH.
 * vm_insert_page takes references. No PFN, GPA or general RAM mapping is
 * selected by the userspace offset: it is just this transaction's serial. */
static int io_mmap(struct file *file, struct vm_area_struct *vma)
{
	struct hosted_io *io = file->private_data;
	struct hosted_gpu_ring_state *attaching = NULL;
	const struct hosted_map *map;
	unsigned long addr = vma->vm_start;
	unsigned long bytes = vma->vm_end - addr;
	bool *mapped;
	u64 list;
	int rc = -EINVAL;

	if (!io || !(vma->vm_flags & VM_SHARED) || !(vma->vm_flags & VM_READ) ||
	    !(vma->vm_flags & VM_WRITE) || (vma->vm_flags & VM_EXEC))
		return -EACCES;
	mutex_lock(&io->lock);
	if (!io->live || !vma->vm_pgoff || io->gpu_broken)
		goto done;
	if (io->gpu_exit && io->phase == IO_SENT && vma->vm_pgoff == io->serial) {
		attaching = io->attaching;
		if ((io->gpu_msg.op != HGPU_ALLOC && !attaching) ||
		    io->gpu_mapped || bytes != io->gpu_msg.size)
			goto done;
		list = io->gpu_pages;
		mapped = &io->gpu_mapped;
	} else {
		struct hosted_gpu_mapping *m;

		m = hosted_gpu_ring_mapping(io->rings, vma->vm_pgoff, bytes, task_tgid_nr(current));
		if (!m)
			goto done;
		list = m->pages;
		mapped = &m->mapped;
	}
	map = &io->vm->files.ram;
	vm_flags_set(vma, VM_DONTDUMP | VM_DONTCOPY | VM_DONTEXPAND);
	vm_flags_clear(vma, VM_MAYEXEC);
	while (addr < vma->vm_end) {
		struct page *page = gpu_page(map, list);
		const struct hgpu_pages *vec;
		unsigned int i;

		if (!page)
			goto done;
		vec = page_address(page);
		for (i = 0; i < HGPU_PAGE_ENTRIES && addr < vma->vm_end; i++) {
			int err;

			page = gpu_page(map, READ_ONCE(vec->gpa[i]));
			if (!page)
				goto done;
			/* Use the very page inserted into the worker, never a
			 * second address supplied alongside the page list.
			 */
			if (attaching && addr == vma->vm_start &&
			    hosted_gpu_ring_init(attaching, page_address(page),
						 io->gpu_msg.value))
				goto done;
			err = vm_insert_page(vma, addr, page);
			if (err) {
				rc = err;
				goto done;
			}
			addr += PAGE_SIZE;
		}
		list = READ_ONCE(vec->next);
	}
	if (list)
		goto done;
	*mapped = true;
	rc = 0;
done:
	mutex_unlock(&io->lock);
	return rc;
}

/* A zero session selects a free slot. A kick or notification additionally
 * needs the complete boot generation, so stale traffic cannot wake a peer.
 */
static struct hosted_gpu_ring_state *gpu_slot(struct hosted_io *io, u32 session)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(io->rings); i++) {
		if ((u32)io->rings[i].generation == session)
			return &io->rings[i];
	}
	return NULL;
}

static void gpu_reset_rings(struct hosted_io *io)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(io->rings); i++)
		hosted_gpu_ring_reset(&io->rings[i]);
}

static long gpu_kick(struct hosted_io *io, u64 op, u64 generation, u64 arg)
{
	struct hosted_gpu_ring_state *state;
	long rc = -ESTALE;

	mutex_lock(&io->lock);
	state = gpu_slot(io, (u32)generation);
	if (io->gpu_broken)
		rc = -ESHUTDOWN;
	else if (io->gpu_exit && io->gpu_msg.op == HGPU_CLOSE &&
		 io->gpu_msg.session == (u32)generation)
		rc = -ESTALE;
	else if (io->live && generation && state && state->generation == generation) {
		if (op == HGPU_RING_ALLOC) {
			if (io->next_serial >= S64_MAX / PAGE_SIZE)
				rc = -ESHUTDOWN;
			else
				rc = hosted_gpu_ring_alloc(state, &io->lock, arg,
							   ++io->next_serial);
		} else if (arg <= U32_MAX) {
			rc = hosted_gpu_ring_kick(state, &io->lock, arg);
		}
	}
	if (rc == -ESHUTDOWN)
		io->gpu_broken = true;
	mutex_unlock(&io->lock);
	return rc;
}

long hosted_io_gpu(struct hosted_io *io, u64 op, u64 gpa, u64 pages)
{
	struct hosted_gpu_ring_state *state = NULL;
	struct page *page;
	long rc = -EINVAL;

	if (!io || !io->gpu_enabled)
		return -ENODEV;
	if (op == HGPU_PROBE)
		return !gpa && !pages ? HGPU_VERSION : -EINVAL;
	if (op == HGPU_RESET || op > HGPU_RING_ALLOC || irqs_disabled() || in_atomic())
		return -EINVAL;
	if (op == HGPU_RING_KICK || op == HGPU_RING_ALLOC)
		return gpu_kick(io, op, gpa, pages);
	if (op >= HGPU_BUFFER_QUERY && op <= HGPU_DISPLAY_STATUS && !io->gpu_buffers)
		return -ENODEV;
	mutex_lock(&exit_lock);
	mutex_lock(&io->lock);
	page = gpu_page(&io->vm->files.ram, gpa);
	if (!page || !io->live)
		goto out;
	memcpy(&io->gpu_msg, page_address(page), sizeof(io->gpu_msg));
	if (io->gpu_msg.op != op || io->gpu_msg.reserved || io->gpu_msg.status)
		goto out;
	if (op == HGPU_ALLOC || op == HGPU_RING_ATTACH) {
		if (!pages || !io->gpu_msg.size || io->gpu_msg.size > HGPU_MAX_BO ||
		    !IS_ALIGNED(io->gpu_msg.size, PAGE_SIZE))
			goto out;
	} else if (pages) {
		goto out;
	}
	if (op == HGPU_RING_ATTACH) {
		if (!io->gpu_msg.session || (u32)io->gpu_msg.value != io->gpu_msg.session ||
		    io->gpu_msg.size != HGPU_RING_BYTES || gpu_slot(io, io->gpu_msg.session))
			goto out;
		state = gpu_slot(io, 0);
		if (!state)
			goto out;
		io->attaching = state;
	} else if (op == HGPU_CLOSE && io->gpu_msg.session) {
		state = gpu_slot(io, io->gpu_msg.session);
		if (state && state->waiting)
			goto out;
	}
	io->gpu_pages = pages;
	io->gpu_mapped = false;
	io->slot = 0;
	rc = exchange_exit(io, true);
	if (io->attaching) {
		if (rc)
			hosted_gpu_ring_reset(state);
		else
			state->generation = io->gpu_msg.value;
		io->attaching = NULL;
	} else if (state) {
		/* A failed close cannot authorize reuse of the shared pages. */
		if (rc) {
			io->gpu_broken = true;
			rc = -ESHUTDOWN;
		} else {
			hosted_gpu_ring_reset(state);
		}
	}
	/* KMS has already swapped state. It cannot return an ordinary errno
	 * and let userspace reuse a frame which Android may still own. */
	if (rc && (op == HGPU_DISPLAY_FLIP || op == HGPU_DISPLAY_STATUS)) {
		io->gpu_broken = true;
		rc = -ESHUTDOWN;
	}
	if (!rc)
		memcpy(page_address(page), &io->gpu_msg, sizeof(io->gpu_msg));
	io->gpu_pages = 0;
out:
	mutex_unlock(&io->lock);
	mutex_unlock(&exit_lock);
	return rc;
}

int hosted_io_reset(struct hosted_io *io)
{
	long rc = 0;

	mutex_lock(&exit_lock);
	mutex_lock(&io->lock);
	if (io->gpu_enabled) {
		io->gpu_msg = (struct hgpu_packet){ .op = HGPU_RESET };
		io->slot = 0;
		rc = exchange_exit(io, true);
		gpu_reset_rings(io);
	}
	kfifo_reset(&io->rx);
	atomic_set(&io->rx_kick, 0);
	kfifo_reset(&io->tx);
	hvi_reset(&io->bus);
	wake_up(&io->poll);
	mutex_unlock(&io->lock);
	mutex_unlock(&exit_lock);
	return rc;
}

void hosted_io_end(struct hosted_io *io)
{
	mutex_lock(&io->lock);
	io->live = false;
	gpu_reset_rings(io);
	if (!io->opened)
		hvi_release(&io->bus);
	if (io->dropped)
		pr_warn("hosted: VMM console dropped %llu bytes\n", io->dropped);
	mutex_unlock(&io->lock);
	wake_up(&io->poll);
}

void hosted_io_tx(struct hosted_io *io, const char *buf, unsigned int len)
{
	mutex_lock(&io->lock);
	io->dropped += len - kfifo_in(&io->tx, buf, len);
	mutex_unlock(&io->lock);
	wake_up(&io->poll);
}

/* This edge only schedules khvcd. It never consumes input or owns EOI. */
bool hosted_io_rx_pending(struct hosted_io *io)
{
	return io && atomic_read(&io->rx_kick);
}

bool hosted_io_claim_rx(struct hosted_io *io)
{
	return atomic_xchg(&io->rx_kick, 0);
}

long hosted_io_rx(struct hosted_io *io)
{
	u8 c;
	long result;

	mutex_lock(&io->lock);
	result = kfifo_get(&io->rx, &c) ? c + 1 : 0;
	mutex_unlock(&io->lock);
	return result;
}

static __poll_t io_poll(struct file *file, poll_table *wait)
{
	struct hosted_io *io = file->private_data;
	__poll_t mask = 0;

	if (!io)
		return EPOLLERR;
	poll_wait(file, &io->poll, wait);
	mutex_lock(&io->lock);
	if (io->phase == IO_READY || !kfifo_is_empty(&io->tx))
		mask |= EPOLLIN;
	if (io->started && !io->live)
		mask |= EPOLLHUP;
	mutex_unlock(&io->lock);
	return mask;
}

static ssize_t io_read(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	struct hosted_io *io = file->private_data;
	struct {
		struct hosted_io_header h;
		u8 data[HIO_CONSOLE_MAX];
	} msg = { .h.version = HIO_VERSION };
	ssize_t rc;

	if (!io)
		return -EBADF;
	if (count < sizeof(msg.h) + HIO_CONSOLE_MAX)
		return -EMSGSIZE;
	mutex_lock(&io->lock);
	if (io->phase == IO_READY) {
		if (io->gpu_exit) {
			msg.h.type = HIO_GPU_EXIT;
			msg.h.len = sizeof(io->gpu_msg);
			memcpy(msg.data, &io->gpu_msg, msg.h.len);
		} else {
			msg.h.type = HIO_VIO_EXIT;
			msg.h.len = sizeof(io->access);
			memcpy(msg.data, &io->access, msg.h.len);
		}
		msg.h.id = io->serial;
		msg.h.slot = io->slot;
		WRITE_ONCE(io->phase, IO_SENT);
	} else if (!kfifo_is_empty(&io->tx)) {
		msg.h.type = HIO_TX;
		msg.h.len = kfifo_out(&io->tx, msg.data, HIO_CONSOLE_MAX);
	} else {
		rc = io->live ? -EAGAIN : 0;
		mutex_unlock(&io->lock);
		return rc;
	}
	mutex_unlock(&io->lock);
	rc = sizeof(msg.h) + msg.h.len;
	if (!copy_to_user(buf, &msg, rc))
		return rc;
	mutex_lock(&io->lock);
	if ((msg.h.type == HIO_VIO_EXIT || msg.h.type == HIO_GPU_EXIT) &&
	    msg.h.id == io->serial && io->phase == IO_SENT)
		WRITE_ONCE(io->phase, IO_READY);
	else if (msg.h.type == HIO_TX)
		io->dropped += msg.h.len;
	mutex_unlock(&io->lock);
	wake_up(&io->poll);
	return -EFAULT;
}

static ssize_t io_write(struct file *file, const char __user *buf, size_t count,
			loff_t *pos)
{
	struct hosted_io *io = file->private_data;
	struct hosted_io_header h;
	void *payload = NULL;
	ssize_t rc = count;

	if (!io)
		return -EBADF;
	if (count < sizeof(h) || count > sizeof(h) + HIO_CONSOLE_MAX)
		return -EMSGSIZE;
	if (copy_from_user(&h, buf, sizeof(h)))
		return -EFAULT;
	if (h.version != HIO_VERSION || h.len != count - sizeof(h))
		return -EINVAL;
	if (h.type == HIO_RUN) {
		if (h.len || h.slot)
			return -EINVAL;
		rc = hosted_io_start(io, h.id);
		return rc ? rc : count;
	}
	if (h.len) {
		payload = memdup_user(buf + sizeof(h), h.len);
		if (IS_ERR(payload))
			return PTR_ERR(payload);
	}
	mutex_lock(&io->lock);
	if (h.type == HIO_GPU_ATTACH) {
		if (io->started || io->gpu_enabled || io->gpu_valid ||
		    (h.slot & ~HIO_GPU_DMABUF) || h.id != HGPU_VERSION || h.len)
			rc = -EINVAL;
		else {
			io->gpu_enabled = true;
			io->gpu_buffers = !!(h.slot & HIO_GPU_DMABUF);
		}
	} else if (h.type == HIO_GPU_INFO) {
		if (io->started || io->gpu_enabled || io->gpu_valid || h.id || h.slot ||
		    h.len != sizeof(io->gpu))
			rc = -EINVAL;
		else {
			memcpy(&io->gpu, payload, sizeof(io->gpu));
			io->gpu_valid = true;
		}
	} else if (h.type == HIO_VIO_ATTACH) {
		if (io->started || h.len)
			rc = -EINVAL;
		else
			rc = hvi_attach(&io->bus, h.slot, h.id) ?: count;
	} else if (!io->live) {
		rc = -EPIPE;
	} else if (h.type == HIO_GPU_RING_BIND) {
		if (!io->attaching || !io->gpu_exit || io->phase != IO_SENT ||
		    !io->gpu_mapped || h.len || h.id != io->serial)
			rc = -ESTALE;
		else
			rc = hosted_gpu_ring_bind(io->attaching, h.slot, task_tgid_nr(current)) ?: count;
	} else if (h.type == HIO_GPU_RING_DONE) {
		struct hosted_gpu_ring_state *state = gpu_slot(io, (u32)h.id);

		if (h.len || h.slot || !h.id || !state || state->generation != h.id)
			rc = -ESTALE;
		else
			wake_up(&state->wait);
	} else if (h.type == HIO_GPU_REPLY) {
		struct hgpu_packet *reply = payload;

		if (io->phase != IO_SENT || !io->gpu_exit || h.slot || h.id != io->serial)
			rc = -ESTALE;
		else if (h.len != sizeof(*reply) || reply->op != io->gpu_msg.op ||
			 reply->status > 0 || reply->status < -MAX_ERRNO ||
			 ((reply->op == HGPU_ALLOC || io->attaching) && !reply->status &&
			  (!io->gpu_mapped || reply->size != io->gpu_msg.size)) ||
			 (io->attaching && !reply->status &&
			  (!io->attaching->kick || reply->value != io->gpu_msg.value ||
			   reply->session != io->gpu_msg.session)))
			rc = -EINVAL;
		else {
			io->gpu_msg = *reply;
			io->result = reply->status;
			WRITE_ONCE(io->phase, IO_DONE);
			wake_up(&io->vm->vcpus[0].wait);
		}
	} else if (h.type == HIO_VIO_REPLY) {
		struct hvi_reply *reply = payload;

		if (io->phase != IO_SENT || io->gpu_exit ||
		    h.slot != io->slot || h.id != io->serial)
			rc = -ESTALE;
		else if (h.len != sizeof(*reply) || reply->reserved ||
			 reply->dma_enabled > 1)
			rc = -EINVAL;
		else {
			if (reply->dma_enabled)
				io->bus.enabled |= BIT(io->slot);
			else
				io->bus.enabled &= ~BIT(io->slot);
			io->result = reply->result;
			WRITE_ONCE(io->phase, IO_DONE);
			wake_up(&io->vm->vcpus[0].wait);
		}
	} else if (h.type == HIO_VIO_IRQ) {
		rc = h.len ? -EINVAL : hvi_interrupt(&io->bus, h.slot, h.id);
		if (!rc) {
			wake_up(&io->vm->vcpus[0].wait);
			rc = count;
		}
	} else if (h.type == HIO_RX) {
		if (!h.len || h.len > HIO_CONSOLE_MAX || h.id || h.slot)
			rc = -EINVAL;
		else if (kfifo_avail(&io->rx) < h.len)
			rc = -EAGAIN;
		else {
			kfifo_in(&io->rx, payload, h.len);
			atomic_set(&io->rx_kick, 1);
			wake_up(&io->vm->vcpus[0].wait);
		}
	} else {
		rc = -EINVAL;
	}
	mutex_unlock(&io->lock);
	kfree(payload);
	return rc;
}

bool hosted_io_vio_pending(struct hosted_io *io)
{
	return io && atomic_read(&io->bus.irq);
}

bool hosted_io_vio_claim(struct hosted_io *io)
{
	return io && atomic_xchg(&io->bus.irq, 0);
}

long hosted_io_virtio(struct hosted_io *io, u64 op, u64 slot, u64 arg)
{
	long rc = HOSTED_EINVAL;

	if (!io || slot >= HVI_SLOTS || !io->bus.kick[slot])
		return op == HOSTED_VIO_ID ? 0 : HOSTED_ENOSYS;
	if (op != HOSTED_VIO_KICK)
		mutex_lock(&exit_lock);
	mutex_lock(&io->lock);
	/* Queue doorbells are posted writes, like KVM ioeventfd. */
	if (op == HOSTED_VIO_KICK) {
		if (arg < HVI_QUEUES) {
			eventfd_signal(io->bus.kick[slot], 1);
			rc = 0;
		}
		goto out;
	}
	if (irqs_disabled() || in_atomic())
		goto out;
	if (op == HOSTED_VIO_SET_STATUS && !arg)
		hvi_revoke(&io->bus, slot);
	/* Equivalent to the pending MMIO access in arm64/kvm/mmio.c.
	 * Retain the worker stack until userspace supplies the return value. */
	io->access = (struct hvi_exit){ io->bus.generation[slot], op, arg };
	io->slot = slot;
	rc = exchange_exit(io, false);
out:
	mutex_unlock(&io->lock);
	if (op != HOSTED_VIO_KICK)
		mutex_unlock(&exit_lock);
	return rc;
}

/* Never fault a userspace buffer under the lock. Reset invalidates every
 * device under this lock before dropping the old guest RAM allocation.
 */
static long io_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct hosted_io *io = file->private_data;
	struct hvi_dma dma;
	void __user *user;
	void *buffer;
	int rc;

	if (cmd != HVI_READ && cmd != HVI_WRITE)
		return hosted_manage(file, cmd, (void __user *)arg);
	if (!io)
		return -EBADF;
	if (copy_from_user(&dma, (void __user *)arg, sizeof(dma)))
		return -EFAULT;
	if (!dma.len || dma.len > HVI_PAGE)
		return -EINVAL;
	user = u64_to_user_ptr(dma.buffer);
	buffer = kmalloc(dma.len, GFP_KERNEL);
	if (!buffer)
		return -ENOMEM;
	rc = -EFAULT;
	if (cmd == HVI_WRITE && copy_from_user(buffer, user, dma.len))
		goto out;
	mutex_lock(&io->lock);
	rc = io->live ? hvi_access(&io->bus, &io->vm->files.ram, &dma,
				   buffer, cmd == HVI_WRITE) : -EPIPE;
	mutex_unlock(&io->lock);
	if (!rc && cmd == HVI_READ && copy_to_user(user, buffer, dma.len))
		rc = -EFAULT;
out:
	kfree(buffer);
	return rc;
}

static const struct file_operations io_ops = {
	.unlocked_ioctl = io_ioctl,
	.owner = THIS_MODULE,
	.open = io_open,
	.release = io_release,
	.poll = io_poll,
	.read = io_read,
	.mmap = io_mmap,
	.write = io_write,
	.llseek = no_llseek,
};

static struct miscdevice io_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "hkvm",
	.fops = &io_ops,
	.mode = 0600,
};

struct device *hosted_device(void)
{
	return io_device.this_device;
}

int hosted_io_register(struct hosted_vm *vm)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(backend.rings); i++)
		init_waitqueue_head(&backend.rings[i].wait);
	backend.vm = vm;
	mutex_init(&backend.lock);
	init_waitqueue_head(&backend.poll);
	INIT_KFIFO(backend.tx);
	INIT_KFIFO(backend.rx);
	return misc_register(&io_device);
}

void hosted_io_unregister(void)
{
	misc_deregister(&io_device);
}
