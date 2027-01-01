#include "linkMonitor.h"

#include <cstdio>

#include "fsl_enet.h"
#include "fsl_enet_mdio.h"

// as in fsl_phylan8720a.c
#define PHY_LAN8720A_ID1		0x0007U
#define PHY_LAN8720A_STATUS_REG	0x1FU
#define PHY_LAN8720A_SPEED_MASK	0x001CU

// Reads of ENET_EIR until a transfer counts as failed. A transfer takes ~26 us = 15600 CPU clocks, so this is long enough
// even with one clock per read. In practice it is below 1 ms: the HAL component gives up after 3 ms without a reply.
#define MDIO_WAIT_READS			20000U


// MDIO access like enet_ops, but that one waits without a limit: if the MAC did not finish a transfer the start would hang
// before the watchdog runs.
static status_t mdioWait(ENET_Type* base)
{
	for (uint32_t i = 0; i < MDIO_WAIT_READS; i++)
	{
		if ((ENET_GetInterruptStatus(base) & ENET_EIR_MII_MASK) != 0U)
		{
			ENET_ClearInterruptStatus(base, ENET_EIR_MII_MASK);
			return kStatus_Success;
		}
	}
	return kStatus_PHY_SMIVisitTimeout;
}


static status_t mdioWrite(mdio_handle_t* handle, uint32_t phyAddr, uint32_t reg, uint32_t data)
{
	ENET_Type* base = (ENET_Type*)handle->resource.base;
	ENET_ClearInterruptStatus(base, ENET_EIR_MII_MASK);
	ENET_StartSMIWrite(base, phyAddr, reg, kENET_MiiWriteValidFrame, data);
	return mdioWait(base);
}


static status_t mdioRead(mdio_handle_t* handle, uint32_t phyAddr, uint32_t reg, uint32_t* data)
{
	ENET_Type* base = (ENET_Type*)handle->resource.base;
	ENET_ClearInterruptStatus(base, ENET_EIR_MII_MASK);
	ENET_StartSMIRead(base, phyAddr, reg, kENET_MiiReadValidFrame);
	const status_t result = mdioWait(base);
	if (result == kStatus_Success)
	{
		*data = ENET_ReadSMIData(base);
	}
	return result;
}


static void mdioInit(mdio_handle_t* handle)
{
	enet_ops.mdioInit(handle);
}

const mdio_operations_t linkMdioOps = {
	.mdioInit = mdioInit,
	.mdioWrite = mdioWrite,
	.mdioRead = mdioRead,
	.mdioWriteExt = nullptr,
	.mdioReadExt = nullptr
};


static status_t startInit(phy_handle_t*, const phy_config_t*) { return kStatus_Success; }
static status_t startStatus(phy_handle_t*, bool* status) { *status = true; return kStatus_Success; }
static status_t startSpeedDuplex(phy_handle_t*, phy_speed_t* speed, phy_duplex_t* duplex)
{
	*speed = kPHY_Speed100M;
	*duplex = kPHY_FullDuplex;
	return kStatus_Success;
}

const phy_operations_t linkStartOps = {
	.phyInit = startInit,
	.phyWrite = nullptr,
	.phyRead = nullptr,
	.getAutoNegoStatus = startStatus,
	.getLinkStatus = startStatus,
	.getLinkSpeedDuplex = startSpeedDuplex,
	.setLinkSpeedDuplex = nullptr,
	.enableLoopback = nullptr
};


// Strict, unlike PHY_GetLinkSpeedDuplex(): that one takes any unknown value for 10 Mbit/s half duplex.
static bool decodeSpeed(uint32_t value, linkState_t* state)
{
	switch (value & PHY_LAN8720A_SPEED_MASK)
	{
		case 0x04U: *state = {true, kPHY_Speed10M, kPHY_HalfDuplex}; return true;
		case 0x08U: *state = {true, kPHY_Speed100M, kPHY_HalfDuplex}; return true;
		case 0x14U: *state = {true, kPHY_Speed10M, kPHY_FullDuplex}; return true;
		case 0x18U: *state = {true, kPHY_Speed100M, kPHY_FullDuplex}; return true;
		default: return false;
	}
}


static bool same(const linkState_t& a, const linkState_t& b)
{
	return (a.up == b.up) && (!a.up || ((a.speed == b.speed) && (a.duplex == b.duplex)));
}


void LinkMonitor::begin(uint32_t now)
{
	this->answerSinceMs = now;
	this->lastPollMs = now;
	this->setupPhy(now);
}


