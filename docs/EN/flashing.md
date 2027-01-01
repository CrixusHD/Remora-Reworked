# Flashing the EC500 with Remora

**Use at your own risk.** Flashing can make your board permanently unusable. No warranty and, to the extent permitted by law, no liability for any harm or loss, see [README](../../README.md#use-at-your-own-risk).

"Flashing" means: the firmware, that is the program on the board, is replaced by another one. After that the EC500 no longer understands Mach3, but LinuxCNC with Remora instead.
This guide takes you from "the board is on the table" to "the board reports its new version". After that, continue with [Installing Remora with LinuxCNC](installation.md).

**Who this is for:** You have an EC500, you can use a terminal and you have never flashed a microcontroller before.

> **Status of the firmware**
> - The hardware test is **not finished**. The current version `reworked-v11` is **not released for machining**.
> - So far only its predecessor `ki-update-v11` has been flashed and operated, on one single board, an EC500 v5. The program code is the same, only the version text is different. Everything marked as tried here comes from that version.

**How certain each statement is:**

| Mark | Meaning |
|---|---|
| **[tried]** | done this way on our EC500 v5 |
| **[documented]** | stated in the source code or in the linked documentation, not checked separately on the board |
| **[Forum]** | report from the [LinuxCNC forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board), not verified by us |
| **[untested]** | derived, not tried yet |

## 1. Which chip do you have?

Boards with different processors are sold under the name EC500. This is not necessarily marked on the outside. Disconnect the board from power, unplug all connectors, open the housing and read the marking on the square processor, number 1 in the picture below.

| Marking starts with | Processor | Does this firmware fit? |
|---|---|---|
| `MIMXRT1052` | NXP i.MX RT1052 | yes, tried on one EC500 v5 |
| `STM32F407` | ST STM32F407 | **no, do not flash.** What we know about this board: [Remora-STM32F407-cpp](../../Remora-STM32F407-cpp/README.md) |
| anything else | unknown | no, do not flash |

![EC500 from above, network socket at the top, four parts framed in yellow](../images/ec500-board.jpg)

Our board, marked `IMXR_EC500`, 2023-05-18:

| Number in the picture | Part |
|---|---|
| 1 | Processor, here `MIMXRT1052CVL5B` |
| 2 | Flash memory, here Winbond `25Q32JVSIQ` with 4 MB |
| 3 | Programming connector `P1` |
| 4 | Network socket |

If your board looks different, do not assume that this guide applies to it.

**Other boards with RT1052:** The code also contains NVEM and EC300. They are **untested** with this firmware, and this guide does not apply to them.
The NVEM v5 has a risk of its own: if the board has only 2 MB of flash memory, uploading the configuration probably overwrites the firmware (calculated from the code, not tried). Our EC500 v5 has 4 MB.

## 2. What you need

| Part | Note |
|---|---|
| EC500 with RT1052 | see step 1 |
| Programmer | Small USB device that writes to the flash memory. Ours is of the type **CMSIS-DAP/DAPLink**, USB ID `0d28:0204` **[tried]** |
| Wires from the programmer to the board | for `SWDIO` (data), `SWCLK` (clock) and `GND` (ground). Keep them short |
| A jumper | Plug-on jumper or short wire for two pins, see step 4 |
| 24 V power supply | The manual requires at least 50 W and both connections: `GND`/`24V` and `COM-`/`COM+` |
| PC with Windows or Linux | plus Python and the program `pyocd`, see step 5 |
| Network cable | for the check in step 8 |

**Our programmer:** a small USB stick, sold as "CMSIS DAP/DAPLink Emulator" ([example on AliExpress](https://de.aliexpress.com/item/1005003082135696.html)). The names of its pins according to the product photo:

| Marking on the programmer | Signal | Use |
|---|---|---|
| `TCK/CK` | `SWCLK` (clock) | to the board |
| `TMS/IO` | `SWDIO` (data) | to the board |
| `GND` | ground | to the board |
| `3V3`, `5V` | voltage from the programmer | do not connect, the board has its own power supply |

The pins on the other side (`TDO`, `nRST`, `U_TX`, `U_RX`) are normally not needed for SWD. Other versions may have a different pinout: the marking on your device is what counts.

**Other programmers [Forum]:** Several users have flashed boards of this family with an ST-Link V2, some converted to CMSIS-DAP, some unmodified. Others could not get a connection with CMSIS-DAP devices they had bought.

## 3. Safety

> **Before you start**
> - **Disconnect the drives and the spindle from power**, ideally remove the board and flash it on the table. As long as no firmware with a valid configuration is running, the state of the outputs is not defined.
> - If a Z axis can drop without power, support it first.
> - An E-stop button that is only connected to the board is not a power cut-off.
> - Only connect or disconnect wires and the jumper when the board is **without power**.

**The manufacturer's firmware is overwritten.** After that the board no longer works with Mach3. We do not have a file to restore it.

**Back it up first?** We did not manage to do this, so do not count on it:
- With the jumper in place, simple reading (`savemem` in `pyocd`) gave us only a pattern instead of the real content. There was **no error message**. **[tried]**
- An owner of an EC300 gives a command for making a backup, without the jumper in place. ([Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370)) Whether this works on the EC500 and whether such a backup can be written back has not been tried.

## 4. Connection and boot jumper

**What is the jumper for?** When it is switched on, the processor looks at certain pins. If the jumper is in place, it does not start the firmware from the flash memory but waits in its permanently built-in boot program. This is how the programmer gets access to it.

**What gets bridged:** `3V3` and `BOOT_M0`. These are two neighbouring pins on the programming connector `P1`. **[tried]**

> **Measure before you bridge:** Disconnect the programmer and the jumper, switch the board on and measure from `GND` to `3V3` with a multimeter (DC voltage). It must be about 3.3 V, on ours it was 3.31 V. **[tried]** If your value is clearly different, do not bridge. Do not let the probe slip onto a neighbouring pin. Then disconnect the board from power again.

**Where the connector is:** next to the network socket. It cannot be reached from the outside as delivered, so the housing has to be opened. We cut a hole into the cover so that the connector stays within reach.

> **If you cut a hole as well:** Take the board out first. Metal chips on the board cause short circuits. Deburr the edge and check that no pin touches it.

**The pins** are marked on the board, in this order:

```text
Network socket |  GND   SCK   SWD   PRO_B   3V3   BOOT_M0  | mounting hole
                                             └── jumper ──┘
```

From the network socket to the corner of the board:

| Marking | Meaning | Where to |
|---|---|---|
| `GND` | Ground | `GND` on the programmer |
| `SCK` | Clock | `SWCLK` on the programmer, `TCK/CK` on ours |
| `SWD` | Data | `SWDIO` on the programmer, `TMS/IO` on ours |
| `PRO_B` | Purpose not clarified | leave unconnected |
| `3V3` | 3.3 V | Jumper to `BOOT_M0`, only for flashing |
| `BOOT_M0` | Boot pin, the outermost one next to the mounting hole | Jumper to `3V3`, only for flashing |

`P1` is the name of the connector, not a marking for the first pin. So go by the names, not by numbers. If your board is marked differently, stop here.

> **Warning: never guess pins.**
> - A jumper between 3.3 V and ground is a short circuit. It can destroy the board.
> - Do not copy a pinout from another board. An owner of an EC300 reports a 4-pin header **without** 3.3 V that had a different pinout than expected. ([Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370))
> - The programmer also has its own pinout. Connect by name as in the table above (`SWD` on the board to `SWDIO` on the programmer), never by pin number.

**Power supply:** The board runs from its own 24 V power supply. Only three wires go from the programmer to the board: `SWDIO`, `SWCLK` and `GND`. Its voltage pins (`3V3`, `5V`) stay unconnected. **[tried]**

**The whole procedure in short. [tried]** The exact steps are in step 7:

1. Power off
2. Fit the jumper
3. Power on
4. Flash, the jumper stays in place while you do this
5. Power off
6. Remove the jumper
7. Power on

**The forum partly describes it differently:** There the jumper is removed again right after switching on, before flashing (EC500: [post of 21.06.2026](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2360), EC300: [post of 23.12.2026](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370)).
We fitted the jumper every time we flashed and left it in place. Whether the EC500 can also be flashed without it, we have not tried. Leave it in place while flashing: if you remove a jumper while the board is switched on and you slip, you can cause a short circuit.

## 5. Installing pyocd

`pyocd` is a free program that talks to the processor through the programmer. Version 0.47.0 has been tried, it needs Python 3.9 or later.

### Windows

1. Install Python from [python.org](https://www.python.org/downloads/) if it is missing. To check, in PowerShell:
   ```powershell
   py --version
   ```
   You see, for example, `Python 3.13.1`.
2. Install `pyocd`:
   ```powershell
   py -m pip install pyocd==0.47.0
   ```
   At the end it says `Successfully installed …`, including `pyocd-0.47.0`.
3. Check:
   ```powershell
   py -m pyocd --version
   ```
   You see `0.47.0`.

On Windows, `py -m pyocd …` works even if the command `pyocd` on its own is not found.

### Linux

The commands apply to Debian 12 and 13. There, Python add-ons belong in an environment of their own, and the system refuses a direct `pip install`. On our Linux computer `pyocd` is also in such an environment, but the commands here are **[untested]**.

1. Install:
   ```bash
   sudo apt install python3-venv
   python3 -m venv ~/pyocd-env
   ~/pyocd-env/bin/pip install pyocd==0.47.0
   ~/pyocd-env/bin/pyocd --version
   ```
   At the end it says `0.47.0`.
2. **Allow access to the programmer.** Without this rule only `root` may access the USB device. We needed it. **[tried]**
   ```bash
   sudo tee /etc/udev/rules.d/60-daplink.rules > /dev/null <<'END'
   SUBSYSTEM=="usb", ATTR{idVendor}=="0d28", ATTR{idProduct}=="0204", MODE="0660", GROUP="dialout"
   SUBSYSTEM=="hidraw", ATTRS{idVendor}=="0d28", ATTRS{idProduct}=="0204", MODE="0660", GROUP="dialout"
   END
   sudo udevadm control --reload-rules
   ```
   For a different programmer, look up the ID with `lsusb` (`ID 0d28:0204`) and replace it in both lines. Ready-made rules for many devices are available from [pyocd](https://github.com/pyocd/pyOCD/tree/main/udev).
3. Your user must be in the group `dialout`:
   ```bash
   id -nG
   ```
   If `dialout` is missing from the output: `sudo usermod -aG dialout "$USER"`, then log out and log in again.
4. Unplug the programmer from USB and plug it in again.

### Does pyocd find the programmer?

Plug only the programmer into the PC, the board is not needed for this:

| System | Command |
|---|---|
| Windows | `py -m pyocd list` |
| Linux | `~/pyocd-env/bin/pyocd list` |

You see a table with the columns `#`, `Probe/Board`, `Unique ID` and `Target`, and your programmer in it. If it says `No available debug probes are connected`, continue with the table in step 9.

## 6. The right file

The firmware is in the folder `Firmware/` of this repository. Which file is the valid one is stated in [Firmware/README.md](../../Firmware/README.md), together with its checksum (`SHA256`). When this guide was written, it was `remora-reworked-rt1052-v11.bin`.

- Do not use an older file, and do not use one with `-dirty` in its name (that is an intermediate state).
- Firmware and HAL component, that is the driver in LinuxCNC, belong together. If you change the firmware, you also change the component: [installation.md](installation.md).

**Compare the checksum.** This is how you detect a damaged file. In the folder of the repository:

Windows, PowerShell:
```powershell
Get-FileHash Firmware\remora-reworked-rt1052-v11.bin -Algorithm SHA256
```
Linux:
```bash
sha256sum Firmware/remora-reworked-rt1052-v11.bin
```
The long number must match `Firmware/README.md` character by character. Upper and lower case do not matter. If it does not match: download the file again, do not flash.

## 7. Flashing

Read this section completely once before you start. The procedure with the jumper is **[tried]**. When exactly the programmer is connected and disconnected is our suggestion.

1. **Power off:** switch off the 24 V at the board. The drives and the spindle are without power, the machine is secured (step 3).
2. **Connect the programmer to the board,** as in step 4. No USB yet.
3. **Fit the jumper,** as in step 4. Compare both pins with the marking on the board once more.
4. **Power on:** switch on the 24 V at the board. The board does not respond on the network now. This is correct, the firmware does not run with the jumper in place.
5. **Plug the programmer into the USB port of the PC.**
6. **Flash,** in the folder of the repository.

   Windows, tried in the shorter form `pyocd flash … --target mimxrt1050_quadspi`. Here `-e sector` is added to make sure that only the necessary areas are erased and the stored configuration is kept:
   ```powershell
   py -m pyocd flash Firmware\remora-reworked-rt1052-v11.bin --target mimxrt1050_quadspi -e sector -v
   ```
   Linux **[tried]**:
   ```bash
   ~/pyocd-env/bin/pyocd flash Firmware/remora-reworked-rt1052-v11.bin --target mimxrt1050_quadspi -e sector --no-reset -v
   ```
   You see a progress bar and, at the end, a line that contains `Erased … bytes`. With v11 it was `3 sectors` and `744 pages`.
   In our case `Error during board uninit` appeared after that. The content on the board was correct anyway, we read it back. **[tried]** If the line with `Erased` is missing or there is a different error before it: continue with step 9.
7. **Power off.**
8. **Disconnect the programmer,** from USB and from the board.
9. **Remove the jumper.**
10. **Power on.** Now the new firmware starts. Step 8 of this guide shows whether it is running.

**What the options mean:**

| Part of the command | Meaning |
|---|---|
| `--target mimxrt1050_quadspi` | Processor and type of flash memory. **The suffix `_quadspi` is necessary:** without it `pyocd` assumes a different type of memory (HyperFlash), and that is not what is on the EC500 **[documented]** |
| `-e sector` | erases only the areas that are rewritten. This is also the default |
| `--no-reset` | does not restart the processor afterwards. Switching the power off and on does that |
| `-v` | shows more messages. Without `-v`, the line with `Erased` is missing in version 0.47.0 **[documented]** |

> **Do not erase the whole memory.** `pyocd erase --chip` and `pyocd flash -e chip` (also `--erase chip`) erase the stored configuration as well. Such commands can be found in the forum.
> The normal command above leaves it alone: firmware and configuration are in separate areas. **[tried]**

**Why disconnect the programmer and remove power from the board?**
- After flashing, the processor stays in an operating mode for developers until the power has been off once.
- A programmer that stays connected is, on the machine, a path for interference from the VFD and the motors into the processor.

## 8. Checking whether it worked

The board always has the fixed address `10.10.10.10`. For the check, the PC you used for flashing is enough. LinuxCNC must not be running during this.

1. Connect the board and the PC directly with a network cable, without a router or switch.
2. Give the network card in the PC a fixed address: `10.10.10.1`, mask `255.255.255.0`, no gateway. For Linux, the commands are in [installation.md, step 2](installation.md). On Windows you do this in the settings under "Network & internet", "Ethernet", "IP assignment".
3. Ping the board. On Windows `ping 10.10.10.10`, on Linux:
   ```bash
   ping -c 4 10.10.10.10
   ```
   You get replies from `10.10.10.10`.
4. **Read the messages of the board,** in the folder of the repository. The script only queries, it does not change anything on the board.

   Windows:
   ```powershell
   py tools\board_meldungen.py
   ```
   Linux **[tried]**:
   ```bash
   python3 tools/board_meldungen.py
   ```

Look for these lines in the part `=== Start (start) ===`:

| Line | Meaning |
|---|---|
| `Version: reworked-v11 (…)` | Version, with the commit in brackets. Which commit it has to be is stated in [Firmware/README.md](../../Firmware/README.md). This is how the file `remora-reworked-rt1052-v11.bin` identifies itself. **This tells you that it worked** |
| `Watchdog: started, timeout 10 ms …` | The monitoring that restarts the board if it hangs is running |
| `No valid configuration in Flash` | No configuration is stored on the board yet |
| `!! E-STOP: reason 3 …` | The board locks itself because of this |

If the same version was already on the board before, the line `Version` tells you nothing. We do not have a simple proof for this case. It is a good sign if `pyocd` got to the line with `Erased` without errors and the board starts normally afterwards.

**The last two lines of the table are not an error the first time.** Without a configuration the board does not move anything, this is intentional. If something else was still in the memory, a different number may appear instead of `3`. The lock is gone as soon as you have uploaded a configuration: [installation.md](installation.md). All numbers are listed in the [configuration reference](configuration-reference.md).

If Remora was already on the board before, it continues to load the old configuration. In that case, check before switching on the drives whether it still fits: [installation.md, "Updating from an older version"](installation.md).

## 9. If it fails

Always first: power off, and only then check the wires and the jumper. "Seen ourselves" means on our EC500 v5. We have not verified anything from the forum, and some of it is about NVEM or EC300.

| What you see | Likely cause | What helps | Source |
|---|---|---|---|
| Linux: `pyocd list` does not find the programmer | No access to the USB device | udev rule from step 5, then plug it in again | seen ourselves |
| `Error during board uninit` at the end, but the line with `Erased` before it | unknown | Continue and check the version (step 8) | seen ourselves, also in the [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=1930) |
| Reading with `savemem` gives only a repeating pattern | With the jumper in place the processor waits in its boot program, the flash memory is not switched on | Not a sign of an error during flashing. Check the version (step 8) | seen ourselves |
| `pyocd` waits with `Waiting for a debug probe to be connected...` | no programmer found | USB cable, a different port, on Linux the udev rule | source code of `pyocd` |
| A CMSIS-DAP device of the brand WCH-Link is not recognized | it is in the wrong operating mode | switch it over with the program "WCH-LinkUtility" | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=1930), NVEM v5 |
| `No ACK`, `Unexpected ACK '0'` or `Get IDCODE error` | Wires wrong, too long or loose; possibly the fitted jumper | Check the pinout, short wires, reliable ground. Flash more slowly: add `-f 500k` or `-f 100k` to the command | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2370), EC500 v5 (error) and EC300 (remedy) |
| With the jumper in place there is no connection at all | not clarified | Power off, compare the wires and the jumper with the marking on the board, start again from the beginning. In the forum, users remove the jumper after switching on. We advise against this: slipping while the board is switched on can destroy it | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2360), EC500 |
| The board seems dead after an attempt | Firmware incomplete | Start again from the beginning with the jumper, several times if necessary. One user revived two boards with a similar procedure | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=2360), EC500 |
| No programmer can access the board | The board may be defective, for one user this was the case | Try a second programmer, then make a claim with the seller | [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board?start=1930) |
| Flashing worked, but no `ping` | Jumper still in place, board was not without power, wrong address on the PC or wrong cable | Repeat step 7 from item 7, check step 8 items 1 and 2 | derived |
| `ping` works, but `Keine Antwort: Board aus, kein Netz, Firmware ohne diese Funktion oder LinuxCNC verbunden …` (No reply: board off, no network, firmware without this function or LinuxCNC connected …) | Usually an older firmware is still running or LinuxCNC is open | Close LinuxCNC. Otherwise flash again | source code of the script |

**If none of this helps:** Write in the [Forum](https://forum.linuxcnc.org/18-computer/44828-remora-ethernet-nvem-ec300-ec500-cnc-board) which board (marking on the chip), which programmer and which command you used, and include the complete output of `pyocd`.

**Did it work?** Continue with [Installing Remora with LinuxCNC](installation.md).
