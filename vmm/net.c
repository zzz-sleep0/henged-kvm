// SPDX-License-Identifier: GPL-2.0-only
/* IPv4 user networking. Only the VMM event loop owns the slirp instance. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "net.h"
#include "../abi/hosted-io.h"

#ifdef HOSTED_SLIRP
#include <slirp/libslirp.h>

struct network {
	Slirp *stack;
	net_rx_fn rx_fn;
	void *opaque;
	SlirpConfig config;
	int fd;
	uint64_t generation;
	unsigned long rx, tx, dropped;
	unsigned int count;
	struct pollfd fds[1028];
	bool overflow;
};

static ssize_t receive(const void *pkt, size_t n, void *opaque)
{
	struct network *net = opaque;
	struct {
		struct hosted_io_header h;
		unsigned char bytes[HIO_NET_MAX];
	} msg = { .h = { HIO_VERSION, HIO_NET_RX, 0, net->generation, 0 } };
	ssize_t rc;

	if (n < 14 || n > sizeof(msg.bytes)) {
		net->dropped++;
		return 0;
	}
	if (net->rx_fn) {
		if (net->rx_fn(net->opaque, pkt, n)) {
			net->dropped++;
			return 0;
		}
		net->rx++;
		return n;
	}
	msg.h.len = n;
	memcpy(msg.bytes, pkt, n);
	do {
		rc = write(net->fd, &msg, sizeof(msg.h) + n);
	} while (rc < 0 && errno == EINTR);
	if (rc != (ssize_t)(sizeof(msg.h) + n)) {
		net->dropped++;
		return 0;
	}
	net->rx++;
	return n;
}

static int64_t now_ns(void *opaque)
{
	struct timespec t;

	(void)opaque;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}

/* No router advertisement timer in IPv4-only mode. All socket registrations
 * are rebuilt by slirp_pollfds_fill() on this same thread. */
static void registration(int fd, void *p) { (void)fd; (void)p; }
static void notify(void *p) { (void)p; }
static void guest_error(const char *s, void *p)
{
	(void)p;
	fprintf(stderr, "slirp: %s\n", s);
}

static const SlirpCb callbacks = {
	.send_packet = receive, .clock_get_ns = now_ns, .guest_error = guest_error,
	.register_poll_fd = registration, .unregister_poll_fd = registration,
	.notify = notify,
};

int net_reset(struct network *net, uint64_t generation)
{
	if (!net || !generation) {
		errno = EPROTO;
		return -1;
	}
	if (net->stack)
		slirp_cleanup(net->stack);
	net->generation = generation;
	net->stack = slirp_new(&net->config, &callbacks, net);
	if (!net->stack) {
		errno = EIO;
		return -1;
	}
	fprintf(stderr, "Hosted Ethernet generation=%llu, DHCP 10.0.2.15, DNS %s\n",
		(unsigned long long)generation, inet_ntoa(net->config.vnameserver));
	return 0;
}

int net_create(struct network **out, int fd, net_rx_fn rx, void *opaque)
{
	struct hosted_io_header h = { HIO_VERSION, HIO_NET_ATTACH, 0, 0, 0 };
	const char *dns = getenv("HOSTED_DNS");
	struct network *net;

	*out = NULL;
	if (!dns || !*dns)
		return 0;
	net = calloc(1, sizeof(*net));
	if (!net)
		return -1;
	net->fd = fd;
	net->rx_fn = rx;
	net->opaque = opaque;
	net->config = (SlirpConfig){
		.version = 4, .in_enabled = true, .disable_host_loopback = true,
		/* Keep DHCP option 6, bypass slirp host resolv.conf redirection. */
		.disable_dns = true,
		.vnetwork.s_addr = htonl(0x0a000200), .vnetmask.s_addr = htonl(0xffffff00),
		.vhost.s_addr = htonl(0x0a000202), .vdhcp_start.s_addr = htonl(0x0a00020f),
		.if_mtu = 1500, .if_mru = 1500,
	};
	/* Android has no /etc/resolv.conf. Advertise a routable IPv4 DNS
	 * server outside the virtual subnet via DHCP. */
	if (inet_pton(AF_INET, dns, &net->config.vnameserver) != 1 ||
	    (ntohl(net->config.vnameserver.s_addr) >> 8) == 0x0a0002) {
		free(net);
		errno = EINVAL;
		return -1;
	}
	if (!rx && write(fd, &h, sizeof(h)) != sizeof(h)) {
		free(net);
		return -1;
	}
	*out = net;
	return 0;
}

