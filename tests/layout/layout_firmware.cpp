#include "remora.h"
#include "fields.h"

int main()
{
	PRINT_WRITE(rxData_t, rxBuffer);
	PRINT_DATA(txData_t, txBuffer);
	PRINT_MPG(mpgData_t, payload);
	PRINT_CONSTANTS();
	CONSTANT(MPG_HEADER, PRU_NVMPG);
	return 0;
}
