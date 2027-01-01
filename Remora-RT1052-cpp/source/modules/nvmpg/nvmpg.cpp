#include "nvmpg.h"
#include "../../config/moduleConfig.h"

#include <stdio.h>

/***********************************************************************
                MODULE CONFIGURATION AND CREATION FROM JSON
************************************************************************/

lockReason_t createNVMPG()
{
    const char* comment = module["Comment"];
    if (comment != nullptr)
    {
        printf("\n%s\n", comment);
    }

    ModuleConfig config(module);
    config.claimNvmpg();			// one LPUART, its pins are never free for other modules (ConfigClaims)
    if (!config.accept())
    {
        return config.reason();
    }

    ptrNVMPGInputs = &txData.NVMPGinputs;
    MPG = new NVMPG(*ptrMpgData, *ptrNVMPGInputs);
    servoThread->registerModule(MPG);
    return LOCK_NONE;
}

/***********************************************************************
                METHOD DEFINITIONS
************************************************************************/

NVMPG::NVMPG(volatile mpgData_t &ptrMpgData, volatile uint16_t &ptrData) :
	ptrMpgData(&ptrMpgData),
	ptrData(&ptrData)
{
	printf("Creating NVMPG module\n");

    LPUART_GetDefaultConfig(&lpuartConfig);
    lpuartConfig.baudRate_Bps = 115200;
    lpuartConfig.enableTx     = true;
    lpuartConfig.enableRx     = true;

    LPUART_Init(NVMPG_LPUART, &lpuartConfig, LPUART_CLK_FREQ);

    /* Init DMAMUX */
    DMAMUX_Init(LPUART_DMAMUX_BASEADDR);

    /* Set channel for LPUART */
    DMAMUX_SetSource(LPUART_DMAMUX_BASEADDR, LPUART_TX_DMA_CHANNEL, LPUART_TX_DMA_REQUEST);
    DMAMUX_SetSource(LPUART_DMAMUX_BASEADDR, LPUART_RX_DMA_CHANNEL, LPUART_RX_DMA_REQUEST);
    DMAMUX_EnableChannel(LPUART_DMAMUX_BASEADDR, LPUART_TX_DMA_CHANNEL);
    DMAMUX_EnableChannel(LPUART_DMAMUX_BASEADDR, LPUART_RX_DMA_CHANNEL);

    /* Init the EDMA module */
    EDMA_GetDefaultConfig(&config);
    EDMA_Init(LPUART_DMA_BASEADDR, &config);
    EDMA_CreateHandle(&g_lpuartTxEdmaHandle, LPUART_DMA_BASEADDR, LPUART_TX_DMA_CHANNEL);
    EDMA_CreateHandle(&g_lpuartRxEdmaHandle, LPUART_DMA_BASEADDR, LPUART_RX_DMA_CHANNEL);

    // EDMA_CreateHandle() enables the channel interrupts with the reset priority 0, i.e. above the DMA stepgen fill:
    // the MPG display is not time critical (review M1, priorities: createThreads.h)
    NVIC_SetPriority((IRQn_Type)(DMA0_DMA16_IRQn + LPUART_TX_DMA_CHANNEL), 4);
    NVIC_SetPriority((IRQn_Type)(DMA0_DMA16_IRQn + LPUART_RX_DMA_CHANNEL), 4);

    /* Create LPUART DMA handle. */
    LPUART_TransferCreateHandleEDMA(NVMPG_LPUART, &g_lpuartEdmaHandle, LPUART_UserCallback, NULL, &g_lpuartTxEdmaHandle, &g_lpuartRxEdmaHandle);

	sendXfer.data     		= this->txData;
	sendXfer.dataSize 		= sizeof(txData) - 1;
}


// One byte per event: the button number is in the low nibble (#2 ... #15 become bit 0 ... 13 of NVMPGinputs), 0x0_ is
// button down (logical 1), 0x8_ is button up (logical 0). Anything else (corrupted byte) is ignored and changes no button.
void NVMPG::readButtons()
{
	// Several events of one button can be in the FIFO: a change is always visible for one period, the final state follows in
	// the next one. Otherwise LinuxCNC would miss a press if button up is already behind it.
	uint16_t changed = *(this->ptrData) ^ this->buttons;

	for (int n = 0; n < NVMPG_RX_FIFO_SIZE; n++)
	{
		if ((LPUART_GetStatusFlags(NVMPG_LPUART) & (uint32_t)kLPUART_RxFifoEmptyFlag) != 0U)
		{
			break;
		}

		// read DATA directly: only here the error flags belong to this byte
		const uint32_t word = NVMPG_LPUART->DATA;
		const int button = (int)(word & 0x0fU) - 2;

		if ((word & LPUART_DATA_FRETSC_MASK) != 0U)
		{
			this->buttons = 0;			// cable, wrong level: the lost byte could have been a button up
			changed = 0;				// unlike an overrun: what came just before on a disturbed line does not count either (D-20)
		}
		else if ((button >= 0) && ((word & 0x70U) == 0U))
		{
			const uint16_t mask = (uint16_t)(1U << button);

			if ((word & 0x80U) != 0U)
			{
				this->buttons &= (uint16_t)~mask;
			}
			else
			{
				this->buttons |= mask;
			}
		}
		changed |= *(this->ptrData) ^ this->buttons;
	}

	// The LPUART receives nothing more until the overrun flag is cleared
	const uint32_t errors = LPUART_GetStatusFlags(NVMPG_LPUART) & ((uint32_t)kLPUART_RxOverrunFlag | (uint32_t)kLPUART_NoiseErrorFlag |
			(uint32_t)kLPUART_FramingErrorFlag | (uint32_t)kLPUART_ParityErrorFlag);
	if (errors != 0U)
	{
		if ((errors & (uint32_t)kLPUART_RxOverrunFlag) != 0U)
		{
			this->buttons = 0;			// bytes behind those in the FIFO are lost, a button up could be one of them
			changed |= *(this->ptrData);
		}
		LPUART_ClearStatusFlags(NVMPG_LPUART, errors);
	}

	*(this->ptrData) ^= changed;
}


void NVMPG::update()
{
	this->readButtons();

	if (this->payloadReceived)
	{
		// copy the data to txData buffer
		for (int i = 0; i < 53; i++)
		{
			this->txData[i] =  this->ptrMpgData->payload[i+4];
		}

	    LPUART_SendEDMA(NVMPG_LPUART, &g_lpuartEdmaHandle, &sendXfer);

	    this->payloadReceived = false;
	}
}


void NVMPG::slowUpdate()
{
	return;
}

void NVMPG::configure()
{
	// use standard module configure method to set payload flag
	this->payloadReceived = true;
}

void NVMPG::LPUART_UserCallback(LPUART_Type *base, lpuart_edma_handle_t *handle, status_t status, void *userData)
{

}


