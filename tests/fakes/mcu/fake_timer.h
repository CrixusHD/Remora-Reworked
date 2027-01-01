// Quad Timer der Spindel-PWM (TMR1), nachgebildet nach dem NXP-Handbuch RT1060 Rev. 3, Kapitel 54.4.5.14 und CTRL[LENGTH],
// und nach drivers/fsl_qtmr.*. Abgebildet ist nur, was die Firmware benutzt: aufwärts zählen, OUTMODE 4, LENGTH 1.
//   - OFLAG low: Vergleich mit COMP1 (setzt TCF1), OFLAG high: Vergleich mit COMP2 (setzt TCF2)
//   - verglichen wird nur auf Gleichheit: ein schon überholter Vergleichswert zählt erst nach dem Überlauf bei 0xFFFF
//   - nach einem Treffer: OFLAG wechselt, CNTR = LOAD, COMP1/COMP2 übernehmen CMPLD1/CMPLD2 laut CSCTRL[CL1/CL2]
//   - FORCE ist nur bei stehendem Timer erlaubt
// Nicht am Board gemessen: Wählt der echte Timer den Vergleichswert anders als nach OFLAG, zeigt das dieser Nachbau nicht.
#pragma once
#include "fake_mcu.h"

struct FakeTimerChannel
{
	enum Id { PLAIN, CTRL_ID, SCTRL_ID, CSCTRL_ID };
	template <Id ID> struct Reg
	{
		FakeTimerChannel* owner;
		uint16_t v = 0;
		operator uint16_t() const { owner->interrupt(); return v; }
		void operator=(uint16_t value)
		{
			owner->interrupt();
			if (ID == SCTRL_ID) owner->writeSctrl(value);
			else if (ID == CSCTRL_ID) owner->writeCsctrl(value);
			else v = value;
		}
		void operator|=(uint32_t bits) { *this = (uint16_t)((uint16_t)*this | bits); }
		void operator&=(uint32_t bits) { *this = (uint16_t)((uint16_t)*this & bits); }
	};

	Reg<PLAIN> COMP1{this}, COMP2{this}, LOAD{this}, CNTR{this}, CMPLD1{this}, CMPLD2{this};
	Reg<CTRL_ID> CTRL{this};
	Reg<SCTRL_ID> SCTRL{this};
	Reg<CSCTRL_ID> CSCTRL{this};

	bool	 oflag = false;
	int		 ticksPerAccess = 0;			// so lange dauert ein Interrupt vor jedem Registerzugriff; bei gesperrten Interrupts höchstens 1 Takt
	int		 forcedWhileRunning = 0;		// verboten: laut Handbuch "unpredictable results"
	int		 unknownMode = 0;				// läuft in einer Betriebsart, die hier nicht nachgebildet ist
	void	 (*onTick)(bool pin) = nullptr;	// Pegel am Pin während des vergangenen Takts, auch bei stehendem Timer

	bool running() const { return (CTRL.v & TMR_CTRL_CM_MASK) != 0U; }
	bool pin() const { return ((SCTRL.v & TMR_SCTRL_OEN_MASK) != 0U) && (oflag != ((SCTRL.v & TMR_SCTRL_OPS_MASK) != 0U)); }

	void advance(int ticks)
	{
		for (; ticks > 0; ticks--)
		{
			if (onTick != nullptr) onTick(pin());
			if (running()) count();
		}
	}

  private:

	void interrupt() { advance((fakeIrqLocked && (ticksPerAccess > 1)) ? 1 : ticksPerAccess); }		// gesperrt: nur der Zugriff selbst

	void count()
	{
		const uint16_t mode = TMR_CTRL_CM_MASK | TMR_CTRL_OUTMODE_MASK | TMR_CTRL_LENGTH_MASK | TMR_CTRL_ONCE_MASK | TMR_CTRL_DIR_MASK;
		if ((CTRL.v & mode) != (TMR_CTRL_CM(1) | TMR_CTRL_OUTMODE(4) | TMR_CTRL_LENGTH_MASK)) unknownMode++;

		if (CNTR.v != (oflag ? COMP2.v : COMP1.v))
		{
			CNTR.v++;						// 16 Bit, läuft über
			return;
		}
		const uint16_t hit = oflag ? 2U : 1U;			// Wert in CL1/CL2: laden nach Treffer auf COMP1 bzw. COMP2
		CSCTRL.v |= oflag ? TMR_CSCTRL_TCF2_MASK : TMR_CSCTRL_TCF1_MASK;
		if ((CSCTRL.v & TMR_CSCTRL_CL1_MASK) == TMR_CSCTRL_CL1(hit)) COMP1.v = CMPLD1.v;
		if ((CSCTRL.v & TMR_CSCTRL_CL2_MASK) == TMR_CSCTRL_CL2(hit)) COMP2.v = CMPLD2.v;
		oflag = !oflag;
		CNTR.v = LOAD.v;
	}

	void writeSctrl(uint16_t value)
	{
		if ((value & TMR_SCTRL_FORCE_MASK) != 0U)
		{
			if (running()) forcedWhileRunning++;
			oflag = (value & TMR_SCTRL_VAL_MASK) != 0U;
		}
		SCTRL.v = value & (uint16_t)~TMR_SCTRL_FORCE_MASK;			// FORCE liest sich immer als 0
	}

	void writeCsctrl(uint16_t value)								// TCF1 und TCF2: 0 schreiben löscht, 1 lässt sie stehen
	{
		const uint16_t flags = TMR_CSCTRL_TCF1_MASK | TMR_CSCTRL_TCF2_MASK;
		CSCTRL.v = (uint16_t)((value & ~flags) | (value & CSCTRL.v & flags));
	}
};

struct TMR_Type { FakeTimerChannel CHANNEL[4]; };
inline TMR_Type fakeTmr1;
#undef TMR1
#define TMR1 (&fakeTmr1)

// Werte und Ablauf wie in drivers/fsl_qtmr.*
typedef int qtmr_channel_selection_t;
struct qtmr_config_t { int primarySource; };
enum { kQTMR_Channel_0 };
enum { kQTMR_ClockDivide_2 = 9, kQTMR_ClockDivide_32 = 13 };
enum { kQTMR_LoadOnComp1 = 1, kQTMR_LoadOnComp2 = 2 };
enum { kQTMR_ToggleOnAltCompareReg = 4 };
enum { kQTMR_PriSrcRiseEdge = 1 };
inline void QTMR_GetDefaultConfig(qtmr_config_t* c) { c->primarySource = kQTMR_ClockDivide_2; }
inline void QTMR_Init(TMR_Type* base, int channel, const qtmr_config_t* c)
{
	base->CHANNEL[channel].CTRL = TMR_CTRL_PCS(c->primarySource);
	base->CHANNEL[channel].SCTRL = 0U;
	base->CHANNEL[channel].CSCTRL = 0U;
}
inline void QTMR_StartTimer(TMR_Type* base, int channel, int mode)
{
	base->CHANNEL[channel].CTRL = (uint16_t)((base->CHANNEL[channel].CTRL & ~TMR_CTRL_CM_MASK) | TMR_CTRL_CM(mode));
}
inline void QTMR_StopTimer(TMR_Type* base, int channel) { base->CHANNEL[channel].CTRL &= ~TMR_CTRL_CM_MASK; }
