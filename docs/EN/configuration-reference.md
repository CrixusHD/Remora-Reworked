# Remora configuration reference for the EC500

Firmware v11, together with the HAL component `remora-eth-3.0` from the same revision.

This reference describes what the JSON configuration of the board may contain and which HAL pins LinuxCNC sees from it. It assumes that you know LinuxCNC.

- Installing the LinuxCNC side and the network: [installation.md](installation.md)
- Getting the firmware onto the board: [flashing.md](flashing.md)

## 1. Status and scope

> **Warning:** This firmware moves a real machine. Testing on the hardware is not complete. This reference is not a release for machining: do not machine any workpiece until the hardware test has been passed completely. Test every new configuration first with the drives and the spindle de-energized. An E-stop that runs only through the board and LinuxCNC does not replace an electrical E-stop.

| Board | Status |
|---|---|
| EC500 v5 with NXP RT1052 | The board this reference refers to. The only board v11 has run on |
| EC300 with RT1052 | not tested |
| NVEM with RT1052 | not tested |

> **Warning about the NVEM v5 with 2 MB flash:** Do not upload a configuration there. The firmware stores it starting at flash address `0x200000`, which is directly behind 2 MB. A smaller chip can map this address to its beginning, and the upload then overwrites the firmware. This is calculated from the code and not tested on the board.

### Where the information comes from

| Label | Meaning |
|---|---|
| Code | Read in the source code of the firmware or the HAL component. Applies if nothing else is stated |
| PC | Additionally tested against simulated hardware with the tests on the PC |
| Hardware | Tested on a real EC500 v5 |
| Manual | From the manufacturer's English manual for the EC500 (not included here) |

The following has been tested with v11 so far, on a machine with three axes (X, Y, Z, `DMAstepgen`): start and enable, immediate stop on "Machine off" during a jog, and some of the inputs. Everything else has not been tested on the hardware, or not completely. This includes encoders, the spindle output, the software stepgen, axes A to C and the serial NVMPG handwheel.

## 2. Structure of the JSON file

### 2.1 Top level

| Key | Required | Content |
|---|---|---|
| `Board` | no | Text. Enter `"EC500"` for the EC500. Needed for a `QDC` encoder on `P4_00` (terminal IN11). Otherwise the text is only output as a message |
| `Threads` | no | List of frequencies, see section 3 |
| `Modules` | yes | List of all modules, see section 4. Must not be empty |
| `Comment` | no | Free text without effect |

Other keys are not allowed at this level.

### 2.2 Rules

- Upper and lower case and spaces in keys and texts matter. `"Joint Number"` is correct, `"joint number"` is not.
- Numbers are written without quotation marks and are integers: `"Data Bit": 5`.
- `"Invert"` is a text: `"True"` or `"False"`, not `true` or `false`.
- A key may appear only once in an entry.
- Unknown keys lock the board. This way a typing error is noticed.
- JSON has no comments with `//` or `#`. Use `"Comment"`.
- There must be no further text after the last closing brace.
- Each pin, each joint, each data bit and each slot `SP[i]` and `PV[i]` may be assigned only once. Inputs and outputs count their data bits separately: input 0 and output 0 may both be present.

### 2.3 Size

The file may be at most **7677 bytes** in size. Everything counts, including spaces and comments. If it gets too large, write each module on a single line. The message from the board gives the rounded value "8 kB".

In addition, the board has 12500 bytes of memory for reading the file. If that is not enough, it locks with reason 2.

### 2.4 Complete example

Three axes, three inputs, one output, spindle. You must adapt the step timings to your drives.

```json
{
  "Board": "EC500",
  "Comment": "Three axes, example",
  "Threads": [
    {
      "Thread": "Base",
      "Frequency": 40000
    },
    {
      "Thread": "Servo",
      "Frequency": 1000
    }
  ],
  "Modules": [
    {
      "Thread": "DMA",
      "Type": "DMAstepgen",
      "Comment": "X",
      "Joint Number": 0,
      "Step Pin": "P1_22",
      "Direction Pin": "P1_17",
      "Step Length": 5,
      "Step Space": 5,
      "Dir Setup": 10,
      "Dir Hold": 10
    },
    {
      "Thread": "DMA",
      "Type": "DMAstepgen",
      "Comment": "Y",
      "Joint Number": 1,
      "Step Pin": "P1_24",
      "Direction Pin": "P1_31",
      "Step Length": 5,
      "Step Space": 5,
      "Dir Setup": 10,
      "Dir Hold": 10
    },
    {
      "Thread": "DMA",
      "Type": "DMAstepgen",
      "Comment": "Z",
      "Joint Number": 2,
      "Step Pin": "P1_18",
      "Direction Pin": "P1_25",
      "Step Length": 5,
      "Step Space": 5,
      "Dir Setup": 10,
      "Dir Hold": 10
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "IN14",
      "Pin": "P4_15",
      "Mode": "Input",
      "Data Bit": 17,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "IN15",
      "Pin": "P4_25",
      "Mode": "Input",
      "Data Bit": 18,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "IN16",
      "Pin": "P4_09",
      "Mode": "Input",
      "Data Bit": 19,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "OT01",
      "Pin": "P3_12",
      "Mode": "Output",
      "Data Bit": 0
    },
    {
      "Thread": "Servo",
      "Type": "Spindle PWM",
      "Comment": "VSO",
      "SP[i]": 0
    }
  ]
}
```

The examples are broken into several lines for reading. In your file, each module may also be on a single line, which saves space (section 2.3).

A template with all terminals of the EC500 is [ec500-rt1052-DMA.txt](../../LinuxCNC/remora-ec500/ec500-rt1052-DMA.txt).

### 2.5 Checking and uploading

Check the file on the PC beforehand. The test reads it with the same code as the board:

```text
python tests/run.py test_config --config my-file.txt
```

The requirements for this are in [building-and-testing.md](building-and-testing.md). How to upload the file is described in [installation.md](installation.md).

> **Warning:** Before the upload, exit LinuxCNC and de-energize the drives and the spindle. Secure a suspended axis against dropping under its own weight. The board restarts after the upload.

The board checks in two steps:

