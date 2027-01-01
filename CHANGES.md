# Changes compared to the original

Compared with [Remora-RT1052-cpp](https://github.com/scottalford75/Remora-RT1052-cpp), commit `8d44d17` (June 2025). This list describes v11.

**How sure is it?**

| Evidence | Meaning |
|---|---|
| Code | read in the source code of both versions |
| PC | also checked with tests on a PC against simulated hardware |
| Hardware | tried on an EC500 v5 |

The state of the hardware test is in [Firmware/README.md](Firmware/README.md). Almost everything below is **not** tested on hardware.

## Fixed

| Topic | Original | v11 | Evidence |
|---|---|---|---|
| Main loop of the firmware hangs or crashes | the axes can keep moving with the last steps, the spindle stays on | the steps stop, the watchdog restarts the board | PC |
| Connection to LinuxCNC lost completely | LinuxCNC notices it after about 600 ms, and the real-time thread waits up to 200 ms for each reply | noticed after about 3 ms with the usual servo period of 1 ms, by default at most 0.25 ms of waiting for each reply | Code |
| One packet lost | the board can stop and then start again without a new enable | keeps running, only three failures in a row end the connection | Code, PC |
| Restart of the board, for example after a short power loss | not detected, the axes can still count as homed although the position is wrong | detected, the axes have to be homed again | Code |
| "Machine off" while moving | up to about 21 steps in the wrong direction, if the direction pin was high | fixed | Code |
| Enable ends while moving | old steps can be output again at the next start | the buffers are discarded | Code, PC |
| Axis at standstill | from 64 mm away from zero, a rounding error can command a movement of one step | fixed | Code |
| DMA step generator at its frequency limit | loses steps at 1 µs / 1 µs and 500 kHz | fixed | Code, PC |
| Direction on `P1_19` and `P1_29` | no effect | fixed | Code |
| Spindle PWM when the speed changes | up to about 14 ms with a wrong level | fixed | Code, PC |
| Upload of the configuration | an interrupted upload can block the board until the next successful upload, and an upload is possible while the machine moves | two storage places with a checksum, no upload while LinuxCNC is connected | Code, normal upload on hardware |
| Errors in the configuration | mostly ignored without a message | the board locks itself and names the module | Code, PC |
| NVMPG handwheel | key presses get lost, the wheel has no effect at first | fixed | PC, never tried with a real NVMPG |
| Network packets that are too long | written past the end of the buffer | discarded | Code |

## New

- Messages of the board over the network, with the version, the cause of the last restart and the reason of a lock (`tools/board_meldungen.py`)
- HAL pins for the state of the board, the lock reason and a lost position
- Watchdog, and a stop of the steps after a crash or an internal error. After an internal error, the next start reports where it happened
- Tests on the PC for the firmware and the HAL components
- Build with one command

## What you have to change when you switch

Firmware, HAL component, HAL file and INI file have to be changed together. The steps are in the [installation guide](docs/EN/installation.md), and every changed setting is in section 9 of the [configuration reference](docs/EN/configuration-reference.md).

## Known problems

- **Boards with 2 MB flash (some NVEM v5):** uploading a configuration probably overwrites the firmware.
- **Closed loop with an encoder:** the example of the original (`closed_loop`) is not included. After a restart of the board the encoder counts from 0 again and the position jumps. This is not solved.
- **No access protection:** every computer in the same network can talk to the board. Connect it directly to its own network card of the LinuxCNC PC.
- **Fixed address** `10.10.10.10`: never run two boards in the same network.
