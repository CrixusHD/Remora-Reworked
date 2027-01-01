// Attrappe für flexspi_nor_flash_ops.c: ein Flash-Modell mit nichtflüchtigem Statusregister hinter FLEXSPI_TransferBlocking().
#pragma once
#include "fake_mcu.h"

enum flexspi_port_t { kFLEXSPI_PortA1 };
enum flexspi_command_type_t { kFLEXSPI_Command, kFLEXSPI_Read, kFLEXSPI_Write };
struct flexspi_transfer_t
{
	uint32_t deviceAddress;
	flexspi_port_t port;
	flexspi_command_type_t cmdType;
	uint8_t seqIndex, SeqNumber;
	uint32_t* data;
	size_t dataSize;
};
struct flexspi_device_config_t { int unused; };
status_t FLEXSPI_TransferBlocking(FLEXSPI_Type* base, flexspi_transfer_t* xfer);
void FLEXSPI_SoftwareReset(FLEXSPI_Type* base);				// danach liest die CPU wieder Programm aus dem Flash
inline void FLEXSPI_UpdateLUT(FLEXSPI_Type*, uint32_t, const uint32_t*, uint32_t) {}
inline void __ISB(void) {}
inline void SCB_InvalidateDCache_by_Addr(volatile void*, int32_t) {}
inline void SCB_CleanInvalidateDCache(void) {}
