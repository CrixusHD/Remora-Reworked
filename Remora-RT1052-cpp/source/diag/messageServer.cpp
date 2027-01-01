#include "messageServer.h"

#include <cstdio>
#include <cstring>

#include "lwip/opt.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"

#include "../ethernet.h"
#include "../extern.h"
#include "messageLog.h"


// 27181, 27182, TFTP, the running upload, the rejection of a second one and this port. Without a free one the board could
// not reject the second upload.
static_assert(MEMP_NUM_UDP_PCB >= 6, "not enough UDP control blocks");
static_assert(sizeof(messageReply_t) + MESSAGE_TEXT_MAX + 28U <= 1500U, "the answer would be fragmented");

static uint32_t s_bootId;


void messageServerSetBootId(uint32_t id)
{
	s_bootId = id;
}


// Everything that is not a valid request is dropped silently, nothing is printed here: anybody in the network could fill the
// messages that way.
static void messageRequested(void *arg, struct udp_pcb *pcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
	(void)arg;

	if (p == NULL)
	{
		return;
	}

	messageRequest_t request;
	const bool complete = (p->next == NULL) && (p->len == sizeof(request)) && (p->tot_len == sizeof(request));
	if (complete)
	{
		memcpy(&request, p->payload, sizeof(request));
	}
	const ip_addr_t sender = *addr;					// addr may point into p (lwip/udp.h)
	pbuf_free(p);

	if (!complete || (request.magic != MESSAGE_REQUEST_MAGIC) || (request.version != MESSAGE_VERSION))
	{
		return;
	}

	if ((comms == nullptr) || comms->inUse() || configUploadActive)
	{
		return;
	}

	messageRange_t range;
	if (!messageLogRange(request.part, range) || (request.offset > range.end))
	{
		return;
	}

	messageReply_t reply;
	reply.magic = MESSAGE_REPLY_MAGIC;
	reply.part = request.part;
	reply.flags = range.truncated ? MESSAGE_FLAG_TRUNCATED : 0U;
	reply.bootId = s_bootId;
	reply.oldest = range.oldest;
	reply.offset = (request.offset < range.oldest) ? range.oldest : request.offset;
	reply.end = range.end;

	const uint32_t left = range.end - reply.offset;
	const uint32_t length = (left < MESSAGE_TEXT_MAX) ? left : MESSAGE_TEXT_MAX;

	// may fail when lwIP runs out of memory: the script asks again
	struct pbuf *answer = pbuf_alloc(PBUF_TRANSPORT, (u16_t)(sizeof(reply) + length), PBUF_RAM);
	if (answer == NULL)
	{
		return;
	}

	uint8_t *payload = (uint8_t *)answer->payload;
	memcpy(payload, &reply, sizeof(reply));
	(void)messageLogCopy(request.part, reply.offset, &payload[sizeof(reply)], length);

	udp_sendto(pcb, answer, &sender, port);
	pbuf_free(answer);
}


void messageServerInit(void)
{
	ip_addr_t address;
	IP_ADDR4(&address, configIP_ADDR0, configIP_ADDR1, configIP_ADDR2, configIP_ADDR3);

	struct udp_pcb *pcb = udp_new();
	if ((pcb == NULL) || (udp_bind(pcb, &address, MESSAGE_PORT) != ERR_OK))
	{
		if (pcb != NULL)
		{
			udp_remove(pcb);
		}
		printf("Error - no UDP port for reading the messages\n");
		return;
	}
	udp_recv(pcb, messageRequested, NULL);
}