| When | What is checked | If there is an error |
|---|---|---|
| during the upload | Length, checksum, readable JSON, top level, `Threads` | The old configuration remains stored, the upload script reports the error, the board restarts |
| after the restart | every entry in `Modules` | The new configuration is stored, but the board is locked. The reason and the module are in `remora.lock-reason` and `remora.lock-module` |

If all acknowledgements from the board are lost at the end, the script reports an error although the new configuration is already stored. After an error, therefore read the startup messages of the board without LinuxCNC: `python3 tools/board_meldungen.py --teil start`. `Restart: cause 5` means that the last restart came after a stored upload. That can also have been an earlier one. If in doubt, upload again.

A locked board still accepts uploads. So you can replace a faulty file without flashing again.

## 3. Threads

A thread is a task that the board runs at a fixed rate. Each module belongs to exactly one thread.

| Thread | Task | `Frequency` | Default |
|---|---|---|---|
| `Base` | fast software modules | 1000 to 100000 Hz | 40000 |
| `Servo` | inputs and outputs, spindle, monitoring | 250 to 4000 Hz | 1000 |
| `DMA` | steps via DMA | The entry may be omitted. A given frequency is not used | fixed |

Keys in an entry of `Threads`:

| Key | Required | Meaning |
|---|---|---|
| `Thread` | yes | `"Base"`, `"Servo"` or `"DMA"` |
| `Frequency` | yes for `Base` and `Servo` | Frequency in Hz |
| `Comment` | no | without effect |

- If `Threads` or an entry in it is missing, the defaults apply.
- A wrong entry locks with reason 5, a duplicate thread with reason 9. During the upload, both are already noticed beforehand.
- `Base` runs only if at least one module uses it. `Servo` always runs.
- The DMA step output works with a fixed grid of 1 µs and buffers of 1 ms.

**Recommendation:** Leave `Servo` at 1000 and set `SERVO_PERIOD = 1000000` in LinuxCNC. The DMA buffer and the timing of the encoder index pulses are designed for this. The firmware accepts other values, but they have not been tested on the hardware.

## 4. Modules

### 4.1 Overview

| `Type` | `Thread` | Task | HAL |
|---|---|---|---|
| `DMAstepgen` | `DMA` | step and direction, up to 500 kHz | `remora.joint.N.*` |
| `Stepgen` | `Base` | **no longer use,** step and direction in software | `remora.joint.N.*` |
| `Digital Pin` | `Servo` | one input or one output | `remora.input.NN`, `remora.output.NN` |
| `Spindle PWM` | `Servo` | spindle speed | `remora.SP.i` |
| `Encoder` | `Base` | encoder in software | `remora.PV.i` |
| `QDC` | `Base` | encoder with a hardware counter | `remora.PV.i` |
| `NVMPG` | `Servo` | serial NVMPG handwheel | `remora.NVMPGinput.n` |

These three keys exist for every module. They are not repeated in the tables below:

| Key | Required | Meaning |
|---|---|---|
| `Thread` | yes | must match the table above, otherwise lock with reason 6 |
| `Type` | yes | must match the table above, otherwise lock with reason 6 |
| `Comment` | no | text, appears only in the startup messages |

### 4.2 Behavior on errors

A faulty module is not skipped. The **whole board locks** until a correct configuration has been loaded and the board has been restarted (Code, PC).

| Error | Reason |
|---|---|
| `Thread` or `Type` is missing, is unknown or the two do not match | 6 |
| Required key missing, key unknown or duplicate, value out of range, wrong kind (text instead of number) | 7 |
| Pin is not possible for a `QDC` encoder | 8 |
| Pin, joint, data bit, `SP[i]`, `PV[i]` or `ENC No` duplicate, second `NVMPG`, or pin reserved | 9 |

`remora.lock-module` gives the first faulty module. What counts is the position in the `Modules` list, starting at 1.

### 4.3 Pin names

Pins are named `Px_y`, for example `P1_22` or `P4_09`. `P4_9` is also allowed. The port is 1 to 4, the pin 0 to 31, for port 3 only 0 to 27.

The board needs these pins itself. If you use them, you get lock reason 9:

| Pins | Used for |
|---|---|
| `P1_4` to `P1_9`, `P1_11` | boot and programming connector |
| `P2_16`, `P2_17` | serial interface |
| `P2_20` to `P2_31` | network and serial interface |
| `P3_0` | connection LED |
| `P3_5` to `P3_11` | flash memory |

Which terminal is on which pin is listed in section 5.

### 4.4 DMAstepgen

The step generator for all axes. One module per axis.

| Key | Required | Values | Default | Effect |
|---|---|---|---|---|
| `Joint Number` | yes | 0 to 5 | – | Number of the joint in LinuxCNC |
| `Step Pin` | yes | port 1 only (`P1_x`) | – | Step output |
| `Direction Pin` | yes | port 1 only, different from `Step Pin` | – | Direction output |
| `Step Length` | yes | 0 to 255 µs | – | Duration of the step pulse |
| `Step Space` | yes | 0 to 255 µs | – | Minimum pause until the next pulse |
| `Dir Setup` | no | 0 to 255 µs | 5 µs | Time from the direction change to the next step |
| `Dir Hold` | no | 0 to 255 µs | 5 µs | Time from the last step to the direction change |

- For all four timings, the value 0 means 1 µs.
- If `Dir Setup` or `Dir Hold` is missing, the board reports the default of 5 µs at startup. Enter the values from the data sheet of your drive.
- Maximum step frequency in Hz = 1 000 000 / (`Step Length` + `Step Space`). For 0, calculate with 1.

| `Step Length` / `Step Space` | Maximum frequency |
|---|---|
| 1 / 1 µs | 500 kHz |
| 2 / 3 µs | 200 kHz |
| 5 / 5 µs | 100 kHz |

- If LinuxCNC demands more, the board limits to this frequency. The axis then falls behind the commanded position. LinuxCNC stops only if `FERROR` and `MIN_FERROR` are set suitably in the INI. A command above 1 MHz, in either direction, is considered nonsensical and is treated like 0.
- Also adjust `PRU_base_freq`, see section 6.1. Without this parameter, LinuxCNC limits to 40 kHz.
- If a joint is disabled, no new steps are output. After about 4 ms, both of its pins go low.
- If the board fills a buffer too late, it stops all steps and restarts (restart cause 3).

