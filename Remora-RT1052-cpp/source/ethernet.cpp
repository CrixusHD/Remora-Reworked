#include "lwip/opt.h"

#include "lwip/timeouts.h"
#include "lwip/sys.h"
#include "lwip/init.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "netif/ethernet.h"
#include "enet_ethernetif.h"

#include "board.h"
#include "ethernet.h"
#include "linkMonitor.h"

#include "fsl_silicon_id.h"
#include "fsl_phy.h"
#include "fsl_phylan8720a.h"
#include "fsl_enet_mdio.h"
#include "fsl_gpio.h"
#include "fsl_iomuxc.h"

#include <cstddef>
#include <cstring>

#include "configuration.h"
#include "remora.h"
#include "extern.h"
#include "modules/comms/udpPacket.h"
#include "safety/restart.h"


static mdio_handle_t mdioHandle = {.ops = &linkMdioOps};
static phy_handle_t phyHandle   = {.phyAddr = BOARD_ENET0_PHY_ADDRESS, .mdioHandle = &mdioHandle, .ops = &phylan8720a_ops};
static phy_handle_t startHandle = {.phyAddr = BOARD_ENET0_PHY_ADDRESS, .mdioHandle = &mdioHandle, .ops = &linkStartOps};
struct netif netif;
static LinkMonitor linkMonitor(&netif, &phyHandle);

void udp_data_callback(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *addr, u16_t port);
void udp_mpg_callback(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *addr, u16_t port);

// lwIP takes packets on a link that is down, but cannot answer them: a WRITE would count without its ACK and a TFTP request
// erase the flash before its first ACK fails. Drop them here, the board and LinuxCNC then see the same connection.
static err_t linkInput(struct pbuf *p, struct netif *n)
{
    if (!netif_is_link_up(n))
    {
        pbuf_free(p);
        return ERR_OK;
    }
    return ethernet_input(p, n);
}

void initEthernet(void)
{
    ip4_addr_t netif_ipaddr, netif_netmask, netif_gw;
    ethernetif_config_t enet_config = {
        .phyHandle = &startHandle
    };

    const clock_enet_pll_config_t config = {.enableClkOutput = true, .enableClkOutput25M = false, .loopDivider = 1};
    CLOCK_InitEnetPll(&config);

    IOMUXC_EnableMode(IOMUXC_GPR, kIOMUXC_GPR_ENET1TxClkOutputDir, true);

    mdioHandle.resource.csrClock_Hz = CLOCK_GetFreq(kCLOCK_IpgClk);

    (void)SILICONID_ConvertToMacAddr(&enet_config.macAddress);

    IP4_ADDR(&netif_ipaddr, configIP_ADDR0, configIP_ADDR1, configIP_ADDR2, configIP_ADDR3);
    IP4_ADDR(&netif_netmask, configNET_MASK0, configNET_MASK1, configNET_MASK2, configNET_MASK3);
    IP4_ADDR(&netif_gw, configGW_ADDR0, configGW_ADDR1, configGW_ADDR2, configGW_ADDR3);

    lwip_init();

    netif_add(&netif, &netif_ipaddr, &netif_netmask, &netif_gw, &enet_config, ethernetif0_init, linkInput);
    netif_set_link_down(&netif);		// set by the port, the LinkMonitor knows when the link is really up (B-9)
    netif_set_default(&netif);
    netif_set_up(&netif);
    linkMonitor.begin(sys_now());

    NVIC_SetPriority(ENET_IRQn, 5);
#if defined(ENET_1588_Timer_IRQn)
    NVIC_SetPriority(ENET_1588_Timer_IRQn, 5);
#endif
}

void EthernetTasks(void)
{
    ethernetif_input(&netif);
    sys_check_timeouts();
}

// The restart is limited (restartPhy()): without a PHY nothing can release the board, the outputs are switched off and stay
// so, but a reset leaves them undefined until the configuration is loaded. It is never done during the config upload.
void EthernetLinkTask(void)
{
    const uint32_t now = sys_now();
    const bool busy = configUploadActive || ((comms != nullptr) && comms->inUse());

    linkMonitor.poll(now, busy);

    if (linkMonitor.phyStable(now))
    {
        restartPhyOk();
    }
    else if (!busy && linkMonitor.phyDead(now) && restartPhy())
    {
        printf("Error - the ethernet PHY does not answer, reset\n");
        SDK_DelayAtLeastUs(50000U, SystemCoreClock);		// let the UART send the message
        NVIC_SystemReset();
    }
}

void udpServer_init(void)
{
   struct udp_pcb *upcb, *upcb2;
   err_t err;

   ip_addr_t myIPADDR;
   IP_ADDR4(&myIPADDR, configIP_ADDR0, configIP_ADDR1, configIP_ADDR2, configIP_ADDR3);

   // UDP control block for data
   upcb = udp_new();
   err = udp_bind(upcb, &myIPADDR, 27181);  // 27181 is the server UDP port


   /* 3. Set a receive callback for the upcb */
   if(err == ERR_OK)
   {
	   udp_recv(upcb, udp_data_callback, NULL);
   }
   else
   {
	   udp_remove(upcb);
   }


   // UDP control block for MPG
   upcb2 = udp_new();
   err = udp_bind(upcb2, &myIPADDR, 27182);  // 27182 is the server UDP port for NVMPG

   if(err == ERR_OK)
   {
	   udp_recv(upcb2, udp_mpg_callback, NULL);
   }
   else
   {
	   udp_remove(upcb2);
   }
}