void net_close(struct network *net)
{
	if (!net)
		return;
	if (net->stack)
		slirp_cleanup(net->stack);
	fprintf(stderr, "Ethernet tx=%lu rx=%lu dropped=%lu\n",
		net->tx, net->rx, net->dropped);
	free(net);
}

int net_tx(struct network *net, uint64_t generation, const void *frame, size_t len)
{
	if (!net || !net->stack || net->generation != generation ||
	    len < 14 || len > HIO_NET_MAX) {
		errno = EPROTO;
		return -1;
	}
	net->tx++;
	slirp_input(net->stack, frame, len);
	return 0;
}

static int add_fd(int fd, int events, void *opaque)
{
	struct network *net = opaque;
	short mask = 0;

	if (net->count >= sizeof(net->fds) / sizeof(net->fds[0])) {
		net->overflow = true;
		return -1;
	}
	if (events & SLIRP_POLL_IN)
		mask |= POLLIN;
	if (events & SLIRP_POLL_OUT)
		mask |= POLLOUT;
	if (events & SLIRP_POLL_PRI)
		mask |= POLLPRI;
	net->fds[net->count] = (struct pollfd){ fd, mask, 0 };
	return net->count++;
}

static int revents(int idx, void *opaque)
{
	struct network *net = opaque;
	short ev = net->fds[idx].revents;

	return (ev & POLLIN ? SLIRP_POLL_IN : 0) |
	       (ev & POLLOUT ? SLIRP_POLL_OUT : 0) |
	       (ev & POLLPRI ? SLIRP_POLL_PRI : 0) |
	       (ev & (POLLERR | POLLNVAL) ? SLIRP_POLL_ERR : 0) |
	       (ev & POLLHUP ? SLIRP_POLL_HUP : 0);
}

int net_poll(struct network *net, struct pollfd *fds, unsigned count, int timeout)
{
	uint32_t ms = timeout;
	int rc;

	if (!net || !net->stack)
		return poll(fds, count, timeout);
	memcpy(net->fds, fds, count * sizeof(*fds));
	net->count = count;
	slirp_pollfds_fill(net->stack, &ms, add_fd, net);
	if (net->overflow) {
		errno = EMFILE;
		return -1;
	}
	rc = poll(net->fds, net->count, ms == UINT32_MAX ? -1 : (int)ms);
	if (rc >= 0) {
		memcpy(fds, net->fds, count * sizeof(*fds));
		slirp_pollfds_poll(net->stack, 0, revents, net);
	}
	return rc;
}
#else
int net_create(struct network **net, int fd, net_rx_fn rx, void *opaque)
{
	(void)rx;
	(void)opaque;
	const char *dns = getenv("HOSTED_DNS");

	(void)fd;
	*net = NULL;
	if (!dns || !*dns)
		return 0;
	errno = ENOTSUP;
	return -1;
}
void net_close(struct network *net) { (void)net; }
int net_poll(struct network *net, struct pollfd *fds, unsigned count, int timeout)
{
	(void)net;
	return poll(fds, count, timeout);
}
int net_reset(struct network *net, uint64_t generation)
{
	(void)net;
	(void)generation;
	errno = EPROTO;
	return -1;
}
int net_tx(struct network *net, uint64_t generation, const void *frame, size_t len)
{
	(void)frame;
	(void)len;
	return net_reset(net, generation);
}
#endif

int net_open(struct network **net, int fd)
{
	return net_create(net, fd, NULL, NULL);
}
