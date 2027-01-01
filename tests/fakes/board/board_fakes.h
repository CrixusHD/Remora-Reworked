// Attrappen für ethernet.cpp, linkMonitor.cpp und tftpserver.cpp: PHY, MAC und die SDK-Aufrufe aus initEthernet(). Der
// PHY-Treiber (fsl_phylan8720a.c) ist echt, nachgebildet sind die Register des LAN8720A und die Wartezeit am MDIO-Bus.
#pragma once
#include <cassert>
#include <deque>
#include "fake_mcu.h"
#include "lwip/netif.h"

#define MAKE_STATUS(group, code) ((group) * 100 + (code))
enum { kStatusGroup_PHY = 41 };
#include "../../../Remora-RT1052-cpp/mdio/fsl_mdio.h"
#include "../../../Remora-RT1052-cpp/phy/fsl_phy.h"

#define BOARD_ENET0_PHY_ADDRESS 0U

// ---------------------------------------------------------------- PHY
struct FakePhy
{
	static constexpr uint32_t ACCESS_US = 26;		// 64 Takte mit 2,5 MHz
	static constexpr uint32_t NEGOTIATION_MS = 1500;

	bool answers = true;
	bool statusBroken = false;						// nur das Statusregister ist unlesbar, die Kennung stimmt
	bool finishes = true;							// der MAC meldet das Ende eines Zugriffs
	int accesses = 0, resets = 0;
	std::deque<uint32_t> disturbed;					// diese Werte liefern die nächsten Lesezugriffe

	static uint32_t nowMs() { return (uint32_t)(fakeCycles / (FAKE_CPU_HZ / 1000U)); }

	// Gegenstelle mit dieser Geschwindigkeit: erst handelt der PHY neu aus. 0 = Kabel ab
	void plug(uint32_t speed, bool fullDuplex = true) { mbit = speed; full = fullDuplex; lost(); }
	// Unterbrechung, zu kurz für neues Aushandeln
	void glitch() { latchedDown = true; }
	bool linkUp() const { return answers && (mbit != 0U) && ((int32_t)(nowMs() - readyMs) >= 0); }

	uint32_t read(uint32_t reg)
	{
		access();
		if (!disturbed.empty()) { const uint32_t v = disturbed.front(); disturbed.pop_front(); return v; }
		if (!answers) return 0xFFFFU;				// der Widerstand am Bus zieht hoch
		switch (reg)
		{
			case PHY_ID1_REG: return 0x0007U;
			case PHY_BASICSTATUS_REG:
			{
				if (statusBroken) return 0xFFFFU;
				const bool up = linkUp() && !latchedDown;	// das Bit hält einen Verlust bis zum Lesen fest
				latchedDown = false;
				return 0x7809U | (linkUp() ? PHY_BSTATUS_AUTONEGCOMP_MASK : 0U) | (up ? PHY_BSTATUS_LINKSTATUS_MASK : 0U);
			}
			case 0x1FU: return linkUp() ? (0x1000U | ((mbit == 100U) ? 0x08U : 0x04U) | (full ? 0x10U : 0U)) : 0U;
			default: return 0U;
		}
	}
	void write(uint32_t reg, uint32_t value)
	{
		access();
		if (answers && (reg == PHY_BASICCONTROL_REG))
		{
			if (value & PHY_BCTL_RESET_MASK) { resets++; lost(); }
			if (value & PHY_BCTL_RESTART_AUTONEG_MASK) lost();
		}
	}

  private:
	uint32_t mbit = 0, readyMs = 0;
	bool full = true, latchedDown = false;
	void lost() { latchedDown = true; readyMs = nowMs() + NEGOTIATION_MS; }
	void access() { accesses++; fakeAdvance((FAKE_CPU_HZ / 1000000U) * ACCESS_US); }
};
inline FakePhy fakePhy;
inline void fakeMdioInit(mdio_handle_t*) {}
// wie fsl_enet_mdio.c ohne MDIO_TIMEOUT_COUNT: dort endet das Warten nie
inline void fakeMdioEndless() { if (!fakePhy.finishes) { fprintf(stderr, "  FEHLER der MDIO-Treiber wartet endlos\n"); exit(1); } }
inline status_t fakeMdioWrite(mdio_handle_t*, uint32_t, uint32_t reg, uint32_t v) { fakeMdioEndless(); fakePhy.write(reg, v); return kStatus_Success; }
inline status_t fakeMdioRead(mdio_handle_t*, uint32_t, uint32_t reg, uint32_t* v) { fakeMdioEndless(); *v = fakePhy.read(reg); return kStatus_Success; }
static const mdio_operations_t enet_ops = {fakeMdioInit, fakeMdioWrite, fakeMdioRead, nullptr, nullptr};

