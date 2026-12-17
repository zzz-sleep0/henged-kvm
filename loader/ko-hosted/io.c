// SPDX-License-Identifier: GPL-2.0-only
/* One exclusive VMM fd. The CPU0 worker retains its switch frame during I/O.
 * Lock order: control -> io. Never hold either over userspace or a wait.
 */
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/kfifo.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "io.h"
#include "virtio.h"

enum io_phase { IO_IDLE, IO_READY, IO_SENT, IO_DONE, IO_ERROR };

struct hosted_io {
	struct mutex lock;
	wait_queue_head_t poll;
	struct hosted_vm *vm;
	struct hosted_bus bus;
	struct hvi_exit access;
	u64 slot;
	long result;
	bool config;
	bool opened, started, live;
	atomic_t rx_kick, net_kick;
	bool net, net_reset;
	u64 generation, net_drops;
	STRUCT_KFIFO_REC_2(65536) net_tx;
	STRUCT_KFIFO_REC_2(65536) net_rx;
	enum io_phase phase;
	u64 blocks, serial, index, dropped;
	DECLARE_KFIFO(tx, u8, 65536);
	DECLARE_KFIFO(rx, u8, 4096);
	u8 data[HIO_BLOCK_SIZE];
};

static struct hosted_io backend;
static_assert(sizeof(struct hosted_io_header) == 24);
static_assert(HIO_NET_MAX == HOSTED_NET_MAX);
static_assert(HIO_BLOCK_SIZE == HOSTED_BLOCK_SIZE);

