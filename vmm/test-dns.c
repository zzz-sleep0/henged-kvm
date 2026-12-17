// SPDX-License-Identifier: GPL-2.0-only
/* Run the actual backend in the Android launch environment, without a VM. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "net.h"

static int response(void *opaque, const void *data, size_t len)
{
	const unsigned char *p = data;

	if (len >= 54 && p[12] == 8 && !p[13] && p[23] == 17 &&
	    p[34] == 0 && p[35] == 53 && p[42] == 0x42 && p[43] == 0x24 &&
	    (p[44] & 128) && !(p[45] & 15) && (p[48] || p[49]))
		*(int *)opaque = 1;
	return 0;
}

int main(void)
{
	struct network *net;
	int ok = 0;
	struct pollfd idle = { .fd = -1 };
	unsigned char arp[60] = {
		255,255,255,255,255,255, 2,72,76,0,0,1, 8,6,
		0,1,8,0,6,4,0,1, 2,72,76,0,0,1, 10,0,2,15,
		0,0,0,0,0,0, 10,0,2,2,
	};
	unsigned char query[] = {
		82,85,10,0,2,2, 2,72,76,0,0,1, 8,0,
		69,0,0,69,0,1,0,0,64,17,0,0,10,0,2,15,223,5,5,5,
		201,1,0,53,0,49,0,0,
		0x42,0x24,1,0,0,1,0,0,0,0,0,0,
		6,'m','i','r','r','o','r',12,'a','r','c','h','l','i','n','u','x','a','r','m',
		3,'o','r','g',0,0,1,0,1
	};
	unsigned sum = 0;

	for (int i = 14; i < 34; i += 2)
		sum += query[i] * 256 + query[i+1];
	while (sum >> 16)
		sum = (sum & 65535) + (sum >> 16);
	query[24] = ~sum >> 8;
	query[25] = ~sum;
	alarm(8);
	setenv("HOSTED_DNS", "223.5.5.5", 1);
	assert(!net_create(&net, -1, response, &ok));
	assert(!net_reset(net, 1));
	assert(!net_tx(net, 1, arp, sizeof(arp)));
	assert(!net_tx(net, 1, query, sizeof(query)));
	for (int i = 0; !ok && i < 30; i++)
		assert(net_poll(net, &idle, 1, 150) >= 0);
	net_close(net);
	puts(ok ? "PASS mirror.archlinuxarm.org" : "FAIL no DNS answer");
	return !ok;
}