### 4.5 Stepgen

> **Do not use this any more, use `DMAstepgen`.** The software step generator is only still there so that old configurations load. With the default settings it makes at most 20 kHz per axis, `DMAstepgen` with 5 / 5 µs makes 100 kHz. Its step times cannot be set. On the EC500, all step and direction pins work with `DMAstepgen`.

To switch an old configuration, first check that all step and direction pins are on port 1 (`P1_x`), otherwise the board locks. Then set `Thread` to `DMA` and `Type` to `DMAstepgen`, and add `Step Length`, `Step Space`, `Dir Setup` and `Dir Hold` from the data sheet of your drive, in whole µs and rounded up. Finally adjust `PRU_base_freq` and `maxvel`, see section 6.1. Test with the drives de-energized.

| Key | Required | Values | Effect |
|---|---|---|---|
| `Joint Number` | yes | 0 to 5 | Number of the joint in LinuxCNC |
| `Step Pin` | yes | non-reserved pin | Step output |
| `Direction Pin` | yes | non-reserved pin, different from `Step Pin` | Direction output |

- Maximum step frequency = half the frequency of the `Base` thread. At 40 kHz this is 20 kHz.
- The pulse and the setup time of the direction last at least one period of `Base`, so 25 µs at 40 kHz. Step timings cannot be set. `Step Length` and the other timings are unknown keys here and lock the board.
- The same joint must not be in `DMAstepgen` and `Stepgen` at the same time.

### 4.6 Digital Pin

One module per terminal.

| Key | Required | Values | Default | Effect |
|---|---|---|---|---|
| `Pin` | yes | non-reserved pin | – | Pin of the terminal |
| `Mode` | yes | `"Input"`, `"Output"` | – | Input or output |
| `Data Bit` | yes | 0 to 31 | – | Number in HAL: `remora.input.NN` or `remora.output.NN` |
| `Invert` | no | `"True"`, `"False"` | `"False"` | inverts the signal |
| `Modifier` | no | `"Open Drain"`, `"Pull Up"`, `"Pull Down"`, `"Pull None"` | – | **without effect** |

- **`Modifier` is only checked for correct spelling.** The firmware does not switch pull-ups and pull-downs. Leave the key out.
- **Outputs only with data bit 0 to 15.** The firmware accepts up to 31, but HAL only has `remora.output.00` to `.15`. An output with bit 16 to 31 can never be switched, and there is no error message.
- Data bits do not have to match the terminal number. It is best to use the numbers from section 5.
- The template inverts all inputs of the EC500. Then `remora.input.NN` = 1 as long as the terminal is connected to `COM-`.

> **Warning about inverted outputs:** Without enable, the board sets all outputs logically to 0. With `"Invert": "True"`, the pin is then electrically **on** as soon as it is set up, even when the board is locked and when the connection is lost. Never use `"Invert": "True"` for a spindle, brake, valve or other loads that must be off in the event of a fault. (Code)

> **Warning about restarts:** After every restart, the level of all outputs is undefined until the board has loaded the configuration. This also applies to the spindle output. The board does not set up outputs without a valid module at all, for example without a stored configuration or in safe mode. Loads that must never start by themselves need their own protection outside the board. (Code, level not tested on the hardware)

### 4.7 Spindle PWM

| Key | Required | Values | Effect |
|---|---|---|---|
| `SP[i]` | yes | 0 to 3 | Which HAL pin sets the speed: `remora.SP.0` to `remora.SP.3` |
| `Max RPM` | no | any | **without effect** |

- The key is literally `SP[i]`. The `i` is not replaced: `"SP[i]": 0`.
- `remora.SP.i` expects **percent from 0 to 100**, not revolutions. You do the conversion in HAL, see section 6.7.
- The board limits values below 0 or above 100. An invalid value (NaN) counts as 0.
- The pin is fixed: `P2_00`, on the EC500 the terminal `VSO`. The PWM runs at 100 Hz. According to the manual, `VSO` outputs 0 to 10 V.
- Only one `Spindle PWM` module is possible.
- Without enable, the output goes to 0 %. Some VFDs already start when only the speed voltage is present. Whether this is the case with yours is stated in its manual. Therefore pass on the setpoint only when the spindle is switched on, as in section 6.7. Switching on and direction of rotation need their own outputs, for example OT01 and OT02.

### 4.8 Encoder

Counts an encoder in software in the `Base` thread.

| Key | Required | Values | Effect |
|---|---|---|---|
| `PV[i]` | yes | 0 to 3 | HAL pin with the count: `remora.PV.0` to `.3` |
| `ChA Pin` | yes | non-reserved pin | Channel A |
| `ChB Pin` | yes | non-reserved pin | Channel B |
| `Index Pin` | no | non-reserved pin | Index signal |
| `Data Bit` | if `Index Pin` is given | 0 to 31 | Input bit that reports the index |

- The key is literally `PV[i]`: `"PV[i]": 0`.
- All four edges are counted. An encoder with 100 lines gives 400 counts per revolution.
- Each channel is sampled once per period of `Base`. Fast encoders lose counts. In that case, `QDC` is the better choice.
- `remora.PV.i` is a floating-point number. Up to about 16.7 million counts it is accurate to one count.
- After every restart of the board, the counter starts at 0 again.
- At the index, the board sets `remora.input.NN` to 1 for 121 periods of `Base`. During this time, `remora.PV.i` stays at the count at the index. At 40 kHz this is 3 ms, at 100 kHz only 1.2 ms. LinuxCNC is only certain to see the pulse if it lasts longer than its servo period.
- If the index signal stays at 1 for longer than this pulse, the software encoder triggers again. `QDC`, in contrast, reacts only to the edge.
- **The index must be low at the pin in the idle state and high at the index.** There is no `Invert` for `Encoder` and `QDC`. The terminals IN01 to IN16 work the other way round: the pin is high when idle and goes low when the terminal is connected to `COM-`. An index output that switches to `COM-` at the index triggers continuously there in the idle state with the software encoder. With `QDC` it triggers at the end of the index pulse instead of at the beginning. An output that switches to `COM-` when idle and opens at the index is suitable. (Code and template, not tested on the hardware)
- `Data Bit` without `Index Pin` is checked, but has no effect.
- A pin that is listed here must not also be present as a `Digital Pin`. Remove its line from the template. The same applies to the data bit of the index.

