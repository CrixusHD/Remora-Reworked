/*
 * Fault handlers of the Remora firmware for the RT1052
 * Copyright (C) 2026 the authors of Remora-Reworked
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
 * version. See the file LICENSE.
 */

#include "fsl_device_registers.h"
#include "fsl_common.h"

/*
 * Safe stop on a fault
 *
 * The eDMA plays the step buffers on its own. Without this, a fault (or a hard fault loop) would leave the DMA replaying
 * the last two step buffers forever -> the axes keep moving with the last commanded speed.
 * HardFault_SafeStop() stops the step DMA channel and its trigger, forces the step outputs low and resets the MCU
 * (LinuxCNC then sees the link loss).
 * Only the Debug build halts instead if a debugger is attached, so the fault can be inspected. The Release build always
 * resets: C_DEBUGEN stays set after the probe was unplugged, a halted core would freeze the outputs, the spindle PWM
 * and the watchdog in their last state.
 * It runs from RAM (CodeQuickAccess): a fault caused by the XIP flash must not prevent the stop.
 */

extern volatile uint32_t g_dmaStepPinMask;		// DMAstepgen.cpp: all DMA step pins on GPIO1

// Boot guard (review K3): counts faults over resets (.noinit: not cleared by the startup code). Evaluated and reset
// in main(): a power-on starts from 0, a boot that runs stable for some seconds clears it, BOOT_GUARD_MAX faults in a
// row start the firmware in safe mode (stored configuration not loaded, TFTP upload possible).
__attribute__((section(".noinit.remora_bootguard"))) volatile uint32_t g_bootGuardMagic;
__attribute__((section(".noinit.remora_bootguard"))) volatile uint32_t g_bootGuardCount;

AT_QUICKACCESS_SECTION_CODE(void HardFault_SafeStop(void));
__attribute__((used, noreturn)) void HardFault_SafeStop(void)
{
    g_bootGuardCount = g_bootGuardCount + 1U;          // the magic is checked in main()

    // touch the peripherals only if their clock is running, a bus fault inside the
    // hard fault handler would lock the core up
    if ((CCM->CCGR5 & CCM_CCGR5_CG3_MASK) != 0U)        // eDMA
    {
        DMA0->CERQ = DMA_CERQ_CERQ(0U);                 // step generator channel: no more requests
    }
    if ((CCM->CCGR1 & CCM_CCGR1_CG6_MASK) != 0U)        // PIT
    {
        PIT->CHANNEL[0].TCTRL = 0U;                     // DMA trigger off
    }
    if ((CCM->CCGR1 & CCM_CCGR1_CG13_MASK) != 0U)       // GPIO1
    {
        GPIO1->DR_CLEAR = g_dmaStepPinMask;             // step outputs to their rest level
    }
    __DSB();

#if defined(DEBUG)
    if ((CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) != 0U)
    {
        __BKPT(0);                                      // debugger attached: stop here
        for (;;)
        {
        }
    }
#endif

    // system reset, written out (NVIC_SystemReset() may not be inlined and would run from flash)
    SCB->AIRCR = (uint32_t)((0x5FAUL << SCB_AIRCR_VECTKEY_Pos) | (SCB->AIRCR & SCB_AIRCR_PRIGROUP_Msk) |
                            SCB_AIRCR_SYSRESETREQ_Msk);
    __DSB();
    for (;;)
    {
    }
}

/*
 * Fault entry points
 *
 * Every fault ends in HardFault_SafeStop(), never in an endless loop: at a high exception priority a loop would block the
 * DMA interrupt, and the eDMA would replay the step buffers for ever.
 *  - Fresh stack first: the fault may be a stack overflow (MPU stack guard, board.c, region 11). HardFault_SafeStop()
 *    never returns, so nothing of the old stack is needed.
 *  - The handlers do not read from the stacked PC: with a corrupted PC that would fault again -> lockup.
 *  - They live in RAM (CodeQuickAccess), not in the XIP flash.
 *  - MemManage is enabled by ARM_MPU_Enable(). IntDefaultHandler in startup_mimxrt1052.cpp calls HardFault_SafeStop() too.
 *  - Should anything still lock the core up, the RTWDOG (safety/watchdog.cpp) resets the chip.
 */
#define FAULT_ENTRY(name)                                   \
    AT_QUICKACCESS_SECTION_CODE(void name(void));           \
    __attribute__((naked)) void name(void)                  \
    {                                                       \
        __asm volatile(".syntax unified            \n"      \
                       "ldr  r0, =_vStackTop       \n"      \
                       "msr  msp, r0               \n"      \
                       "dsb                        \n"      \
                       "isb                        \n"      \
                       "ldr  r3, =HardFault_SafeStop \n"    \
                       "bx   r3                    \n");    \
    }

FAULT_ENTRY(HardFault_Handler)
FAULT_ENTRY(NMI_Handler)
FAULT_ENTRY(MemManage_Handler)
FAULT_ENTRY(BusFault_Handler)
FAULT_ENTRY(UsageFault_Handler)