static int io_open(struct inode *inode, struct file *file)
{
	struct hosted_io *io = &backend;
	int rc = 0;

	mutex_lock(&io->lock);
	if (io->opened || io->live) {
		rc = -EBUSY;
	} else {
		memset(&io->bus, 0, sizeof(io->bus));
		io->opened = true;
		io->started = false;
		io->net = io->net_reset = false;
		io->net_drops = 0;
		kfifo_reset(&io->net_rx);
		kfifo_reset(&io->net_tx);
		atomic_set(&io->net_kick, 0);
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

	hosted_io_detach(io);
	mutex_lock(&io->lock);
	io->opened = false;
	if (!io->live)
		hvi_release(&io->bus);
	mutex_unlock(&io->lock);
	return 0;
}

bool hosted_io_started(struct hosted_io *io)
{
	return io->started;
}

void hosted_io_begin(struct hosted_io *io, u64 blocks)
{
	mutex_lock(&io->lock);
	io->blocks = blocks;
	io->dropped = 0;
	io->started = true;
	io->live = true;
	hvi_reset(&io->bus);
	io->net_reset = io->net;
	io->generation++;
	mutex_unlock(&io->lock);
}

void hosted_io_reset(struct hosted_io *io)
{
	mutex_lock(&io->lock);
	kfifo_reset(&io->rx);
	atomic_set(&io->rx_kick, 0);
	kfifo_reset(&io->tx);
	kfifo_reset(&io->net_tx);
	kfifo_reset(&io->net_rx);
	atomic_set(&io->net_kick, 0);
	hvi_reset(&io->bus);
	io->generation++;
	io->net_reset = io->net;
	wake_up(&io->poll);
	mutex_unlock(&io->lock);
}

void hosted_io_end(struct hosted_io *io)
{
	mutex_lock(&io->lock);
	io->live = false;
	if (!io->opened)
		hvi_release(&io->bus);
	if (io->net_drops)
		pr_warn("hosted: net dropped %llu frames\n", io->net_drops);
	if (io->dropped)
		pr_warn("hosted: VMM console dropped %llu bytes\n", io->dropped);
	mutex_unlock(&io->lock);
	wake_up(&io->poll);
}

u64 hosted_io_capacity(struct hosted_io *io)
{
	return io->blocks;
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

bool hosted_net_pending(struct hosted_io *io)
{
	return io && atomic_read(&io->net_kick);
}

bool hosted_net_claim(struct hosted_io *io)
{
	return io && atomic_xchg(&io->net_kick, 0);
}

long hosted_net_io(struct hosted_io *io, u64 op, void *page, u64 len)
{
	long rc = HOSTED_EINVAL;

	if (!io)
		return op == HOSTED_NET_QUERY ? 0 : HOSTED_EPERM;
	mutex_lock(&io->lock);
	if (op == HOSTED_NET_QUERY) {
		rc = io->net;
	} else if (io->net && op == HOSTED_NET_TX && len >= 14 && len <= HIO_NET_MAX) {
		if (kfifo_in(&io->net_tx, page, len) != len) {
			io->net_drops++;
			rc = HOSTED_EBUSY;
		} else {
			rc = 0;
			wake_up(&io->poll);
		}
	} else if (io->net && op == HOSTED_NET_RX && len == HIO_NET_MAX) {
		rc = kfifo_out(&io->net_rx, page, len);
	}
	mutex_unlock(&io->lock);
	return rc;
}

/* The only writer of the bounce buffer is HIO_DATA in IO_SENT. After
 * completion it is immutable until this worker issues the next request.
 */
const void *hosted_io_read_block(struct hosted_vcpu *vcpu, u64 block)
{
	struct hosted_io *io = vcpu->vm->io;
	const void *data = NULL;

	if (irqs_disabled() || in_atomic() || block >= io->blocks)
		return NULL;
	mutex_lock(&io->lock);
	io->index = block;
	io->serial++;
	WRITE_ONCE(io->phase, IO_READY);
	mutex_unlock(&io->lock);
	wake_up(&io->poll);
	wait_event_timeout(vcpu->wait,
			   READ_ONCE(io->phase) >= IO_DONE ||
			   READ_ONCE(vcpu->request) != HOSTED_FORCE_NONE, 5 * HZ);
	mutex_lock(&io->lock);
	if (io->phase == IO_DONE)
		data = io->data;
	WRITE_ONCE(io->phase, IO_IDLE);
	mutex_unlock(&io->lock);
	return data;
}

static __poll_t io_poll(struct file *file, poll_table *wait)
{
	struct hosted_io *io = file->private_data;
	__poll_t mask = 0;

	poll_wait(file, &io->poll, wait);
	mutex_lock(&io->lock);
	if (io->phase == IO_READY || !kfifo_is_empty(&io->tx) ||
	    io->net_reset || !kfifo_is_empty(&io->net_tx))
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
		u8 data[HIO_NET_MAX];
	} msg = { .h.version = HIO_VERSION };
	ssize_t rc;

	if (count < sizeof(msg.h) + HIO_CONSOLE_MAX)
		return -EMSGSIZE;
	mutex_lock(&io->lock);
	if (io->phase == IO_READY) {
		if (io->config) {
			msg.h.type = HIO_VIO_EXIT;
			msg.h.len = sizeof(io->access);
			memcpy(msg.data, &io->access, msg.h.len);
		} else {
			msg.h.type = HIO_READ;
		}
		msg.h.id = io->serial;
		msg.h.block = io->config ? io->slot : io->index;
		WRITE_ONCE(io->phase, IO_SENT);
	} else if (!kfifo_is_empty(&io->tx)) {
		msg.h.type = HIO_TX;
		msg.h.len = kfifo_out(&io->tx, msg.data, HIO_CONSOLE_MAX);
	} else if (io->net_reset) {
		msg.h.type = HIO_NET_RESET;
		msg.h.id = io->generation;
		io->net_reset = false;
	} else if (!kfifo_is_empty(&io->net_tx)) {
		if (count < sizeof(msg.h) + kfifo_peek_len(&io->net_tx)) {
			mutex_unlock(&io->lock);
			return -EMSGSIZE;
		}
		msg.h.type = HIO_NET_TX;
		msg.h.id = io->generation;
		msg.h.len = kfifo_out(&io->net_tx, msg.data, HIO_NET_MAX);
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
	if ((msg.h.type == HIO_READ || msg.h.type == HIO_VIO_EXIT) &&
	    msg.h.id == io->serial && io->phase == IO_SENT)
		WRITE_ONCE(io->phase, IO_READY);
	else if (msg.h.type == HIO_NET_RESET)
		io->net_reset = true;
	else if (msg.h.type == HIO_NET_TX)
		io->net_drops++;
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

	if (count < sizeof(h) || count > sizeof(h) + HIO_BLOCK_SIZE)
		return -EMSGSIZE;
	if (copy_from_user(&h, buf, sizeof(h)))
		return -EFAULT;
	if (h.version != HIO_VERSION || h.len != count - sizeof(h))
		return -EINVAL;
	if (h.type == HIO_NET_ATTACH) {
		if (h.len || h.block || h.id)
			return -EINVAL;
		mutex_lock(&io->lock);
		if (io->started || io->net || io->bus.kick[HVI_NET])
			rc = -EBUSY;
		else
			io->net = true;
		mutex_unlock(&io->lock);
		return rc;
	}
	if (h.type == HIO_RUN) {
		if (h.len || !h.block || h.block > (1ULL << 32))
			return -EINVAL;
		rc = hosted_io_start(io, h.id, h.block);
		return rc ? rc : count;
	}
	if (h.len) {
		payload = memdup_user(buf + sizeof(h), h.len);
		if (IS_ERR(payload))
			return PTR_ERR(payload);
	}
	mutex_lock(&io->lock);
	if (h.type == HIO_VIO_ATTACH) {
		if (io->started || h.len ||
		    (h.block == HVI_NET && io->net))
			rc = -EINVAL;
		else
			rc = hvi_attach(&io->bus, h.block, h.id) ?: count;
	} else if (!io->live) {
		rc = -EPIPE;
	} else if (h.type == HIO_VIO_REPLY) {
		struct hvi_reply *reply = payload;

		if (!io->config || io->phase != IO_SENT ||
		    h.block != io->slot || h.id != io->serial)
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
			wake_up(&io->vm->vcpu.wait);
		}
	} else if (h.type == HIO_VIO_IRQ) {
		rc = h.len ? -EINVAL : hvi_interrupt(&io->bus, h.block, h.id);
		if (!rc) {
			wake_up(&io->vm->vcpu.wait);
			rc = count;
		}
	} else if (h.type == HIO_NET_RX) {
		if (!io->net || h.block || h.len < 14 || h.len > HIO_NET_MAX)
			rc = -EINVAL;
		else if (h.id != io->generation)
			rc = -ESTALE;
		else if (kfifo_in(&io->net_rx, payload, h.len) != h.len) {
			io->net_drops++;
			rc = -EAGAIN;
		} else {
			atomic_set(&io->net_kick, 1);
			wake_up(&io->vm->vcpu.wait);
		}
	} else if (h.type == HIO_RX) {
		if (!h.len || h.len > HIO_CONSOLE_MAX || h.id || h.block)
			rc = -EINVAL;
		else if (kfifo_avail(&io->rx) < h.len)
			rc = -EAGAIN;
		else {
			kfifo_in(&io->rx, payload, h.len);
			atomic_set(&io->rx_kick, 1);
			wake_up(&io->vm->vcpu.wait);
		}
	} else if ((h.type == HIO_DATA && h.len == HIO_BLOCK_SIZE) ||
		   (h.type == HIO_ERROR && !h.len)) {
		if (io->config || io->phase != IO_SENT || h.id != io->serial || h.block != io->index) {
			rc = -ESTALE;
		} else {
			if (h.len)
				memcpy(io->data, payload, h.len);
			WRITE_ONCE(io->phase, h.len ? IO_DONE : IO_ERROR);
			wake_up(&io->vm->vcpu.wait);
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

bool hosted_io_vio_disk(struct hosted_io *io)
{
	return io && io->bus.kick[HVI_DISK];
}

long hosted_io_virtio(struct hosted_io *io, u64 op, u64 slot, u64 arg)
{
	long rc = HOSTED_EINVAL;
	struct hosted_vcpu *vcpu;

	if (!io || slot >= HVI_SLOTS || !io->bus.kick[slot])
		return op == HOSTED_VIO_ID ? 0 : HOSTED_ENOSYS;
	vcpu = &io->vm->vcpu;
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
	io->serial++;
	io->config = true;
	WRITE_ONCE(io->phase, IO_READY);
	mutex_unlock(&io->lock);
	wake_up(&io->poll);
	wait_event_timeout(vcpu->wait, READ_ONCE(io->phase) == IO_DONE ||
			   READ_ONCE(vcpu->request) != HOSTED_FORCE_NONE, 5 * HZ);
	mutex_lock(&io->lock);
	rc = io->phase == IO_DONE ? io->result : HOSTED_EBUSY;
	io->config = false;
	WRITE_ONCE(io->phase, IO_IDLE);
out:
	mutex_unlock(&io->lock);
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
		return -ENOTTY;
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
	.write = io_write,
	.llseek = no_llseek,
};

static struct miscdevice io_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "hosted-vcpu",
	.fops = &io_ops,
	.mode = 0600,
};

int hosted_io_register(struct hosted_vm *vm)
{
	backend.vm = vm;
	mutex_init(&backend.lock);
	init_waitqueue_head(&backend.poll);
	INIT_KFIFO(backend.net_rx);
	INIT_KFIFO(backend.net_tx);
	INIT_KFIFO(backend.tx);
	INIT_KFIFO(backend.rx);
	return misc_register(&io_device);
}

void hosted_io_unregister(void)
{
	misc_deregister(&io_device);
}