### 4.9 QDC

Counts an encoder with a hardware counter of the processor. As with `Encoder`, the count arrives in `remora.PV.i`, and the notes there also apply here. Not tested on the hardware.

| Key | Required | Values | Default | Effect |
|---|---|---|---|---|
| `PV[i]` | yes | 0 to 3 | – | HAL pin with the count |
| `ENC No` | yes | 1 to 4 | – | which hardware counter, a different one for each encoder |
| `ChA Pin` | yes | table below | – | Channel A |
| `ChB Pin` | yes | table below | – | Channel B |
| `Index Pin` | no | port 3 or 4 only | – | Index signal |
| `Data Bit` | if `Index Pin` is given | 0 to 31 | – | Input bit that reports the index |
| `Filter PER` | no | 0 to 255 | 0 | Sampling interval of the input filter, 0 = filter off |
| `Filter CNT` | no | 0 to 7 | 0 | An edge counts after `Filter CNT` + 3 identical samples |

Only these pins are suitable for `ChA Pin` and `ChB Pin`. Any other pin locks with reason 8:

| Pin | Terminal on the EC500 | Note |
|---|---|---|
| `P4_13` | IN02 | |
| `P4_14` | IN03 | |
| `P3_21` | IN08 | |
| `P4_00` | IN11 | only with `"Board": "EC500"` |
| `P3_23` | IN12 | |
| `P4_15` | IN14 | |
| `P3_16` | WHA | see warning |
| `P3_17` | WHB | see warning |
| `P3_22` | SRO | see warning |
| `P4_16` | – | only with `"Board": "EC300"`, not possible on the EC500 |

> **Warning:** For `P3_16`, `P3_17` and `P3_22`, the firmware reports at startup that these inputs tolerate only 5 V. The manual does not give a voltage for `SRO`. Do not apply 24 V there.

Example with the index on IN13. Note the remark on the level of the index in section 4.8. The pins are then not additionally in the file as `Digital Pin`:

```json
{
  "Board": "EC500",
  "Modules": [
    {
      "Thread": "Base",
      "Type": "QDC",
      "Comment": "Encoder on IN02, IN03, index IN13",
      "PV[i]": 0,
      "ENC No": 1,
      "ChA Pin": "P4_13",
      "ChB Pin": "P4_14",
      "Index Pin": "P4_28",
      "Data Bit": 16,
      "Filter PER": 0,
      "Filter CNT": 0
    }
  ]
}
```

### 4.10 NVMPG

Reads the serial NVMPG handwheel. There are no keys other than `Thread`, `Type` and `Comment`. The module may be present only once.

```json
{
  "Board": "EC500",
  "Modules": [
    {
      "Thread": "Servo",
      "Type": "NVMPG",
      "Comment": "serial handwheel"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "WHA",
      "Pin": "P3_16",
      "Mode": "Input",
      "Data Bit": 20,
      "Invert": "True"
    },
    {
      "Thread": "Servo",
      "Type": "Digital Pin",
      "Comment": "WHB",
      "Pin": "P3_17",
      "Mode": "Input",
      "Data Bit": 21,
      "Invert": "True"
    }
  ]
}
```

- The switch next to the `MPG` connector must be set to `NV` (Manual).
- The buttons arrive in `remora.NVMPGinput.0` to `.9`. The firmware knows 14 buttons, HAL has only ten pins. The remaining four cannot be reached.
- The wheel itself is on the normal inputs WHA and WHB.
- There is a separate HAL component for the display and the button logic: [nvmpg.c](../../LinuxCNC/components/NVMPG/nvmpg.c). A wiring example is [remora-nv-mpg.hal](../../LinuxCNC/remora-ec500/remora-nv-mpg.hal).
- If the board detects a transmission error or an overrun, all buttons count as released. However, a corrupted byte without a detectable error can look like a different button, or a release can get lost. Do not rely on these buttons for safety-critical functions.

A **simple handwheel** with an axis selector switch and a step selector switch does not need this module. In that case the switch is set to `STD`, and all signals are normal inputs (data bits 20 to 30 in section 5.2).

### 4.11 What is read but has no effect

| Key | Where | What happens |
|---|---|---|
| `Modifier` | `Digital Pin` | wrong spelling locks, correct spelling changes nothing |
| `Max RPM` | `Spindle PWM` | any value is accepted and not used |
| `Frequency` | thread `DMA` | is not used |
| `Data Bit` | `Encoder`, `QDC` without `Index Pin` | is checked and not used |
| `Comment` | everywhere | description only |

## 5. Terminals of the EC500

The assignment of terminal to pin comes from the template [ec500-rt1052-DMA.txt](../../LinuxCNC/remora-ec500/ec500-rt1052-DMA.txt), which goes back to the original project. It has not been measured terminal by terminal on the board. Check every terminal you use individually before you switch on drives.

The data bits are a convention of the template. You may assign different ones, but then you must adapt your HAL file.

### 5.1 Axes

| Axis on the housing | Joint | `Step Pin` | `Direction Pin` |
|---|---|---|---|
| X | 0 | `P1_22` | `P1_17` |
| Y | 1 | `P1_24` | `P1_31` |
| Z | 2 | `P1_18` | `P1_25` |
| A | 3 | `P1_27` | `P1_21` |
| B | 4 | `P1_16` | `P1_23` |
| C | 5 | `P1_20` | `P1_19` |

There are four terminals per axis: pulse + and −, direction + and −. They are intended for drives with a differential input (Manual). The manual does not give a voltage.

### 5.2 Inputs

