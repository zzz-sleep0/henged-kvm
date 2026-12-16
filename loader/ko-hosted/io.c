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

enum io_phase { IO_IDLE, IO_READY, IO_SENT, IO_DONE, IO_ERROR };

struct hosted_io {
	struct mutex lock;
	wait_queue_head_t poll;
	struct hosted_vm *vm;
	bool opened, started, live;
	atomic_t rx_kick;
	enum io_phase phase;
	u64 blocks, serial, index, dropped;
	DECLARE_KFIFO(tx, u8, 65536);
	DECLARE_KFIFO(rx, u8, 4096);
	u8 data[HIO_BLOCK_SIZE];
};

static struct hosted_io backend;
static_assert(sizeof(struct hosted_io_header) == 24);
static_assert(HIO_BLOCK_SIZE == HOSTED_BLOCK_SIZE);

static int io_open(struct inode *inode, struct file *file)
{
	struct hosted_io *io = &backend;
	int rc = 0;

	mutex_lock(&io->lock);
	if (io->opened || io->live) {
		rc = -EBUSY;
	} else {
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

	hosted_io_detach(io);
	mutex_lock(&io->lock);
	io->opened = false;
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
	mutex_unlock(&io->lock);
}

void hosted_io_reset(struct hosted_io *io)
{
	mutex_lock(&io->lock);
	kfifo_reset(&io->rx);
	atomic_set(&io->rx_kick, 0);
	kfifo_reset(&io->tx);
	mutex_unlock(&io->lock);
}

void hosted_io_end(struct hosted_io *io)
{
	mutex_lock(&io->lock);
	io->live = false;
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

	if (count < sizeof(msg))
		return -EMSGSIZE;
	mutex_lock(&io->lock);
	if (io->phase == IO_READY) {
		msg.h.type = HIO_READ;
		msg.h.id = io->serial;
		msg.h.block = io->index;
		WRITE_ONCE(io->phase, IO_SENT);
	} else if (!kfifo_is_empty(&io->tx)) {
		msg.h.type = HIO_TX;
		msg.h.len = kfifo_out(&io->tx, msg.data, sizeof(msg.data));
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
	if (msg.h.type == HIO_READ && msg.h.id == io->serial && io->phase == IO_SENT)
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

	if (count < sizeof(h) || count > sizeof(h) + HIO_BLOCK_SIZE)
		return -EMSGSIZE;
	if (copy_from_user(&h, buf, sizeof(h)))
		return -EFAULT;
	if (h.version != HIO_VERSION || h.len != count - sizeof(h))
		return -EINVAL;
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
	if (!io->live) {
		rc = -EPIPE;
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
		if (io->phase != IO_SENT || h.id != io->serial || h.block != io->index) {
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

static const struct file_operations io_ops = {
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
	INIT_KFIFO(backend.tx);
	INIT_KFIFO(backend.rx);
	return misc_register(&io_device);
}

void hosted_io_unregister(void)
{
	misc_deregister(&io_device);
}
