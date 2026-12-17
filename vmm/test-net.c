// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "net.h"

static int reply(void *opaque, const void *frame, size_t len)
{
	static const unsigned char mac[] = { 2, 72, 76, 0, 0, 1 };
	const unsigned char *p = frame;

	assert(len >= 42 && !memcmp(p, mac, sizeof(mac)) && p[21] == 2);
	(*(int *)opaque)++;
	return 0;
}

int main(void)
{
	static const unsigned char arp[60] = {
		255,255,255,255,255,255, 2,72,76,0,0,1, 8,6,
		0,1,8,0,6,4,0,1, 2,72,76,0,0,1, 10,0,2,15,
		0,0,0,0,0,0, 10,0,2,2,
	};
	int replies = 0;
	struct network *net;

	alarm(5);
	setenv("HOSTED_DNS", "invalid", 1);
	assert(net_create(&net, reply, &replies) < 0 && errno == EINVAL);
	setenv("HOSTED_DNS", "1.1.1.1", 1);
	assert(!net_create(&net, reply, &replies));
	for (int id = 1; id <= 2; id++) {
		assert(!net_reset(net, id));
		assert(net_tx(net, id - 1, arp, sizeof(arp)) < 0);
		assert(net_tx(net, id, arp, 13) < 0);
		assert(net_tx(net, id, arp, NET_FRAME_MAX + 1) < 0);
		assert(!net_tx(net, id, arp, sizeof(arp)));
		assert(replies == id);
	}
	net_close(net);
	puts("PASS Ethernet callback, frame limits, ARP and generation reset");
}