| Terminal | Pin | Data Bit | Note |
|---|---|---|---|
| FHA | `P3_26` | 0 | |
| FHB | `P4_30` | 1 | |
| SRO | `P3_22` | 2 | |
| SJR | `P4_24` | 3 | spelled "SRJ" in the template |
| IN01 | `P3_25` | 4 | |
| IN02 | `P4_13` | 5 | |
| IN03 | `P4_14` | 6 | |
| IN04 | `P3_24` | 7 | |
| IN05 | `P3_18` | 8 | |
| IN06 | `P4_31` | 9 | |
| IN07 | `P4_27` | 10 | |
| IN08 | `P3_21` | 11 | |
| IN09 | `P3_19` | 12 | |
| IN10 | `P3_20` | 13 | |
| IN11 | `P4_00` | 14 | |
| IN12 | `P3_23` | 15 | |
| IN13 | `P4_28` | 16 | |
| IN14 | `P4_15` | 17 | |
| IN15 | `P4_25` | 18 | |
| IN16 | `P4_09` | 19 | |
| WHA | `P3_16` | 20 | Handwheel, channel A |
| WHB | `P3_17` | 21 | Handwheel, channel B |
| TX/BIN | `P4_26` | 22 | Handwheel, axis selection B |
| RX/CIN | `P4_23` | 23 | Handwheel, axis selection C |
| XIN | `P4_22` | 24 | Handwheel, axis selection X |
| YIN | `P4_21` | 25 | Handwheel, axis selection Y |
| ZIN | `P4_20` | 26 | Handwheel, axis selection Z |
| AIN | `P4_19` | 27 | Handwheel, axis selection A |
| X100IN | `P4_18` | 28 | Handwheel, step ×100 |
| X10IN | `P4_17` | 29 | Handwheel, step ×10 |
| EP | `P4_16` | 30 | Handwheel, E-stop button |
| INDEX | `P3_27` | 31 | Terminal at the spindle |

- IN01 to IN16 are active when the terminal is connected to `COM-`. Around 6 mA flow (Manual, current calculated). Switches to `COM-` and NPN sensors are suitable.
- Three-wire NPN sensor: brown to `COM+`, black to the input, blue to `COM-`. The photo and the circuit diagram in the manual contradict each other here. This information follows the circuit diagram.
- FHA, FHB, SRO, SJR and INDEX also switch to `COM-`. The manual does not give a voltage or a current.

> **Warning:** The E-stop button on the handwheel (EP) is only a normal input. It runs through the board, the network and LinuxCNC. If the handwheel is unplugged, it has no effect. It does not replace an electrical E-stop.

### 5.3 Outputs

| Terminal | Pin | Data Bit | Connection |
|---|---|---|---|
| OT01 | `P3_12` | 0 | Spindle terminal |
| OT02 | `P3_13` | 1 | Spindle terminal |
| OT03 | `P4_07` | 2 | Spindle terminal |
| OT04 | `P4_08` | 3 | Spindle terminal |
| OT05 | `P4_06` | 4 | Spindle terminal |
| OT06 | `P3_15` | 5 | Connector `OUTPUT`, pin 2 |
| OT07 | `P4_05` | 6 | Connector `OUTPUT`, pin 10 |
| OT08 | `P3_14` | 7 | Connector `OUTPUT`, pin 3 |
| OT09 | `P4_12` | 8 | Connector `OUTPUT`, pin 11 |
| OT10 | `P4_03` | 9 | Connector `OUTPUT`, pin 4 |
| OT11 | `P4_11` | 10 | Connector `OUTPUT`, pin 12 |
| OT12 | `P4_02` | 11 | Connector `OUTPUT`, pin 13 |
| OT13 | `P4_10` | 12 | Connector `OUTPUT`, pin 6 |
| OT14 | `P4_01` | 13 | Connector `OUTPUT`, pin 14 |
| OT15 | `P4_04` | 14 | Connector `OUTPUT`, pin 7 |
| OT16 | `P4_29` | 15 | Connector `OUTPUT`, pin 15 |

- The pins of the `OUTPUT` connector were read from figure 2-7 in the manual (p. 11). Only pins 1 and 9 are numbered there, the rest is counted. `COM+` is on pins 1 and 9, `COM-` on pins 5 and 8. Measure before you connect anything.
- The outputs only switch to ground and do not supply any voltage themselves. An older manual gives a maximum of 100 mA per output. This has not been tested on the board.

> **Warning:** The `OUTPUT` connector looks like the handwheel connector `MPG`, but carries 24 V on pins 1 and 9. Never plug a handwheel in there.

### 5.4 Spindle and power supply

| Terminal | Meaning |
|---|---|
| `VSO` | Speed 0 to 10 V, module `Spindle PWM`, pin `P2_00` |
| `GND` / `24V` | Supply of the board |
| `COM-` / `COM+` | Supply of the inputs and outputs |

- Order on the spindle terminal from the left: `VSO`, `INDEX`, `COM-`, `OT1` to `OT5`. **Next to `VSO` is `INDEX`, not ground.**
- Both supplies are required. A shared 24 V power supply unit with at least 50 W is allowed (Manual).

## 6. HAL component

Source: [remora-eth-3.0.c](../../LinuxCNC/components/Remora-eth/remora-eth-3.0.c). The firmware and the component must be from the same revision. If they use a different protocol, the machine is not enabled. The component cannot detect different revisions with the same protocol. With a different protocol, `remora.version-error` becomes 1 in most cases. With very old firmware, the component does not recognize the reply. Then the pin stays 0, and the component reports "no reply from the board".

### 6.1 Loading

```text
loadrt remora-eth-3.0 PRU_base_freq=100000
```

| Parameter | Values | Default | Meaning |
|---|---|---|---|
| `ctrl_type` | `p` or `v` per joint | `p` | Position or velocity command, for example `ctrl_type=p,p,v` |
| `PRU_base_freq` | 40000 to 500000 | 40000 | highest step frequency in Hz that LinuxCNC demands |
| `ip_addr` | IP address | `10.10.10.10` | Address of the board. The firmware always uses this fixed address |
| `reply_timeout_us` | 50 to 2000 | 250 | Waiting time for a reply in µs. The component limits it to half the servo period and reports this |

- `PRU_base_freq` changes nothing on the board. Set the value to the highest frequency of your fastest axis, so 100000 for `Step Length` 5 and `Step Space` 5.
- The value applies to all axes together. An axis with a lower limit needs its own `maxvel`: at most its step frequency divided by its `scale`, always as a positive number, even if `scale` is negative. Keep `MAX_VELOCITY` in the INI below that.
- If even the fastest axis makes less than 40 kHz, for example with 20 / 20 µs or with the old software `Stepgen`, leave the value at 40000 and limit each axis with `maxvel`.
- `reply_timeout_us` should be at most a quarter of the servo period.
- `PRU_base_freq` or `reply_timeout_us` out of range, or a wrong `ctrl_type`: the component does not load.

