#include "ethernet.cpp"						// die Firmware, über den Suchpfad
#include "linkMonitor.cpp"
#include "board_seite.h"
#include "firmware_globals.h"
#include "modules/digitalPin/digitalPin.h"
#include "modules/stepgen/stepgen.h"
#include <cstdlib>

// ---------------------------------------------------------------- was die Firmware in anderen Dateien anlegt
Module* MPG = nullptr;
mpgData_t mpgData;
volatile bool configUploadActive;
bool restartPhy(void) { return false; }
void restartPhyOk(void) {}
u32_t sys_now(void) { return 0; }
void SDK_DelayAtLeastUs(uint32_t, uint32_t) {}

// ---------------------------------------------------------------- lwIP
static std::vector<udp_pcb*> pcbs;
static std::vector<uint8_t> answer;
static int openPbufs;						// noch nicht zurückgegebene pbufs

struct udp_pcb* udp_new(void) { pcbs.push_back(new udp_pcb()); return pcbs.back(); }
void udp_remove(udp_pcb* p) { for (size_t i = 0; i < pcbs.size(); i++) if (pcbs[i] == p) pcbs.erase(pcbs.begin() + (long)i); }
err_t udp_bind(udp_pcb* p, const ip_addr_t*, u16_t port) { p->local_port = port; return ERR_OK; }
void udp_recv(udp_pcb* p, udp_recv_fn fn, void* arg) { p->recv = fn; p->recv_arg = arg; }
err_t udp_sendto(udp_pcb*, pbuf* b, const ip_addr_t*, u16_t)
{
	const uint8_t* d = (const uint8_t*)b->payload;
	answer.assign(d, d + b->tot_len);
	return ERR_OK;
}
pbuf* pbuf_alloc(pbuf_layer, u16_t len, pbuf_type)
{
	pbuf* b = (pbuf*)calloc(1, sizeof(pbuf) + len);
	b->payload = b + 1;
	b->len = b->tot_len = len;
	openPbufs++;
	return b;
}
u8_t pbuf_free(pbuf* b) { free(b); openPbufs--; return 1; }
u16_t pbuf_copy_partial(const pbuf* b, void* to, u16_t len, u16_t offset)
{
	if (offset >= b->tot_len) return 0;
	const u16_t n = (u16_t)((b->tot_len - offset < len) ? (b->tot_len - offset) : len);
	memcpy(to, (const uint8_t*)b->payload + offset, n);
	return n;
}
void sys_check_timeouts(void) {}
void lwip_init(void) {}
struct netif* netif_add(struct netif* n, const ip4_addr_t*, const ip4_addr_t*, const ip4_addr_t*, void*, netif_init_fn, netif_input_fn) { return n; }
void netif_set_default(struct netif*) {}
void netif_set_up(struct netif*) {}
err_t ethernet_input(struct pbuf*, struct netif*) { return ERR_OK; }

// ----------------------------------------------------------------
namespace fw
{
	static int64_t ticks;
	static int stopTicks;					// so lange läuft der DMA-Stepgen nach der Freigabe noch

	static void stepgen(int joint, const char* step, const char* direction)
	{
		newModuleConfig();
		module["Joint Number"] = joint;
		module["Step Pin"] = step;
		module["Direction Pin"] = direction;
		createStepgen();
	}
	static void digitalPin(const char* pin, const char* mode, int bit)
	{
		newModuleConfig();
		module["Pin"] = pin;
		module["Mode"] = mode;
		module["Data Bit"] = bit;
		createDigitalPin();
	}

	void powerOff(void)
	{
		for (GPIO_Type& gpio : fakeGpio) gpio.change(0U);
		pcbs.clear();
	}

	void boot(const Start& start)
	{
		for (uint32_t i = 0; i < sizeof(rxData.rxBuffer); i++) rxData.rxBuffer[i] = 0;
		for (uint32_t i = 0; i < sizeof(txData.txBuffer); i++) txData.txBuffer[i] = 0;
		ticks = 0;
		stopTicks = 0;

		comms = new RemoraComms();
		baseThread = new pruThread(GPT1, GPT1_IRQn, base_freq);
		servoThread = new pruThread(GPT2, GPT2_IRQn, servo_freq);
		servoThread->registerModule(comms);
		stepgen(0, "P1_16", "P1_17");
		stepgen(1, "P1_18", "P1_19");
		stepgen(2, "P1_20", "P1_21");
		digitalPin("P2_1", "Output", 0);
		digitalPin("P2_2", "Output", 15);
		digitalPin("P4_1", "Input", 3);
		digitalPin("P4_2", "Input", 31);
		udpServer_init();

		if (start.lockReason != LOCK_NONE) comms->lock((lockReason_t)start.lockReason, start.lockModule);
		comms->setBootId(start.bootId);
		comms->setResetCause(start.resetCause);
		comms->setLateFills(start.lateFills);
	}

	void setupDone(void) { comms->start(); }

	void tick(void)
	{
		if ((ticks++ % TICKS_PER_MS) == 0)
		{
			servoThread->run();
		}
		baseThread->run();

		// An der Maschine läuft statt des Software-Stepgens der DMA-Stepgen. main() meldet seinen Lauf an RemoraComms, bis er
		// nach dem Ende einer Freigabe steht (ST_RUNNING, ST_RESET). Hier dauert das 2 ms.
		if (comms->getStatus())
		{
			if (stopTicks == 0) comms->setStepDmaStopped(false);
			stopTicks = 2 * TICKS_PER_MS;
		}
		else if ((stopTicks > 0) && (--stopTicks == 0))
		{
			comms->setStepDmaStopped(true);
		}
	}

	std::vector<uint8_t> receive(const std::vector<uint8_t>& packet)
	{
		answer.clear();
		for (udp_pcb* p : pcbs)
		{
			if (p->local_port != 27181) continue;
			pbuf* b = pbuf_alloc(PBUF_TRANSPORT, (u16_t)packet.size(), PBUF_RAM);
			memcpy(b->payload, packet.data(), packet.size());
			ip_addr_t from = {0x0B0A0A0A};
			p->recv(p->recv_arg, p, b, &from, 27181);
		}
		if (openPbufs != 0) abort();		// Leck oder doppelte Freigabe
		return answer;
	}
}
