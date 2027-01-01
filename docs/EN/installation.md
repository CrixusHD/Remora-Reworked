# Installing Remora with LinuxCNC

**Use at your own risk.** No warranty and, to the extent permitted by law, no liability for any harm or loss, see [README](../../README.md#use-at-your-own-risk).

This guide connects an EC500 that is already running Remora to LinuxCNC: from the network cable to the first start **without** drives and spindle.

**Who this is for:** You have flashed the board as described in [Flashing the EC500 with Remora](flashing.md) and you can use a terminal. LinuxCNC is installed, but not yet connected to the board.

> **Status**
> - The hardware test is **not finished**. The current firmware `reworked-v11` is **not released for machining**.
> - So far only its predecessor `ki-update-v11` with the same program code has been used, on one single board, an EC500 v5. NVEM and EC300 are untested.
> - The examples in the folder `LinuxCNC/` have only been checked on a PC, **never on a machine**. They are a starting point, not a finished configuration.

> **Safety**
> - Until the end of this guide, **the drives and the spindle stay without power**. Only the board has power.
> - If a Z axis can drop without power, support it first.
> - The E-stop in LinuxCNC and a button connected to the board work through software. They do **not replace an E-stop that cuts the power to the drives electrically**.

**How certain each statement is:**

| Mark | Meaning |
|---|---|
| **[in use]** | runs this way in our setup with an EC500 v5 |
| **[documented]** | stated in the source code or in the linked documentation, not checked separately on the board |
| **[untested]** | derived, not tried in this form yet |
| **OPEN** | still missing |

## How the parts fit together

```text
PC with LinuxCNC                                 EC500
+--------------------------------+               +------------------------+
| LinuxCNC (plans the motion)    |               | Remora firmware        |
|        |                       |    network    |   |                    |
| HAL file (wires the signals)   |     cable     |   +-- steps ---------> drives
|        |                       |               |   +-- 0-10 V --------> spindle
| Component remora-eth-3.0 <---- 10.10.10.x <--> 10.10.10.10 <---------- switches
+--------------------------------+               +------------------------+
        INI: dimensions, speeds                   JSON: which pin does what
```

- **Firmware:** the program on the board. It generates the step pulses and reads the inputs.
- **HAL component `remora-eth-3.0`:** the driver in LinuxCNC. It exchanges data with the board every millisecond.
- **HAL file** (`.hal`): connects the signals of the driver to LinuxCNC.
- **INI file** (`.ini`): dimensions and speeds of your machine.
- **Configuration of the board** (`.txt`, JSON format): tells the firmware which pin has which task. It is uploaded once and stays stored in the board.

## 1. Requirements

- **LinuxCNC 2.9** in the `uspace` version with a real-time kernel. Ours: Debian 12, LinuxCNC 2.9.10. **[in use]**
- **A separate network card for the board only.** Internet access goes through a second card or Wi-Fi.
- A network cable that connects the PC and the board directly.
- The EC500 with the current firmware ([flashing.md](flashing.md)).
- This repository on the LinuxCNC PC. All commands below run in its main folder unless stated otherwise.

**Check the real-time kernel:**
```bash
uname -v
```
The output must contain `PREEMPT_RT`.

**Install additional packages:**
```bash
sudo apt install linuxcnc-uspace-dev build-essential python3-venv git
```
`linuxcnc-uspace-dev` contains `halcompile`, which compiles the driver ([LinuxCNC documentation](https://linuxcnc.org/docs/2.9/html/hal/comp.html)). **[documented]**

## 2. Setting up the network

The board always has the address `10.10.10.10`. It cannot be changed. The PC needs a different address in the same network, here `10.10.10.1`.

> - Connect the board and the PC **directly**, without a switch or router. The board has no access protection: as long as LinuxCNC is not connected, any PC in the same network can control it or change its configuration.
> - **Never two boards in the same network.** Both have the same address, LinuxCNC could move the wrong machine.
> - If your home network itself uses addresses starting with `10.10.10.`, it must first be changed to a different range.

1. Switch on the board, plug in the cable. Find the name of the network card:
   ```bash
   ip -br address
   ```
   You see a list, the names at the front look like this, for example: `enp3s0`, `eno1`. To find out which one is right, unplug the cable and plug it in again: that card changes between `UP` and `DOWN`.
2. Assign a fixed address. Replace `NAME` with the name you found **[untested]**:
   ```bash
   sudo nmcli connection add type ethernet con-name remora ifname NAME ipv4.method manual ipv4.addresses 10.10.10.1/24 ipv6.method disabled
   sudo nmcli connection up remora
   ```
   The second command reports that the connection was activated. Do not enter a gateway here, otherwise the PC looks for the internet at the board.
   If your system does not manage the card with NetworkManager, enter the same address wherever you normally set up networks.
3. Check:
   ```bash
   ping -c 4 10.10.10.10
   ```
   Expected: four replies and `0% packet loss`. If nothing comes back, the table "Common errors" below helps.

## 3. Installing the driver

**Firmware and HAL component must come from the same state of the repository.** If the protocol is different, LinuxCNC refuses the connection and nothing moves. But not every wrong mix is detected.

1. Take the firmware and the component from the **same download** of this repository. The component in `LinuxCNC/components` always belongs to the firmware file that is listed as current in [Firmware/README.md](../../Firmware/README.md).
2. Close LinuxCNC.
3. Compile and install **[in use]**:
   ```bash
   ( cd LinuxCNC/components/Remora-eth && sudo halcompile --install remora-eth-3.0.c )
   ```
   The command finishes without an error message. If it reports `error`, do not start LinuxCNC.
4. Check that the file is new:
   ```bash
   ls -l /usr/lib/linuxcnc/modules/remora-eth-3.0.so
   ```
   Date and time must be from just now.

**Handwheel:** Only set it up once everything else is working. A handwheel with its own display (NVMPG) needs a second component from `LinuxCNC/components/NVMPG`, an additional HAL file and a larger configuration of the board. Notes on this are in [LinuxCNC/README.md](../../LinuxCNC/README.md).

## 4. Copying and adapting the example

The starting point is `LinuxCNC/remora-ec500/`: EC500, three axes X, Y and Z, user interface AXIS. For the EC300 and NVEM there is only the configuration of the board, see [LinuxCNC/README.md](../../LinuxCNC/README.md).

1. Copy it so that the original is kept:
   ```bash
   mkdir -p ~/linuxcnc/configs
   mkdir ~/linuxcnc/configs/remora-ec500 && cp -r LinuxCNC/remora-ec500/. ~/linuxcnc/configs/remora-ec500/
   ls ~/linuxcnc/configs/remora-ec500
   ```
   If the second command reports that the folder already exists, it has not copied anything. In that case use a different name everywhere.
   Among others, you see these three files:

   | File | Content |
   |---|---|
   | `remora-ec500.ini` | Dimensions and speeds |
   | `remora-ec500.hal` | Connections between LinuxCNC and the driver |
   | `ec500-rt1052-DMA.txt` | Configuration of the board |

2. In `remora-ec500.ini`, adapt for each axis, in `[JOINT_…]` and the matching `[AXIS_…]`:

   | Entry | Meaning |
   |---|---|
   | `SCALE` | Steps per millimeter = steps per motor revolution divided by the lead of the leadscrew. Example: 1600 steps, 5 mm lead, which gives 320 |
   | `MAX_VELOCITY` | maximum speed in mm/s. Choose a low value to begin with |
   | `STEPGEN_MAXVEL` | about 10 % more than `MAX_VELOCITY` |
   | `MAX_ACCELERATION`, `STEPGEN_MAXACCEL` | Acceleration in mm/s², the second one about 10 % higher |
   | `MIN_LIMIT`, `MAX_LIMIT` | Travel of your machine in mm |

3. In `ec500-rt1052-DMA.txt`, check the times of the step pulses: `Step Length`, `Step Space`, `Dir Setup`, `Dir Hold`. In the example they are 5, 5, 10 and 10 microseconds. The data sheet of your drives gives the minimum values, you must not go below them.
4. Calculate whether the board is fast enough:
   ```text
   highest number of steps per second  = 1000000 / (Step Length + Step Space)      Example: 100000
   required number of steps per second = MAX_VELOCITY x |SCALE|                    Example: 30 x 3000 = 90000
   ```
   `|SCALE|` means: without the sign, even if your `SCALE` is negative. The required number must be smaller. Otherwise the axis falls behind until LinuxCNC stops with a following error.
   The example HAL also limits the driver to 100000 (`PRU_base_freq=100000`). If you enter shorter times and want to move faster, you must adapt this value as well.

**What the example does not include:**
- **No switches.** Home switches, limit switches and an E-stop button are not connected in the HAL file.
- **No real homing.** "Homing" only sets the current position to 0.
- **Inputs, outputs and spindle are not connected.** The configuration of the board contains all terminals of the EC500, the HAL file only uses the three axes. You connect what you need yourself. All inputs are set to `"Invert": "True"`, so that an input reports TRUE when its terminal is connected to `COM-`.

All keys of the configuration, the terminals of the EC500 and all HAL pins are explained in the [configuration reference](configuration-reference.md).

## Graphical interface instead of commands

Steps 5 to 7 also work with a window instead of commands. It checks every configuration before it uploads it, and it reads the messages of the board. It can also flash the firmware, with the same steps as in [flashing.md](flashing.md). On a board, the graphical interface is still **[untested]**.

1. Once only, install the packages from Debian. They provide the separate Python environment and the browser component for the window:
   ```bash
   sudo apt install python3-venv python3-gi python3-gi-cairo gir1.2-gtk-3.0 gir1.2-webkit2-4.1
   ```
2. Start it, in the main folder of the repository:
   ```bash
   python3 tools/remora_gui.py
   ```
   The first time, the Python package `pywebview` is missing. The program shows in the terminal what it would do about this and creates the environment `~/remora-env` after you enter `y`. If the environment already exists, its packages are kept. Then the window opens, from then on immediately.
   You can also do it by hand:
   ```bash
   python3 -m venv --system-site-packages ~/remora-env
   ~/remora-env/bin/python -m pip install pywebview==6.2.1
   ```
3. Choose "Packages" on the left. It shows what is still missing. "Install missing" downloads it from the internet: `tftpy` for uploading, `pyserial` for a serial adapter, `pyocd` for flashing. To check a configuration you also need `g++` (`sudo apt install build-essential`).
4. Choose the task on the left. Under "Configuration", open the folder with your `.txt` file, here `~/linuxcnc/configs/remora-ec500`.

The warnings in step 6 apply in the same way. Step 7 explains the messages of the board.

## 5. Checking the configuration on the PC

The board locks itself if a value in the configuration is missing or misspelled. You can find errors beforehand on the PC, without the board. **[documented]**

```bash
python3 tests/run.py test_config --config ~/linuxcnc/configs/remora-ec500/ec500-rt1052-DMA.txt
```
This takes a while the first time because the code of the firmware is compiled. The summary at the end says:
```text
  eigene Konfiguration       OK
```
(own configuration: OK). If it says `FEHLER` (error) there, do not upload. Further up in the output it says which module and which value is wrong.

The check finds wrong keys, wrong pins and pins that are assigned twice. It does not know what is really connected to your terminals.

## 6. Uploading the configuration

> **Before every upload**
> - **Close LinuxCNC.** The E-stop in LinuxCNC is not enough.
> - **Disconnect the drives and the spindle from power,** secure the Z axis against dropping. During the upload the board sets its outputs to 0 and then restarts. Outputs with `"Invert": "True"` can be switched on during this.
> - **NVEM v5 with only 2 MB flash: do not upload.** This probably overwrites the firmware (calculated from the code, not tried).
> - **Do not switch off the board during the upload and for 10 seconds after it.**

1. Once only: the script needs the Python package `tftpy`. On Debian it goes into an environment of its own **[untested]**:
   ```bash
   python3 -m venv ~/remora-env
   ~/remora-env/bin/pip install tftpy
   ```
   At the end it says `Successfully installed …`.
2. Upload, in the main folder of the repository. The script only runs on Linux:
   ```bash
   ~/remora-env/bin/python tools/upload_config.py ~/linuxcnc/configs/remora-ec500/ec500-rt1052-DMA.txt
   ```
   First it says `Valid JSON config file, uploading to board`.
   At the end it must say:
   ```text
   Configuration stored. The board restarts by itself after a few seconds: wait 10 s before you use it
   ```
3. **Wait 10 seconds.** The board only restarts about 3.5 seconds after the upload and is locked until then.

**If the script ends with an error,** wait 10 seconds, look up the cause in the table "Common errors", fix it and upload again. Do not continue until it runs through without errors: without the success message you do not know which configuration is on the board.

## 7. Reading the messages of the board

The board remembers its startup messages. You can read them over the network, even long after the start. LinuxCNC must be closed, otherwise the board does not reply. The script does not change anything on the board. In the main folder of the repository **[in use]**:
```bash
python3 tools/board_meldungen.py
```
With `--datei meldungen.txt` the output is also saved to a file.

| Part of the output | Content |
|---|---|
| `Ende des vorigen Laufs (vorher)` (end of the previous run (before)) | Messages from before the last restart, for example from the upload. Empty after switching off |
| `Start (start)` | Version, cause of the restart, loaded configuration, locks |
| `Nach dem Start (spaeter)` (after the start (later)) | what came after that, for example the state of the network connection |

**This must appear in the part `Start`:**

| Line | Meaning |
|---|---|
| `Version: reworked-v11 (…)` | the firmware you flashed |
| `Restart: cause 5 …` | Restart after a new configuration. After switching on, it says `cause 1` |
| `Configuration slot …, CRC ok` | a stored configuration was loaded |
| `Watchdog: started, timeout 10 ms …` | the monitoring is running |

**This must not appear:** `!! E-STOP: reason …`. If it does, the board has locked itself. The number after `reason` is explained in the [configuration reference](configuration-reference.md), the lines before it usually name the wrong entry.

## 8. First start without drives

> The drives and the spindle are still **without power**. LinuxCNC shows movements anyway, because it reads back the steps that the board has counted.

The steps are derived from the source code and the LinuxCNC documentation, but are still **[untested]** with this example on a board.

1. Start LinuxCNC in the terminal so that you see its messages:
   ```bash
   linuxcnc ~/linuxcnc/configs/remora-ec500/remora-ec500.ini
   ```
   The user interface AXIS opens, the E-stop is still active.
2. In a **second** terminal, look at the state of the connection:
   ```bash
   halcmd show pin remora.status
   ```
   The value is `FALSE`. This is correct before the E-stop is reset.
3. **Reset the E-stop,** in AXIS with the `F1` key. Repeat the command from item 2: now it says `TRUE`. LinuxCNC and the board are connected.
   If the E-stop comes back on, the reason is in the first terminal, in a line that starts with `remora-eth-3.0:`. See "Common errors".
4. **Switch on the machine,** `F2` key. It stays on, `remora.status` stays `TRUE`.
5. **Home all axes** ("Home All" button). The display jumps to 0, nothing moves. This is necessary again after every "machine off" (`F2`) and after every restart of the board, this is intentional.
6. **Jog each axis slowly in AXIS with the `+` and `-` buttons.** Nothing moves at the motor, only the number in the display changes. When you release the button, it stops. There is no following error.
7. **Try out a loss of connection:** While everything is at a standstill, unplug the network cable at the board. LinuxCNC must go into E-stop immediately, the terminal shows `connection lost`. Plug the cable in again, reset the E-stop (`F1`), switch on the machine (`F2`), home again.
8. Close LinuxCNC.

**Only when all of this is correct** do the next steps follow: connect and check the E-stop of the machine and the switches, check the direction of rotation and the travel of each axis, both without tool and workpiece and with your hand on the electrical E-stop. This guide does not cover that.

## 9. Setting up real-time

LinuxCNC expects the reply of the board every millisecond. If the PC picks it up too late, the connection breaks, in the middle of a movement. Therefore, **before the first operation with drives**, set up the PC for real-time and measure the latency. A separate guide for this will follow as soon as it has been gone through on the machine. Until then, the [LinuxCNC documentation on latency](https://linuxcnc.org/docs/2.9/html/install/latency-test.html) helps. However, that test only measures the PC, not whether the replies of the board arrive in time under load. A good value there is therefore not sufficient proof.

## Common errors

Messages of the driver appear in the terminal in which LinuxCNC was started. They start with `remora-eth-3.0:`. The texts are from the source code. **[documented]**

**Network and upload**

| What you see | Cause | What helps |
|---|---|---|
| `ping` gets no reply | Board without power, wrong cable, wrong card or wrong address on the PC | Repeat step 2. After flashing: was the board without power and is the jumper removed? See [flashing.md](flashing.md) |
| `ModuleNotFoundError: No module named 'tftpy'` | wrong Python used | Call it with `~/remora-env/bin/python`, see step 6 |
| `Incorrectly formatted JSON configuration file` | Typing error in the file, often a comma or a bracket | Correct the file, repeat step 5 |
| Upload ends with an error that contains `Access violation` | The board refuses: LinuxCNC is still connected, or an upload is already running | Close LinuxCNC, wait 10 seconds, repeat |
| Upload ends with a different error with `ERR` | Usually the configuration is invalid or could not be stored. In that case the old one stays on the board | Wait 10 seconds, read the reason: `python3 tools/board_meldungen.py --teil vorher`. Then repeat step 5 |
| Upload ends with `Timeout` | Connection disturbed. The new configuration **may have been stored anyway** | Check the cable, wait 10 seconds, upload again |
| `Keine Antwort: Board aus, kein Netz …` (No reply: board off, no network …) | LinuxCNC is still running, the upload was less than 10 seconds ago or the firmware is too old | Close LinuxCNC, wait, repeat |

**Starting LinuxCNC**

| Message | Cause | What helps |
|---|---|---|
| `not connected, no reply from the board (power, cable, IP address or a firmware that is too old)` | Board cannot be reached or old firmware | Check `ping`, then the version (step 7) |
| `firmware too old` or `firmware too new` | Firmware and driver are not from the same state of the repository | update both together, see step 3 |
| `board locked until restart: …` | The board has locked itself, the reason follows in the message | Usually the configuration: correct it, check it, upload it again |
| `the board is used by someone else` | Another LinuxCNC is connected | close it there. Only one PC belongs on the board |
| `joint … enabled, but the machine is off, all joints stopped. Add the HAL line …` | A line is missing in an older HAL file of your own | Enter the line from the message, see below |
| `connection lost, 3 read requests without reply` or `connection lost, 3 commands without acknowledge` | Cable loose, board without power or the PC was too late | Check the cable, then step 9 (real-time) |
| `board has restarted: …` | The board has restarted, the reason follows in the message | Check the power supply, read the messages (step 7), home again |

## Updating from an older version

Firmware, driver and HAL file belong together and are changed **in one go**. Do not mix them: with a different protocol the machine stays in E-stop, but with the same protocol an old driver is not noticed. Safety functions can then be missing, for example the stop at "machine off".
Only the latest version is supported. There is no verified way back to the original firmware.

1. **Back up:** copy the whole folder of your LinuxCNC configuration and the previous driver.
   ```bash
   cp -r ~/linuxcnc/configs/YOUR_FOLDER ~/linuxcnc/configs/YOUR_FOLDER_old
   cp -p /usr/lib/linuxcnc/modules/remora-eth-3.0.so ~/remora-eth-3.0.so.old
   ```
2. **Check your configuration of the board,** as in step 5. The new firmware is stricter: missing and misspelled values that used to be accepted silently now lock the board.
3. **Extend the HAL and INI files.** It is best to put them side by side with `LinuxCNC/remora-ec500/` and compare. These connections are new, here for three axes:
   ```text
   net motion-enabled  motion.motion-enabled => remora.motion-enabled

   net j0homed         joint.0.homed => remora.joint.0.homed
   net j1homed         joint.1.homed => remora.joint.1.homed
   net j2homed         joint.2.homed => remora.joint.2.homed
   net remora-unhome   remora.unhome => halui.joint.0.unhome halui.joint.1.unhome halui.joint.2.unhome
   ```
   - In addition, for each axis `setp remora.joint.0.maxvel [JOINT_0]STEPGEN_MAXVEL` with the value in the INI.
   - In the INI: `HALUI = halui` under `[HAL]`, `NO_FORCE_HOMING = 0` under `[TRAJ]` and `VOLATILE_HOME = 1` in every `[JOINT_…]`.
   - If `motion.motion-enabled` already belongs to a signal in your file, only add `=> remora.motion-enabled` there.
   - The block `remora-not-ok` in the example stops the axes immediately when the board ends the enable. Copy this block too, including its line with `addf`.
4. **Close LinuxCNC, disconnect the drives and the spindle from power.**
5. **Flash the firmware:** [flashing.md](flashing.md). The stored configuration is kept.
6. **Install the driver:** step 3.
7. **Upload the configuration,** even if you have not changed anything (step 6). Then it is certain what is on the board. Use the `tools/upload_config.py` from the new state of the repository, its waiting times match the new firmware. Then read the messages (step 7).
8. **First start without drives,** go through all of step 8. After that, trigger every switch by hand and check in LinuxCNC whether the correct input responds.

What else has changed compared with the original is described in the [configuration reference](configuration-reference.md).