### 6.2 Functions

| Function | Task |
|---|---|
| `remora.read` | reads positions, inputs and state from the board |
| `remora.update-freq` | calculates the step frequencies |
| `remora.write` | sends frequencies, outputs and enables |

Order in the servo thread:

```text
addf remora.read                servo-thread
addf motion-command-handler     servo-thread
addf motion-controller          servo-thread
addf remora.update-freq         servo-thread
addf remora.write               servo-thread
```

### 6.3 General pins

| Pin | Type | Direction | Meaning |
|---|---|---|---|
| `remora.enable` | bit | IN | 1 = connection wanted |
| `remora.reset` | bit | IN | Change from 0 to 1 starts the connection |
| `remora.motion-enabled` | bit | IN | must be connected to `motion.motion-enabled`. Default 0 |
| `remora.status` | bit | OUT | 1 = connected and enabled |
| `remora.unhome` | bit | OUT | Pulse that clears the homing |
| `remora.position-lost` | bit | OUT | 1 = position no longer reliable, home again |
| `remora.config-error` | bit | OUT | 1 = error in the configuration, lock reason 1 to 9 |
| `remora.version-error` | bit | OUT | 1 = board replies with a different protocol version |
| `remora.board-locked` | bit | OUT | 1 = board is locked |
| `remora.board-state` | u32 | OUT | State of the board, section 7.1 |
| `remora.lock-reason` | u32 | OUT | Lock reason, section 7.2 |
| `remora.lock-module` | u32 | OUT | faulty module, counted from 1, 0 = no module |
| `remora.reset-cause` | u32 | OUT | Cause of the last restart, section 7.3 |
| `remora.late-fills` | u32 | OUT | DMA buffers filled too late since power-on, at most 255 |

### 6.4 Pins and parameters per joint

`N` is 0 to 5. All six joints are always present, even if you use only three.

| Name | Type | Direction | Meaning |
|---|---|---|---|
| `remora.joint.N.enable` | bit | IN | Enable the axis |
| `remora.joint.N.homed` | bit | IN | Axis is homed. Default 1 |
| `remora.joint.N.pos-cmd` | float | IN | Commanded position |
| `remora.joint.N.vel-cmd` | float | IN | Commanded velocity, present only with `ctrl_type` `v` |
| `remora.joint.N.pgain` | float | IN | Gain of the position correction, default 1.0 |
| `remora.joint.N.ff1gain` | float | IN | Velocity feedforward, default 1.0 |
| `remora.joint.N.deadband` | float | IN | Deviation that is not corrected. Default 0 = one step |
| `remora.joint.N.freq-cmd` | float | OUT | calculated step frequency in Hz |
| `remora.joint.N.pos-fb` | float | OUT | Actual position from the steps that were output |
| `remora.joint.N.counts` | s32 | OUT | Step counter |
| `remora.joint.N.scale` | float | Parameter RW | Steps per machine unit, default 1.0. 0 becomes 1.0 |
| `remora.joint.N.maxaccel` | float | Parameter RW | Acceleration in units/s², default 1.0, 0 = unlimited |
| `remora.joint.N.maxvel` | float | Parameter RW | Velocity in units/s, 0 = limited only by `PRU_base_freq` |

- **Always set `maxaccel`.** The default 1.0 is very slow. Choose a value slightly above `MAX_ACCELERATION` from the INI, the examples use 10 % more.
- `pgain` = 0 switches the position correction off. The examples use 10.
- `pos-fb` is not a measured value from the axis. Only what the board has output counts. LinuxCNC does not see lost steps of the motor.

### 6.5 Inputs and outputs, spindle, encoder

| Pin | Type | Direction | Meaning |
|---|---|---|---|
| `remora.input.00` to `remora.input.31` | bit | OUT | Inputs by data bit |
| `remora.input.00.not` to `remora.input.31.not` | bit | OUT | the same inputs inverted |
| `remora.output.00` to `remora.output.15` | bit | IN | Outputs by data bit |
| `remora.SP.0` to `remora.SP.3` | float | IN | Setpoints, 0 to 100 % for `Spindle PWM` |
| `remora.PV.0` to `remora.PV.3` | float | OUT | Counts of the encoders |
| `remora.NVMPGinput.0` to `remora.NVMPGinput.9` | bit | OUT | Buttons of the NVMPG handwheel |

> **Warning:** Without a connection and when the board is locked, the inputs keep their last value. Evaluate them only while `remora.status` is 1. A switch that is pressed while the connection is lost goes unnoticed.

**Diagnostic values in `remora.PV`:** The firmware uses slots without an encoder for its own values. It fills the free slots from `remora.PV.3` downwards in this order:

| Order | Value | Without an encoder in |
|---|---|---|
| 1 | DMA buffers filled too late | `remora.PV.3` |
| 2 | longest fill time of a DMA buffer in µs | `remora.PV.2` |
| 3 | longest processing time in the network part in µs | `remora.PV.1` |
| 4 | number of corrections to step and direction pins | `remora.PV.0` |

If an encoder occupies a slot, the values move along. With an encoder on `PV[i]` 3, the first value is in `remora.PV.2`.

For buffers filled too late, `remora.late-fills` is better. The pin is always the same, and the value is kept across a restart.

### 6.6 These connections are mandatory

| From | To | Why |
|---|---|---|
| `iocontrol.0.user-enable-out` | `remora.enable` | Switch the connection on |
| `iocontrol.0.user-request-enable` | `remora.reset` | Start the connection |
| `remora.status` | `iocontrol.0.emc-enable-in` | LinuxCNC goes into E-stop if the board does not enable |
| `motion.motion-enabled` | `remora.motion-enabled` | Without this connection, the component ends the enable as soon as an axis is enabled |
| `joint.N.amp-enable-out` | `remora.joint.N.enable` | Enable the axis. **Never set it permanently to 1 with `setp`** |
| `joint.N.motor-pos-cmd` | `remora.joint.N.pos-cmd` | Commanded position |
| `remora.joint.N.pos-fb` | `joint.N.motor-pos-fb` | Actual position |
| `joint.N.homed` | `remora.joint.N.homed` | So that the component knows whether the axis is still homed |
| `remora.unhome` | `halui.joint.N.unhome` | Clears the homing after a loss of position |

