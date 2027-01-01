#ifndef LINKMONITOR_H
#define LINKMONITOR_H

#include "lwip/netif.h"
#include "fsl_phy.h"

/*
 * Ethernet link in the main loop (review B-9). The lwIP port reads speed and duplex only once at the start, waits there for
 * the link and halts if the PHY does not answer. Here nothing waits: the PHY is set up and asked every LINK_POLL_MS, the MAC
 * and lwIP follow a change.
 *
 * Time in the main loop: a register access takes 64 MDC clocks at 2.5 MHz = ~26 us. There is one per pass, two passes per
 * LINK_POLL_MS. That is short against the reply timeout of the HAL component (250 us), COMMS_TIMEOUT_MS and
 * MAIN_LOOP_TIMEOUT_MS. The setup of the PHY takes four accesses (at most 1000 = ~26 ms if the PHY stops answering in
 * between) and never runs while the board is in use. If the MAC does not finish an access, it ends after less than 1 ms.
 *
 * A change counts when two polls in a row see the same: a disturbed MDIO access must not end a release. The stop after a
 * lost link does not depend on this, no packets end the release after COMMS_TIMEOUT_MS (rounded up to servo periods).
 */

#define LINK_POLL_MS			100U
#define LINK_PHY_LOST_MS		500U		// no answer for this time -> set the PHY up again (also the time between two), a single disturbed access must not reset it
#define LINK_PHY_DEAD_MS		10000U		// no answer from the PHY for this time -> restart, also the shortest time between two
#define LINK_PHY_STABLE_MS		60000U		// the PHY answered for this time -> the restarts count from 0 again

struct linkState_t
{
	bool			up;
	phy_speed_t		speed;
	phy_duplex_t	duplex;
};

class LinkMonitor
{
	private:

		struct netif*	netif;
		phy_handle_t*	phy;

		linkState_t	applied = {};			// what the MAC and lwIP are set to
		linkState_t	last = {};				// last poll
		bool		readSpeed = false;		// the link is up, the second register is read in the next pass
		bool		answering = false;		// the last status was valid, a setup alone does not count
		bool		phySetUp = false;		// false: PHY_Init() is due as soon as the board is not in use
		uint32_t	answerSinceMs = 0;		// since when answering has its value
		uint32_t	lastPollMs = 0;
		uint32_t	lastSetupMs = 0;

		void setupPhy(uint32_t now);
		void answered(bool valid, uint32_t now);
		void seen(const linkState_t& state);
		void apply(const linkState_t& state);

	public:

		// after netif_add(), the link starts as down
		LinkMonitor(struct netif* netif_, phy_handle_t* phy_) : netif(netif_), phy(phy_) {}

		// The first poll. Afterwards call poll() in every main loop pass. busy: the board is in use, the PHY is only read.
		void begin(uint32_t now);
		void poll(uint32_t now, bool busy);

		bool phyDead(uint32_t now) const;		// no answer for LINK_PHY_DEAD_MS
		bool phyStable(uint32_t now) const;		// answers for LINK_PHY_STABLE_MS
};

// Handle for ethernetif0_init(): reports a link with 100 Mbit/s full duplex at once and does not touch the PHY, so the lwIP
// port neither waits nor halts. The LinkMonitor sets the MAC to the real values before lwIP uses the link.
extern const phy_operations_t linkStartOps;

// MDIO access with a time limit, instead of enet_ops
extern const mdio_operations_t linkMdioOps;

#endif
