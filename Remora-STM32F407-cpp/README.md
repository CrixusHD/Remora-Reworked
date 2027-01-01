# EC500 with STM32F407

**There is no firmware in this folder yet, and nobody is working on one.** This page collects what we know, in case someone with this board wants to start.

> **Do not flash the firmware for the RT1052 on this board.** It is built for a different processor and cannot run here.

All of this comes from reading source code and from calculation. We do not own this board and have tested nothing on it.

## Is it possible?

Probably yes, up to a limit. The limit is the computing time for the step pulses.

What counts is almost only the **sum of the step rates of all axes**, not the number of axes. About 600 kHz in total takes half of the computing time. On top of that, our step generator allows at most 500 kHz per axis (1 µs pulse, 1 µs pause). That is a limit of our code, not of this processor.

| Axes and step rate | Computing time | Possible? |
|---|---|---|
| 6 × 100 kHz | about 49 % | should work |
| 3 × 200 kHz | about 48 % | should work |
| 1 × 500 kHz | about 40 % | should work |
| 2 × 500 kHz | about 80 % | very tight |
| 6 × 200 kHz | about 97 % | no |
| 3 × 500 kHz | about 120 % | no |

How this was calculated: the step generator of our RT1052 firmware was compiled for the Cortex-M4 and its instructions were counted, about 133 clock cycles per step at 168 MHz. Network traffic, waiting times of the flash memory and all other tasks are **not** included, so the real limits are lower. A leaner step generator could raise them.

### What does that mean for a machine?

Speed in mm/s = step rate divided by steps per mm. Two examples at 100 kHz per axis:

| Steps per mm | Highest speed |
|---|---|
| 320 | 312 mm/s (18.8 m/min) |
| 1280 | 78 mm/s (4.7 m/min) |

With stepper motors, the motor or the drive is often the limit before the board is. Servo drives with a fine resolution can need more than 100 kHz.

## What has to be checked first

1. **Measure the computing time** of the step output on a real board, with network traffic. Everything else depends on this.
2. **Flash size.** Read the exact type from the chip. We do not know whether it has 512 KB or more.
3. **Pins.** Check them on the board before connecting anything. The step and direction pins should be:

   | Axis | Step | Direction |
   |---|---|---|
   | X | `PE_14` | `PE_13` |
   | Y | `PE_11` | `PE_12` |
   | Z | `PE_9` | `PE_10` |
   | A | `PE_8` | `PE_7` |
   | B | `PA_5` | `PA_6` |
   | C | `PA_4` | `PA_3` |

   They are on two ports, so the DMA has to serve both. Source, also for the other pins: [example configuration of Remora-EC500](https://github.com/scottalford75/Remora-EC500/blob/main/LinuxCNC/ConfigSamples/remora-ec500-basic/ec500-full-config.txt).
4. **Backup.** Find out whether the original firmware can be read out and written back before overwriting it.

## How it would be done

The code of [`Remora-RT1052-cpp`](../Remora-RT1052-cpp) is copied into this folder and adapted to the processor here. The RT1052 firmware itself stays as it is, so work on this board cannot break it.

These parts depend on the processor and have to be rewritten:

- step output with DMA and timers
- Ethernet
- storing the configuration in flash, and the restart after an upload
- watchdog and the safe state of all outputs after a crash
- encoder inputs, spindle PWM and interrupts

The network protocol should stay the same, so that the HAL component for LinuxCNC can be used unchanged.

Do you have this board and want to help? Open an issue and add a photo of the processor marking.
