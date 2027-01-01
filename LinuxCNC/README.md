# LinuxCNC examples

> **None of these examples has been tested on hardware** since the changes to the firmware and to the HAL component (October to December 2026). They are checked on the PC only:
> the firmware loads every configuration file (`*.txt`) without errors, and INI, HAL and configuration fit together (`python tests/run.py test_config beispiele`). Treat them as a starting point, not as a ready machine.

| Folder / file | Content | State |
|---|---|---|
| `remora-ec500-DMA/` | EC500, 3 axes, DMA stepgen | not tested on hardware |
| `remora-rt1052-basic/` | EC500, 3 axes, software stepgen, with NVMPG handwheel | not tested on hardware |
| `remora-ec500-DMA_closed_loop/` | like DMA, joint 0 controlled by an encoder | **do not use**, see below |
| `ec500-rt1052-DMA.txt` | EC500 with all inputs, outputs and NVMPG, DMA stepgen | not tested on hardware |
| `ec500-rt1052-DMA-ENC.txt` | EC500, DMA stepgen and 3 encoders (QDC) | not tested on hardware |
| `ec500-rt1052.txt` | EC500, inputs 0 to 21 only (without XIN, YIN, ZIN, EP and others), all outputs, software stepgen, NVMPG | not tested on hardware |
| `ec300-rt1052.txt`, `nvem-rt1052.txt` | inputs 0 to 26, outputs 0 to 9, software stepgen, NVMPG | not tested on hardware |

`remora-ec500-DMA/ec500-rt1052-DMA.txt` contains only the 6 step generators. The file of the same name in this folder also contains all inputs and outputs.

## Before the first use
1. **Install the HAL component of this repository** (`components/Remora-eth`) together with the matching firmware. The examples use `homed`, `unhome`, `maxvel` and `motion-enabled`, which older components do not have. **Your own older HAL file needs one more line:** `net motion-enabled motion.motion-enabled => remora.motion-enabled` (if `motion.motion-enabled` already belongs to a signal, add `=> remora.motion-enabled` to that signal). Without it the component ends the release at "machine on", and its message names this line. `remora-rt1052-basic` also loads the handwheel component `components/NVMPG`: install it too, or comment out the line `HALFILE = remora-nv-mpg.hal`.
2. **Connect the switches yourself.** No example connects home or limit switches or an E-stop button, and an E-stop that runs through the board does not replace an electrical one. The examples also run without a button: the release then comes only from "reset E-stop" and "machine on" on the screen.
3. **Adapt `SCALE`, speeds, accelerations and limits** to your machine and the step times to your drives (see below).
4. Check a changed configuration on the PC: `python tests/run.py test_config --config <file>`. The board refuses to run with a faulty one.
5. First test without power on the drives and the spindle.

## Speed limits
The board cannot make more steps per second than this, whatever the INI says. Above the limit the axis falls behind until LinuxCNC stops with a following error.

| Step generator | Highest step frequency | In the examples |
|---|---|---|
| DMAstepgen | 1 000 000 / (`Step Length` + `Step Space`) | 100 kHz (5 / 5 µs) |
| Stepgen (software) | half of the base frequency | 20 kHz (base thread 40 kHz) |

- Speed × `SCALE` must stay below the limit. The examples: basic 110 mm/s at 160 steps/mm, DMA 30 mm/s at 3000 steps/mm.
- `STEPGEN_MAXVEL` (HAL parameter `remora.joint.N.maxvel`) sets this limit in the HAL component, about 10 % above `MAX_VELOCITY`. `PRU_base_freq` accepts 40000 to 500000 only, so it cannot limit the software stepgen on its own.
- All DMA examples use 5 / 5 / 10 / 10 µs (`Step Length`, `Step Space`, `Dir Setup`, `Dir Hold`), enough for example for a DM556. Shorter times are possible if the data sheet of the drive allows them.

## Homing
- The examples have no real homing: "home" only makes the current position 0. Jog to the zero position first.
- `VOLATILE_HOME = 1` and `NO_FORCE_HOMING = 0` are set on purpose: after "machine off" or a restart of the board the axes must be homed again, and no program runs before that. The step counter of the board starts at 0 with every restart.

## Configuration file
- At most 7677 bytes. `ec500-rt1052-DMA.txt` is therefore written with one module per line.
- `Modifier` (pull up, pull down, open drain) is accepted but has no effect, the pins keep the setting from `pin_mux`.
- NVMPG handwheel on the EC500: `WHA` and `WHB` are data bits 20 and 21. In `remora-ec500-DMA/` it needs the configuration `LinuxCNC/ec500-rt1052-DMA.txt`, the small one in the folder has neither these inputs nor the NVMPG module.
- `ec500-rt1052-DMA-ENC.txt`, third encoder: the index is on pin `P4_27`, terminal IN07. The comment used to say IN10 (`P3_20`). Which one the author meant is not known, check your wiring.

## closed_loop: do not use
- After a restart of the board the encoder counts from 0 again. Joint 0 takes its position directly from the encoder, so it jumps. This has not been solved.
- The component `PRUencoder` is not part of this repository. It is in the original Remora project (`github.com/scottalford75/Remora`, `LinuxCNC/Components/PRUencoder`). Without it the example does not start.
- The controller values belong to the machine of the original author. The encoder uses the pins of the NVMPG handwheel.