// die Register des MAC für MDIO
typedef enum { kENET_MiiWriteValidFrame = 1U } enet_mii_write_t;
typedef enum { kENET_MiiReadValidFrame = 2U } enet_mii_read_t;
inline bool fakeMdioDone;
inline uint32_t fakeMdioData;
inline void ENET_ClearInterruptStatus(ENET_Type*, uint32_t mask) { if (mask & ENET_EIR_MII_MASK) fakeMdioDone = false; }
inline uint32_t ENET_GetInterruptStatus(ENET_Type*) { if (!fakeMdioDone) fakeAdvance(20); return fakeMdioDone ? ENET_EIR_MII_MASK : 0U; }
inline void ENET_StartSMIWrite(ENET_Type*, uint32_t, uint32_t reg, enet_mii_write_t, uint32_t v) { if (fakePhy.finishes) { fakePhy.write(reg, v); fakeMdioDone = true; } }
inline void ENET_StartSMIRead(ENET_Type*, uint32_t, uint32_t reg, enet_mii_read_t) { if (fakePhy.finishes) { fakeMdioData = fakePhy.read(reg); fakeMdioDone = true; } }
inline uint32_t ENET_ReadSMIData(ENET_Type*) { return fakeMdioData; }
#include "../../../Remora-RT1052-cpp/phy/fsl_phylan8720a.c"

// ---------------------------------------------------------------- MAC und lwIP-Port
typedef enum { kENET_MiiSpeed10M = 0U, kENET_MiiSpeed100M = 1U } enet_mii_speed_t;
typedef enum { kENET_MiiHalfDuplex = 0U, kENET_MiiFullDuplex } enet_mii_duplex_t;
struct FakeEnet { int speed = -1, duplex = -1, sets = 0, setsWhileUp = 0; const struct netif* user = nullptr; };
inline FakeEnet fakeEnet;
inline void ENET_SetMII(ENET_Type* mac, enet_mii_speed_t speed, enet_mii_duplex_t duplex)
{
	FakeEnet* const base = (FakeEnet*)mac;				// die Adresse, die der Port in mdioHandle ablegt
	assert(base == &fakeEnet);
	base->speed = speed; base->duplex = duplex; base->sets++;
	if ((base->user != nullptr) && netif_is_link_up(base->user)) base->setsWhileUp++;
}
inline void netif_set_link_up(struct netif* n) { netif_set_flags(n, NETIF_FLAG_LINK_UP); }
inline void netif_set_link_down(struct netif* n) { netif_clear_flags(n, NETIF_FLAG_LINK_UP); }

struct ethernetif_config_t { phy_handle_t* phyHandle; uint8_t macAddress[6]; };
struct FakePort { bool waits = false, halts = false; };		// der Start wartet auf den Link, steht in sys_assert()
inline FakePort fakePort;
// wie ethernetif_init() und ethernetif_phy_init() in lwip/port/enet_ethernetif.c
inline err_t ethernetif0_init(struct netif* n)
{
	const ethernetif_config_t* config = (const ethernetif_config_t*)n->state;
	phy_handle_t* phy = config->phyHandle;
	phy_config_t phyConfig = {};
	phyConfig.phyAddr = phy->phyAddr;
	phyConfig.autoNeg = true;
	phy->mdioHandle->resource.base = &fakeEnet;
	fakeEnet.user = n;
	netif_set_flags(n, NETIF_FLAG_LINK_UP);

	bool link = false, autonego = false;
	phy_speed_t speed = kPHY_Speed10M;
	phy_duplex_t duplex = kPHY_HalfDuplex;
	if (PHY_Init(phy, &phyConfig) != kStatus_Success) { fakePort.halts = true; return ERR_IF; }
	PHY_GetAutoNegotiationStatus(phy, &autonego);
	PHY_GetLinkStatus(phy, &link);
	if (!autonego || !link) { fakePort.waits = true; return ERR_IF; }
	PHY_GetLinkSpeedDuplex(phy, &speed, &duplex);
	fakeEnet.speed = speed; fakeEnet.duplex = duplex;
	return ERR_OK;
}
inline void ethernetif_input(struct netif*) {}

struct clock_enet_pll_config_t { bool enableClkOutput, enableClkOutput25M; uint8_t loopDivider; };
enum { kIOMUXC_GPR_ENET1TxClkOutputDir = 0 };
#define IOMUXC_GPR 0
inline void CLOCK_InitEnetPll(const clock_enet_pll_config_t*) {}
inline void IOMUXC_EnableMode(int, int, bool) {}
inline int SILICONID_ConvertToMacAddr(uint8_t (*)[6]) { return 0; }
inline int fakeResets;
inline void NVIC_SystemReset(void) { fakeResets++; }
