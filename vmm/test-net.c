// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "net.h"
#include "../abi/hosted-io.h"

int main(void)
{
	static const unsigned char arp[60] = {
		255,255,255,255,255,255, 2,72,76,0,0,1, 8,6,
		0,1,8,0,6,4,0,1, 2,72,76,0,0,1, 10,0,2,15,
		0,0,0,0,0,0, 10,0,2,2,
	};
	int s[2];
	struct network *net;
	struct {
		struct hosted_io_header h;
		unsigned char bytes[HIO_NET_MAX];
	} msg;

	alarm(5);
	assert(!socketpair(AF_UNIX, SOCK_SEQPACKET, 0, s));
	setenv("HOSTED_DNS", "invalid", 1);
	assert(net_create(&net, s[0], NULL, NULL) < 0 && errno == EINVAL);
	setenv("HOSTED_DNS", "1.1.1.1", 1);
	assert(!net_create(&net, s[0], NULL, NULL));
	assert(read(s[1], &msg, sizeof(msg)) == sizeof(msg.h));
	assert(msg.h.type == HIO_NET_ATTACH && !msg.h.len);
	for (int id = 1; id <= 2; id++) {
		assert(!net_reset(net, id));
		assert(net_tx(net, id - 1, arp, sizeof(arp)) < 0);
		assert(net_tx(net, id, arp, 13) < 0);
		assert(net_tx(net, id, arp, HIO_NET_MAX + 1) < 0);
		assert(!net_tx(net, id, arp, sizeof(arp)));
		ssize_t n = read(s[1], &msg, sizeof(msg));
		assert(n >= (ssize_t)sizeof(msg.h) + 42);
		assert(msg.h.type == HIO_NET_RX && msg.h.id == (unsigned)id);
		assert(msg.h.len + sizeof(msg.h) == (size_t)n);
		assert(!memcmp(msg.bytes, arp + 6, 6) && msg.bytes[21] == 2);
	}
	net_close(net);
	puts("PASS Ethernet attach, frame limits, ARP and generation reset");
}
