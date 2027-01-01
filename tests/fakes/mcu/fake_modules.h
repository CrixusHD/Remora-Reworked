// Attrappen für die Module mit eigener Hardware (QDC, Handrad): Die meisten SDK-Aufrufe tun nichts, ENC_Init()
// merkt sich die Kanäle und XBARA_SetSignalsConnection() zählt die verschalteten Pins. So lassen sich die
// create...()-Funktionen am PC ausführen. Der Timer der Spindel-PWM ist nachgebildet (fake_timer.h).
#pragma once
#include "fake_mcu.h"
#include "fake_timer.h"

// ---------------------------------------------------------------- Pins und Interrupts
enum { kGPIO_IntRisingEdge = 100 };
inline void GPIO_PortEnableInterrupts(GPIO_Type*, uint32_t) {}
inline void GPIO_PortDisableInterrupts(GPIO_Type*, uint32_t) {}
inline uint32_t GPIO_PortGetInterruptFlags(GPIO_Type*) { return 0; }
inline void GPIO_PortClearInterruptFlags(GPIO_Type*, uint32_t) {}
#ifndef __DMB
#define __DMB() ((void)0)
#endif

enum {
	IOMUXC_GPIO_EMC_13_XBAR1_IN25, IOMUXC_GPIO_EMC_14_XBAR1_INOUT19, IOMUXC_GPIO_EMC_35_XBAR1_INOUT18, IOMUXC_GPIO_EMC_00_XBAR1_IN02,
	IOMUXC_GPIO_EMC_37_XBAR1_IN23, IOMUXC_GPIO_EMC_15_XBAR1_IN20, IOMUXC_GPIO_SD_B0_04_XBAR1_INOUT08, IOMUXC_GPIO_SD_B0_05_XBAR1_INOUT09,
	IOMUXC_GPIO_EMC_36_XBAR1_IN22, IOMUXC_GPIO_EMC_16_XBAR1_IN21, IOMUXC_GPIO_B0_00_TMR1_TIMER0
};
inline void IOMUXC_SetPinMux(int, uint32_t) {}
inline void IOMUXC_SetPinConfig(int, uint32_t) {}

// ---------------------------------------------------------------- QDC
struct enc_config_t { uint16_t filterSamplePeriod, filterCount; };
inline uint32_t fakeEncoders;									// ein Bit je angelegtem QDC-Kanal
inline void ENC_GetDefaultConfig(enc_config_t* c) { *c = {}; }
inline void ENC_Init(ENC_Type* base, const enc_config_t*)
{
	fakeEncoders |= (base == ENC1) ? 1U : (base == ENC2) ? 2U : (base == ENC3) ? 4U : 8U;
}
inline void ENC_DoSoftwareLoadInitialPositionValue(ENC_Type*) {}
inline uint32_t ENC_GetPositionValue(ENC_Type*) { return 0; }

inline int fakeXbarPins;										// verschaltete Pins
inline void XBARA_Init(XBARA_Type*) {}
inline void XBARA_SetSignalsConnection(XBARA_Type*, xbar_input_signal_t, xbar_output_signal_t) { fakeXbarPins++; }

// ---------------------------------------------------------------- Handrad
struct lpuart_config_t { uint32_t baudRate_Bps; bool enableTx, enableRx; };
struct edma_handle_t {};
struct lpuart_edma_handle_t {};
struct lpuart_transfer_t { uint8_t* data; size_t dataSize; };
enum {												// Werte wie in fsl_lpuart.h
	kLPUART_RxOverrunFlag = LPUART_STAT_OR_MASK, kLPUART_NoiseErrorFlag = LPUART_STAT_NF_MASK, kLPUART_FramingErrorFlag = LPUART_STAT_FE_MASK,
	kLPUART_ParityErrorFlag = LPUART_STAT_PF_MASK, kLPUART_RxFifoEmptyFlag = LPUART_FIFO_RXEMPT_MASK >> 16
};

#define FSL_FEATURE_LPUART_FIFO_SIZEn(x) (4)			// wie in MIMXRT1052_features.h

// Empfänger des LPUART: 4 Bytes FIFO. Kommt ein weiteres, geht es verloren, und bis zum Löschen des Überlauf-Flags wird nichts mehr
// empfangen (fsl_lpuart.c, LPUART_TransferHandleIRQ(): "otherwise the RX does not work").
struct FakeLpuart
{
	uint32_t fifo[FSL_FEATURE_LPUART_FIFO_SIZEn()], count = 0, stat = 0;

	void receive(uint8_t byte, uint32_t errors = 0U)		// errors: LPUART_DATA_FRETSC_MASK, LPUART_DATA_NOISY_MASK
	{
		if ((stat & kLPUART_RxOverrunFlag) != 0U) return;
		if (count == FSL_FEATURE_LPUART_FIFO_SIZEn()) { stat |= kLPUART_RxOverrunFlag; return; }
		fifo[count++] = byte | errors;
		if ((errors & LPUART_DATA_FRETSC_MASK) != 0U) stat |= kLPUART_FramingErrorFlag;
		if ((errors & LPUART_DATA_NOISY_MASK) != 0U) stat |= kLPUART_NoiseErrorFlag;
	}
	uint32_t read()
	{
		if (count == 0U) return LPUART_DATA_RXEMPT_MASK;
		const uint32_t word = fifo[0];
		for (uint32_t i = 1; i < count; i++) fifo[i - 1] = fifo[i];
		count--;
		return word;
	}
};
inline FakeLpuart fakeLpuart;
inline int fakeLpuartSends;							// Pakete an die Anzeige
struct LPUART_Type { HookedReg DATA; };
inline LPUART_Type fakeLpuartRegs = {{[]() -> uint32_t { return fakeLpuart.read(); }, [](uint32_t) {}}};
#undef LPUART5
#define LPUART5 (&fakeLpuartRegs)
inline void LPUART_GetDefaultConfig(lpuart_config_t*) {}
inline void LPUART_Init(LPUART_Type*, const lpuart_config_t*, uint32_t) {}
inline uint32_t LPUART_GetStatusFlags(LPUART_Type*) { return fakeLpuart.stat | (fakeLpuart.count == 0U ? kLPUART_RxFifoEmptyFlag : 0U); }
inline void LPUART_ClearStatusFlags(LPUART_Type*, uint32_t mask) { fakeLpuart.stat &= ~mask; }
inline void LPUART_ReadBlocking(LPUART_Type*, uint8_t* data, size_t n) { while (n-- > 0U) *data++ = (uint8_t)fakeLpuart.read(); }
inline void LPUART_SendEDMA(LPUART_Type*, lpuart_edma_handle_t*, lpuart_transfer_t*) { fakeLpuartSends++; }
inline void DMAMUX_SetSource(DMAMUX_Type*, uint32_t, uint32_t) {}
inline void EDMA_CreateHandle(edma_handle_t*, DMA_Type*, uint32_t) {}
template <typename Callback>
inline void LPUART_TransferCreateHandleEDMA(LPUART_Type*, lpuart_edma_handle_t*, Callback, void*, edma_handle_t*, edma_handle_t*) {}
