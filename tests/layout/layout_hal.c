#include "../../LinuxCNC/components/Remora-eth/remora-eth-3.0.c"
#include "fields.h"

int main()
{
	PRINT_WRITE(txData_t, txBuffer);
	PRINT_DATA(rxData_t, rxBuffer);
	PRINT_CONSTANTS();
	CONSTANT(ACK_SEQ_POS, ACK_SEQ_POS);
	return 0;
}
