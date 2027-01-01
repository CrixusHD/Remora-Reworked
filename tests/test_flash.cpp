// flexspi_nor_flash_ops.c gegen ein Flash-Modell. B-13: das Statusregister wird nur geschrieben, wenn das Quad-Bit fehlt.
#include "../Remora-RT1052-cpp/source/flexspi_nor_flash_ops.c"
#include "check.h"
#include <initializer_list>

const uint32_t customLUT[CUSTOM_LUT_LENGTH] = {};
flexspi_device_config_t deviceconfig = {};

static struct
{
	uint8_t status = 0x40;
	bool writeEnabled = false;
	int statusReads = 0, statusWrites = 0;
	int failFrom = -1;						// ab diesem Lesen des Statusregisters schlägt die Übertragung fehl
	bool stuckBusy = false;
	bool xip = true;						// die CPU kann wieder Programm aus dem Flash lesen
	bool unlocked = false;					// Zugriff bei offenen Interrupts
} chip;

status_t FLEXSPI_TransferBlocking(FLEXSPI_Type*, flexspi_transfer_t* x)
{
	fakeAdvance(FAKE_CPU_HZ / 100000U);		// 10 us
	if (!fakeIrqLocked) chip.unlocked = true;
	chip.xip = false;
	switch (x->seqIndex)
	{
		case NOR_CMD_LUT_SEQ_IDX_READSTATUSREG:
			if ((chip.failFrom >= 0) && (chip.statusReads >= chip.failFrom)) { chip.statusReads++; return kStatus_Fail; }
			chip.statusReads++;
			*(uint8_t*)x->data = (uint8_t)(chip.status | (chip.stuckBusy ? 1U : 0U) | (chip.writeEnabled ? 2U : 0U));
			break;
		case NOR_CMD_LUT_SEQ_IDX_WRITEENABLE: chip.writeEnabled = true; break;
		case NOR_CMD_LUT_SEQ_IDX_WRITESTATUSREG:
			chip.statusWrites++;
			CHECK(chip.writeEnabled && (x->dataSize == 1), "Schreiben ohne Freigabe oder mit %d Byte", (int)x->dataSize);
			chip.status = (uint8_t)(*(uint8_t*)x->data & 0xFCU);
			CHECK((*(uint8_t*)x->data & 3U) == 0U, "schreibt Busy/WEL mit");
			chip.writeEnabled = false;
			break;
		default: chip.writeEnabled = false; break;
	}
	return kStatus_Success;
}
void FLEXSPI_SoftwareReset(FLEXSPI_Type*) { chip.xip = true; }

static status_t quad(uint8_t status, int failFrom = -1, bool stuckBusy = false)
{
	chip = {};
	chip.status = status;
	chip.failFrom = failFrom;
	chip.stuckBusy = stuckBusy;
	const status_t result = flexspi_nor_enable_quad_mode(nullptr);
	CHECK(!fakeIrqLocked && chip.xip && !chip.unlocked, "Status 0x%02x: Interrupts oder XIP falsch", status);
	return result;
}

int main()
{
	// Bit gesetzt: nur lesen, auch nicht freigeben
	for (int i = 0; i < 20; i++)
		CHECK((quad(0x40) == kStatus_Success) && (chip.statusWrites == 0) && !chip.writeEnabled && (chip.status == 0x40), "unnötig geschrieben");
	CHECK((quad(0x7C) == kStatus_Success) && (chip.statusWrites == 0) && (chip.status == 0x7C), "Schutzbits verändert");

	// Bit fehlt: einmal schreiben, die anderen Bits bleiben
	for (uint8_t other : {0x00, 0x1C, 0xBC})
		CHECK((quad(other) == kStatus_Success) && (chip.statusWrites == 1) && (chip.status == (other | 0x40)), "0x%02x wird 0x%02x", other, chip.status);

	// Lesefehler, auch erst beim zweiten Lesen, oder Flash antwortet nicht fertig: Fehler melden, nie schreiben
	for (int from = 0; from < 2; from++)
		CHECK((quad(0x00, from) != kStatus_Success) && (chip.statusWrites == 0) && !chip.writeEnabled, "Lesefehler %d: geschrieben", from);
	CHECK((quad(0x00, -1, true) == kStatus_Timeout) && (chip.statusWrites == 0), "beschäftigtes Flash: geschrieben");
	return result();
}