In addition, `scale` and `maxaccel` for each joint used.

In the INI, `HALUI = halui` must be under `[HAL]` and `NO_FORCE_HOMING = 0` under `[TRAJ]`. Otherwise programs run even without homing again.

Example for one axis. The values from the INI file have the same names as in the example [remora-ec500.hal](../../LinuxCNC/remora-ec500/remora-ec500.hal), where it is written out for three axes:

```text
loadrt [KINS]KINEMATICS
loadrt [EMCMOT]EMCMOT servo_period_nsec=[EMCMOT]SERVO_PERIOD num_joints=[KINS]JOINTS
loadrt remora-eth-3.0 PRU_base_freq=100000
loadrt not names=remora-not-ok

addf remora.read                servo-thread
addf remora-not-ok              servo-thread
addf motion-command-handler     servo-thread
addf motion-controller          servo-thread
addf remora.update-freq         servo-thread
addf remora.write               servo-thread

net user-enable-out      iocontrol.0.user-enable-out     => remora.enable
net user-request-enable  iocontrol.0.user-request-enable => remora.reset
net remora-status        remora.status => iocontrol.0.emc-enable-in remora-not-ok.in
net remora-fault         remora-not-ok.out => joint.0.amp-fault-in
net motion-enabled       motion.motion-enabled => remora.motion-enabled

setp remora.joint.0.scale     [JOINT_0]SCALE
setp remora.joint.0.maxaccel  [JOINT_0]STEPGEN_MAXACCEL
setp remora.joint.0.maxvel    [JOINT_0]STEPGEN_MAXVEL
setp remora.joint.0.pgain     [JOINT_0]PGAIN

net j0pos-cmd  joint.0.motor-pos-cmd  => remora.joint.0.pos-cmd
net j0pos-fb   remora.joint.0.pos-fb  => joint.0.motor-pos-fb
net j0enable   joint.0.amp-enable-out => remora.joint.0.enable
net j0homed    joint.0.homed          => remora.joint.0.homed
net unhome     remora.unhome          => halui.joint.0.unhome
```

The connection via `remora-not-ok` to `joint.N.amp-fault-in` is not mandatory, but recommended. LinuxCNC then stops already in the servo thread and not only via `iocontrol`.

### 6.7 Examples for inputs and outputs

Home switch on IN14, spindle with at most 24000 rpm on `VSO`, clockwise rotation via OT01:

```text
net x-home  remora.input.17 => joint.0.home-sw-in

loadrt mux2 names=spindle-select
loadrt scale names=spindle-percent
addf spindle-select servo-thread
addf spindle-percent servo-thread
setp spindle-select.in0 0
setp spindle-percent.gain 0.0041666667
net spindle-on    spindle.0.on            => spindle-select.sel
net spindle-rpm   spindle.0.speed-out-abs => spindle-select.in1
net spindle-set   spindle-select.out      => spindle-percent.in
net spindle-duty  spindle-percent.out     => remora.SP.0
net spindle-cw    spindle.0.forward       => remora.output.00
```

`gain` is 100 divided by the maximum speed. `mux2` keeps the setpoint at 0 as long as the spindle is off. Without it, even an S word before M3 can put a voltage on the VFD. OT01 here switches the "clockwise rotation" input (often `FWD`) on the VFD. If your VFD also needs a start signal or counterclockwise rotation, use separate outputs for this with `spindle.0.on` and `spindle.0.reverse`. This example was put together from the pin descriptions and has not been run.

### 6.8 Behavior on enable and on errors

Verified in the code and simulated on the PC. On the hardware, only the enable and the stop on "Machine off" have been tested.

| Event | What happens |
|---|---|
| E-stop is reset, board does not reply | The component gives up after 50 cycles, `remora.status` stays 0. Reset the E-stop again |
| `joint.N.enable` or `motion-enabled` is already 1 before `status` is 1 | The connection is refused |
| `joint.N.enable` is 1 while `motion-enabled` is 0 | The enable ends for all axes |
| An axis is disabled while moving | The enable ends for all axes. Stop without a ramp, position counts as lost. Steps in the DMA buffer continue for around 2 ms |
| Three read replies or three write acknowledgements in a row are missing | `remora.status` goes to 0, LinuxCNC into E-stop |
| The board no longer receives valid commands | After the time limit from section 8.2, it ends the enable itself: outputs logically 0, spindle 0 %, no new steps. Steps that are already in the DMA buffer are still output, for at most around 2 ms |
| Board restarts | Position counts as lost |

**Position lost:** `remora.position-lost` becomes 1. The component sends pulses to `remora.unhome` until the joints in use are no longer homed. Wait until the homing has been cleared. Then reset the E-stop in LinuxCNC once more, switch the machine on and home again. If `joint.N.homed` is not connected, `position-lost` stays set until LinuxCNC is restarted.

## 7. States, lock reasons and restart causes

The detailed text is in the messages of the board. LinuxCNC must be closed for this:

```text
python3 tools/board_meldungen.py
```

### 7.1 State: `remora.board-state`

| Number | Meaning |
|---|---|
| 0 | starting, or no connection yet |
| 1 | waiting for LinuxCNC |
| 2 | ready |
| 3 | enabled |
| 4 | locked, see `remora.lock-reason` |

### 7.2 Lock reasons: `remora.lock-reason`

A lock ends only with a restart. Until then there are no steps, and LinuxCNC does not get an enable.