// Remora data port. Unknown packets are dropped silently. RemoraComms decides whether a WRITE counts (D-11), a rejected one
// is answered with PRU_ESTOP and has no effect. Only an accepted WRITE counts for the comms watchdog (review K1): a client
// that only polls with READ must never keep the last motion command alive.
// While the board is ready or released, only the sender that started the connection may WRITE (B-11). READ is answered for
// everybody: it changes nothing, and a second LinuxCNC sees that the board is in use.
void udp_data_callback(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
	(void)arg;

	uint16_t txlen = 0;
	uint8_t  reply[BUFFER_SIZE];

	if (p == NULL)
	{
		return;
	}

	// one copy with pbuf_copy_partial: safe for short and chained pbufs
	uint8_t staging[BUFFER_SIZE] = {0};
	const u16_t packetLen = p->tot_len;
	const u16_t copied = pbuf_copy_partial(p, staging, (packetLen < sizeof(staging)) ? packetLen : (u16_t)sizeof(staging), 0);
	const dataPacket_t packet = parseDataPacket(staging, copied, packetLen);

	if (packet.kind == dataPacketKind_t::READ)
	{
		// Take a consistent snapshot of txData. The feedback words are written by interrupts: jointFeedback by
		// the DMA ISR (DMA stepgen) or the base thread (stepgen), processVariable / inputs by the base and servo
		// threads. A byte wise copy that is interrupted in the middle of a 32 bit value sends a torn value to
		// LinuxCNC. The copy is done with all interrupts disabled (64 bytes, well below 1 us), PRIMASK is
		// saved / restored. The release state belongs to the same moment as the feedback.
		txData_t data;
		const uint32_t primask = DisableGlobalIRQ();
		for (uint32_t i = 0; i < BUFFER_SIZE; i++)
		{
			data.txBuffer[i] = txData.txBuffer[i];
		}
		comms->getState(data);
		EnableGlobalIRQ(primask);

		// locked (no watchdog, config upload, ...) or a component with another protocol: LinuxCNC drops its status and
		// does not enable again. The content is valid all the same.
		data.header = ((packet.version != PROTO_VERSION) || (data.boardState == BOARD_LOCKED)) ? PRU_ESTOP : PRU_DATA;
		data.seq = packet.seq;
		memcpy(reply, data.txBuffer, sizeof(data.txBuffer));
		txlen = BUFFER_SIZE;
	}
	else if (packet.kind == dataPacketKind_t::WRITE)
	{
		const commsSender_t from = {ip4_addr_get_u32(ip_2_ip4(addr)), port};

		// a packet with a wrong length or one that could not be copied completely is rejected, too
		const uint32_t ackHeader = (packet.complete && comms->writeReceived(staging, packetLen, from)) ? PRU_ACKNOWLEDGE : PRU_ESTOP;
		memcpy(&reply[0], &ackHeader, sizeof(ackHeader));
		reply[4] = staging[offsetof(rxData_t, seq)];
		txlen = ACK_LEN;
	}

	// the received packet is not needed any more
	pbuf_free(p);

	if (txlen == 0U)
	{
		return;											// nothing to answer (unknown / malformed packet)
	}

	// allocate pbuf from RAM - may fail when lwIP runs out of memory: drop the reply instead of crashing
	struct pbuf *txBuf = pbuf_alloc(PBUF_TRANSPORT, txlen, PBUF_RAM);
	if (txBuf == NULL)
	{
		return;
	}

	memcpy(txBuf->payload, reply, txlen);

	// reply to the sender, the PCB stays unconnected: anybody may READ and the next connection may come from somewhere else
	udp_sendto(upcb, txBuf, addr, port);

	pbuf_free(txBuf);
}

void udp_mpg_callback(void *arg, struct udp_pcb *upcb, struct pbuf *p, const ip_addr_t *addr, u16_t port)
{
	(void)arg; (void)upcb; (void)addr; (void)port;

	if (p == NULL)
	{
		return;
	}

	// copy the UDP payload into a staging buffer first: the servo thread (NVMPG module) reads mpgData
	uint8_t staging[sizeof(mpgData.payload)] = {0};
	const u16_t packetLen = p->tot_len;
	const u16_t copied = pbuf_copy_partial(p, staging, (packetLen < sizeof(staging)) ? packetLen : (u16_t)sizeof(staging), 0);

	// Free the p buffer
	pbuf_free(p);

	// only accept valid packets that fit into the MPG structure, and only if an NVMPG module is configured
	mpgData_t packet;
	if ((MPG == nullptr) || !parseMpgPacket(staging, copied, packetLen, packet))
	{
		return;
	}

	// commit atomically with respect to the servo thread, a shorter packet clears the rest (no stale bytes)
	const uint32_t primask = DisableGlobalIRQ();
	for (uint32_t i = 0; i < sizeof(mpgData.payload); i++)
	{
		mpgData.payload[i] = packet.payload[i];
	}
	EnableGlobalIRQ(primask);

	// use a standard module interface to trigger the update of the MPG
	MPG->configure();
}