void LinkMonitor::poll(uint32_t now, bool busy)
{
	if (this->readSpeed)
	{
		this->readSpeed = false;
		uint32_t value = 0;
		linkState_t state = {};
		if ((PHY_Read(this->phy, PHY_LAN8720A_STATUS_REG, &value) == kStatus_Success) && decodeSpeed(value, &state))
		{
			this->seen(state);
		}
		else
		{
			this->last = this->applied;			// two valid polls in a row are needed again
		}
		return;
	}

	if ((uint32_t)(now - this->lastPollMs) < LINK_POLL_MS)
	{
		return;
	}
	this->lastPollMs = now;

	// A PHY that was gone may have lost its setup. It is never reset while the board is in use: the MDIO bus alone may be
	// disturbed and the packets still arrive.
	const bool lost = !this->answering && ((uint32_t)(now - this->answerSinceMs) >= LINK_PHY_LOST_MS) &&
					  ((uint32_t)(now - this->lastSetupMs) >= LINK_PHY_LOST_MS);
	if (!busy && (!this->phySetUp || lost))
	{
		this->setupPhy(now);
		return;
	}

	// Without a PHY all bits read the same. The link bit latches a loss until it is read: a loss between two polls shows
	// once and changes nothing if the link is back with the same values.
	uint32_t status = 0;
	const bool valid = (PHY_Read(this->phy, PHY_BASICSTATUS_REG, &status) == kStatus_Success) &&
					   ((status & 0xFFFFU) != 0xFFFFU) && ((status & 0xFFFFU) != 0U);
	this->answered(valid, now);
	if (!valid)
	{
		this->last = this->applied;
		return;									// the traffic shows whether the link still works
	}

	if (((status & PHY_BSTATUS_LINKSTATUS_MASK) != 0U) && ((status & PHY_BSTATUS_AUTONEGCOMP_MASK) != 0U))
	{
		this->readSpeed = true;
	}
	else
	{
		this->seen(linkState_t{});
	}
}


// The ID is read here first, because PHY_Init() repeats a wrong one 1000 times.
void LinkMonitor::setupPhy(uint32_t now)
{
	const phy_config_t config = {
		.phyAddr = this->phy->phyAddr,
		.speed = kPHY_Speed100M,				// not used with autoNeg
		.duplex = kPHY_FullDuplex,
		.autoNeg = true,
		.enableEEE = false
	};

	uint32_t id = 0;
	bool ok = (PHY_Read(this->phy, PHY_ID1_REG, &id) == kStatus_Success) && (id == PHY_LAN8720A_ID1);
	if (ok)
	{
		if (this->applied.up)
		{
			netif_set_link_down(this->netif);		// PHY_Init() resets the PHY, the link is gone at once
			this->applied = linkState_t{};
		}
		this->last = linkState_t{};
		ok = (PHY_Init(this->phy, &config) == kStatus_Success);
	}
	this->phySetUp = ok;
	this->lastSetupMs = now;
	if (!ok)
	{
		this->answered(false, now);
	}
}


void LinkMonitor::answered(bool valid, uint32_t now)
{
	if (valid != this->answering)
	{
		this->answering = valid;
		this->answerSinceMs = now;
	}
}


void LinkMonitor::seen(const linkState_t& state)
{
	const bool confirmed = same(state, this->last);
	this->last = state;
	if (confirmed && !same(state, this->applied))
	{
		this->apply(state);
	}
}


void LinkMonitor::apply(const linkState_t& state)
{
	if (this->applied.up)
	{
		// Also if only speed or duplex changed: the MAC is set at least LINK_POLL_MS later. lwIP sends nothing on a link that
		// is down, and a full TX ring is out long before (3 frames take < 4 ms at 10 Mbit/s).
		netif_set_link_down(this->netif);
		this->applied = linkState_t{};
		return;
	}

	ENET_SetMII((ENET_Type*)this->phy->mdioHandle->resource.base, (enet_mii_speed_t)state.speed, (enet_mii_duplex_t)state.duplex);
	netif_set_link_up(this->netif);
	this->applied = state;
	printf("Ethernet link: %s Mbit/s, %s duplex\n", (state.speed == kPHY_Speed10M) ? "10" : "100",
			(state.duplex == kPHY_FullDuplex) ? "full" : "half");
}


bool LinkMonitor::phyDead(uint32_t now) const
{
	return !this->answering && ((uint32_t)(now - this->answerSinceMs) >= LINK_PHY_DEAD_MS);
}


bool LinkMonitor::phyStable(uint32_t now) const
{
	return this->answering && ((uint32_t)(now - this->answerSinceMs) >= LINK_PHY_STABLE_MS);
}
