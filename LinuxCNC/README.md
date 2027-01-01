# LinuxCNC examples

> **None of these examples has been tested on hardware** since the changes to the firmware and to the HAL component (October to December 2026). They are checked on the PC only:
> the firmware loads every configuration file (`*.txt`) without errors, and INI, HAL and configuration fit together (`python tests/run.py test_config beispiele`). Treat them as a starting point, not as a ready machine.

| Folder / file | Content | State |
|---|---|---|
| `remora-ec500/` | **start here:** EC500 with 3 axes, INI and HAL files | not tested on hardware |
| `remora-ec500/ec500-rt1052-DMA.txt` | board configuration for it: all inputs, outputs, spindle PWM and NVMPG | not tested on hardware |
| `remora-ec500/ec500-rt1052-DMA-ENC.txt` | EC500, step generators and 3 encoders (QDC) only | not tested on hardware |
| `ec300-rt1052.txt`, `nvem-rt1052.txt` | board configuration only: inputs 0 to 26, outputs 0 to 9, NVMPG. They differ only in `OT01` and `OT02`, which are swapped | not tested on hardware |

There is no INI and HAL file for EC300 and NVEM. The ones of the EC500 should fit, because the joints are the same, but the handwheel needs other data bits (see below).

The HAL file connects only the 3 axes. All other terminals are ready in the board configuration (`remora.input.NN`, `remora.output.NN`), you connect what you need. The inputs have `"Invert": "True"`: on the EC500 an input is TRUE when its terminal is connected to `COM-`.

> **Use `DMAstepgen` only.** All examples use it. The older software step generator (`Stepgen`) is still in the firmware so that old configurations load, but it should no longer be used: with the default settings it makes at most 20 kHz per axis, and its step times cannot be set.

## Before the first use
1. **Install the HAL component of this repository** (`components/Remora-eth`) together with the matching firmware. The example uses `homed`, `unhome`, `maxvel` and `motion-enabled`, which older components do not have. **Your own older HAL file needs one more line:** `net motion-enabled motion.motion-enabled => remora.motion-enabled` (if `motion.motion-enabled` already belongs to a signal, add `=> remora.motion-enabled` to that signal). Without it the component ends the release at "machine on", and its message names this line. The component `components/NVMPG` is only needed for the handwheel.
2. **Connect the switches yourself.** The example does not connect home or limit switches or an E-stop button, and an E-stop that runs through the board does not replace an electrical one. The example also runs without a button: the release then comes only from "reset E-stop" and "machine on" on the screen.
3. **Adapt `SCALE`, speeds, accelerations and limits** to your machine and the step times to your drives (see below).
4. Check a changed configuration on the PC: `python tests/run.py test_config --config <file>`. The board refuses to run with a faulty one. Then upload it with `python tools/upload_config.py <file>`, see the [installation guide](../docs/EN/installation.md).
5. First test without power on the drives and the spindle.

## Speed limits
The board cannot make more steps per second than this, whatever the INI says. Above the limit the axis falls behind until LinuxCNC stops with a following error.

| Step generator | Highest step frequency | In the examples |
|---|---|---|
| DMAstepgen | 1 000 000 / (`Step Length` + `Step Space`) | 100 kHz (5 / 5 µs) |
| Stepgen (software, no longer recommended) | half of the base frequency, 20 kHz with the 40 kHz default | not used |

- Speed × `SCALE` must stay below the limit. The example: 30 mm/s at 3000 steps/mm, so 90 kHz.
- `STEPGEN_MAXVEL` (HAL parameter `remora.joint.N.maxvel`) sets this limit in the HAL component, about 10 % above `MAX_VELOCITY`.
- All examples use 5 / 5 / 10 / 10 µs (`Step Length`, `Step Space`, `Dir Setup`, `Dir Hold`), enough for example for a DM556. Shorter times are possible if the data sheet of the drive allows them.

## Homing
- The examples have no real homing: "home" only makes the current position 0. Jog to the zero position first.
- `VOLATILE_HOME = 1` and `NO_FORCE_HOMING = 0` are set on purpose: after "machine off" or a restart of the board the axes must be homed again, and no program runs before that. The step counter of the board starts at 0 with every restart.

## Closed-loop drives
Drives with their own encoder do not need anything special: they correct the position themselves and take step and direction like any other drive. **Connect their alarm output to an input of the board** and use that input for `joint.N.amp-fault-in`, so that LinuxCNC stops when the drive reports a fault. In the example this pin already belongs to the signal `remora-fault`, so combine the two with an `or2`. Check in the data sheet of the drive which state means "fault" and whether its output fits the inputs of the board.

There is no example in which LinuxCNC itself reads an encoder and controls the position.

## Configuration file
- At most 7677 bytes. The larger files are therefore written with one module per line.
- `Modifier` (pull up, pull down, open drain) is accepted but has no effect, the pins keep the setting from `pin_mux`.
- NVMPG handwheel: remove the `#` in front of `HALFILE = remora-nv-mpg.hal` in the INI file. On the EC500 `WHA` and `WHB` are data bits 20 and 21, on EC300 and NVEM 25 and 26. `ec500-rt1052-DMA-ENC.txt` has neither these inputs nor the NVMPG module.
- `ec500-rt1052-DMA-ENC.txt`, third encoder: the index is on pin `P4_27`, terminal IN07. The comment used to say IN10 (`P3_20`). Which one the author meant is not known, check your wiring.
