#include "../../LinuxCNC/components/NVMPG/nvmpg.c"
#include "fields.h"

int main()
{
	PRINT_MPG(mpgData_t, payload);
	CONSTANT(MPG_HEADER, PRU_MPG);
	return 0;
}
