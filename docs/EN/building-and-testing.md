# Building and testing

You do not need this page to use the board. The ready firmware is in [Firmware/](../../Firmware/README.md).

## Build the firmware

You need MCUXpresso IDE **25.6.136**, Python 3 and git. Another version of the IDE creates a different firmware, so the script refuses it.

```bash
python tools/build_firmware.py
```

- The script looks for the IDE in `C:/NXP/MCUXpressoIDE_25.6.136`. For another place, use `--ide <folder>` or the environment variable `MCUXPRESSO_IDE`.
- The result is in `build/`: `<version>_<commit>.bin` with its `.axf` and `.map`. The script does not flash anything.
- `-dirty` in the file name means that something in `Remora-RT1052-cpp/` is not committed.
- The commit hash is part of the firmware. Your own build of v11 therefore has a different checksum than the file in `Firmware/`.
- Always use Release. Debug builds without optimization and has a different timing.
- If you change the firmware, change `REMORA_VERSION` in `Remora-RT1052-cpp/source/version.h` and never use a name twice.

## Run the tests

The tests compile the real firmware code and the HAL components on the PC and run them against simulated hardware. Nothing is flashed and nothing is sent to the board.

```bash
python tests/run.py                                    # everything
python tests/run.py test_dmastepgen paketformat        # single tests, names with --help
python tests/run.py test_config --config my-file.txt   # check your own configuration
python tests/run.py --linuxcnc /path/to/linuxcnc       # also the tests of the HAL components
```

You need Python 3.10 or newer and `gcc`/`g++` in the `PATH`. The tests of the HAL components (`hal_*`, `gemeinsam_*`) also need Linux or WSL and the source code of LinuxCNC. It does not have to be built:

```bash
git clone --filter=blob:none https://github.com/LinuxCNC/linuxcnc.git
git -C linuxcnc checkout 401819e856a393cc26a677067687d0584f37f9a2
```

The output is German:

| Output | Meaning |
|---|---|
| `OK` | passed |
| `FEHLER` | failed |
| `ÜBERSPRUNGEN` | skipped, the reason is next to it |
| `erwarteter Fehler` | shows a known problem that is not fixed yet |
| `UNERWARTET GRÜN` | a known problem no longer appears |
| `Bestanden` / `NICHT BESTANDEN` | overall result: passed / not passed |

**What the tests cannot show:** timing of the interrupts, the real DMA, flash and watchdog, and the signals at the terminals. Only the hardware shows that.

## Comments in the source code

Comments and tests are partly German. Abbreviations such as `D-9`, `B-5` or `review K3` refer to internal decisions and reviews that are not published here.

## Rules for changes

- The packet format is in `Remora-RT1052-cpp/source/remora.h` and in `LinuxCNC/components/Remora-eth/remora-eth-3.0.c`. Always change both sides together. The same applies to `mpgData_t` and `LinuxCNC/components/NVMPG/nvmpg.c`.
- Say for every change how it was checked: read in the code, tested on the PC or tried on the hardware.