| Number | Meaning | Remedy |
|---|---|---|
| 0 | not locked | – |
| 1 | JSON not readable | Check brackets, commas and quotation marks. No text after the last brace |
| 2 | JSON too large for the memory | Shorten comments and modules |
| 3 | no usable configuration: nothing stored, unknown or duplicate key at the top level, `Board` is not a text, `Modules` is missing or empty | Upload a configuration or correct the top level. Normal after the first flashing |
| 4 | safe mode after three crashes in a row | Read the messages, upload a correct configuration or switch the power off and on |
| 5 | wrong entry in `Threads` | Section 3 |
| 6 | module without `Thread` or `Type`, or with a wrong one | Section 4.1, module according to `remora.lock-module` |
| 7 | wrong value, missing or unknown key in a module | Table of the module, module according to `remora.lock-module` |
| 8 | pin not possible for `QDC` | Use a pin from section 4.9, check `Board` |
| 9 | something assigned twice or pin reserved | Look for the duplicate pin, joint, data bit, slot or thread, section 4.3 |
| 16 | watchdog does not start | Switch the power off and on. If it persists, the board or the firmware is faulty |
| 17 | configuration upload in progress, replaces any other reason | wait, the board restarts afterwards |
| 18 | no identifier generated for this start | Switch the power off and on. If it persists, the board or the firmware is faulty |
| 19 | DMA step output cannot be stopped | **De-energize the drives**, then switch the power off and on and read the messages |

The numbers 10 to 15 do not exist. `remora.config-error` is 1 for reasons 1 to 9.

### 7.3 Restart causes: `remora.reset-cause`

| Number | Meaning | Remedy |
|---|---|---|
| 0 | unknown | Read the messages |
| 1 | power-on or reset pin | normal. During operation: check the power supply |
| 2 | watchdog, the firmware was stuck | Read the messages (`--teil vorher`, "before") and report it |
| 3 | protection of the DMA step output: buffer filled too late | Watch `remora.late-fills`, read the messages and report it |
| 4 | software: crash, internal error or debug probe | Read the messages and report it |
| 5 | new configuration stored | normal |
| 6 | upload aborted, old configuration remains | Note the error message of the upload script, upload again |
| 7 | timeout during the upload | Check the cable and the network, upload again |
| 8 | other: temperature, JTAG or another watchdog of the processor | Check the cooling and any connected debug probe |

After every restart during operation: home again, and find the cause first.

## 8. Fixed values

These values are fixed in the firmware. The JSON file cannot change them.

### 8.1 Network

| What | Value |
|---|---|
| IP address of the board | `10.10.10.10` |
| Netmask | `255.255.255.0` |
| Gateway | `10.10.10.1` |
| UDP 27181 | Data between LinuxCNC and the board, the PC also sends from 27181 |
| UDP 27182 | Display of the NVMPG handwheel |
| UDP 27183 | Messages of the board, only without a LinuxCNC connection and without an upload |
| UDP 69 | Upload of the configuration (TFTP) |

> **Warning:** The board has no access protection. Any computer on the same network can address it. Connect it directly to a dedicated network port of the CNC computer. Two boards on the same network interfere with each other because both have the same address.

As long as an enable is active, the board accepts commands only from the computer that started it.

### 8.2 Times

| What | Value |
|---|---|
| Connection counts as lost | 5 ms, rounded up to whole servo periods, then with the next period without a valid command. At 1 kHz this is the sixth, at 250 Hz the third |
| Watchdog for DMA and servo thread | 10 ms, during the upload 1500 ms. If this change does not work, it is off during the upload |
| Monitoring of the main loop | 500 ms |
| Timeout during the upload | 10 s without a new packet |
| Restart after the upload | 3.5 s after the last acknowledgement. If the PC repeats the last packet, this is extended, to at most 10 s after storing |
| Safe mode | after three crashes in a row if no run reaches 5 s |
| Network chip does not respond | restart after 10 s, at most three times in a row |

### 8.3 Memory

| What | Value |
|---|---|
| Storage location of the configuration | Flash from `0x200000` |
| Storage slots | two. If an upload is aborted before storing, the previous configuration is kept |
| Size of the JSON | at most 7677 bytes |

## 9. Changes compared with the original

Compared with revision `8d44d17` of the original project. Derived from the code. The bug fixes are listed in [CHANGES.md](../../CHANGES.md).

### 9.1 Check before switching over

- Always change the firmware and the HAL component together.
- New in your own HAL file: `remora.motion-enabled`, `remora.joint.N.homed` and `remora.unhome` must be added, see section 6.6.
- Check your own JSON file with the test from section 2.5. What used to be skipped silently now locks.
- Specify `Dir Setup` and `Dir Hold` explicitly.
- Check `PGAIN` in the INI: a 0 now acts as 0.

### 9.2 Configuration

| Topic | Original | v11 |
|---|---|---|
| Wrong, unknown or duplicate key | was skipped | locks the board |
| Pin, joint or data bit assigned twice | was accepted | locks the board |
| `Index Pin` without `Data Bit` | was accepted | locks the board |
| No configuration stored | ran with a default for three axes | stays locked |
| Size of the JSON | only a rough check of the length field | at most 7677 bytes |
| Frequencies of the threads | free | limits from section 3 |
| Upload | at any time | only without a LinuxCNC connection, then restart |

### 9.3 Motion

| Topic | Original | v11 |
|---|---|---|
| Software `Stepgen` | up to the frequency of `Base` | at most half |
| Disabled axis, `DMAstepgen` | pins low immediately | pins low after about 4 ms |
| DMA buffer filled too late | kept running | stop and restart |
| Crash of the firmware | stayed halted | stops the step output and restarts |
| Restart of the board or stop of the enable while moving | homing remained valid | homing is cleared |
| `joint.N.enable` already 1 before "Machine on" | was accepted | no connection |

### 9.4 HAL and network

| Topic | Original | v11 |
|---|---|---|
| `pgain` or `ff1gain` = 0 | became 1.0 | counts as 0 |
| Waiting time for a reply | up to 200 ms | 250 µs, adjustable |
| What keeps the connection alive | reading and writing | only writing |
| Sender of commands | anyone | only one per enable |
| Free `remora.PV.i` | 0 | diagnostic values |
| Messages of the board | serial only | also over the network |

New parameters when loading: `ip_addr` and `reply_timeout_us`.

New pins: `motion-enabled`, `unhome`, `position-lost`, `config-error`, `version-error`, `board-locked`, `board-state`, `lock-reason`, `lock-module`, `reset-cause`, `late-fills` and per joint `homed`. New parameter per joint: `maxvel`.
