# Firmware

> **Not released for machining.** The hardware test of this version is not finished.

| File | Version | Size |
|---|---|---|
| `remora-reworked-rt1052-v11.bin` | v11, current | 190304 bytes |

SHA256:
```text
1f4cff814e522b64f69fe1923c8ab2978e4e1720f8bd03ad45c0ad68af96e767
```

- **Board:** EC500 with NXP i.MX RT1052. In use on one EC500 v5.
- **Goes with it:** the HAL component in [`LinuxCNC/components`](../LinuxCNC/components) from the same download. Do not mix versions. The component refuses a firmware with a different protocol, but it cannot detect every mix.
- **Source code:** `Remora-RT1052-cpp/` in this repository.
- **The board reports itself as** `Version: reworked-v11 (5637bad4)`. `5637bad4` is the commit in this repository from which the file was built.
- **Before it was renamed,** this version was called `ki-update-v11 (c471874d)`. The two files differ only in this version text, every other byte is the same. The tests on the machine were done with `ki-update-v11`. In the source code, two files with an unclear license were rewritten for this repository, the resulting machine code is the same. The renamed file itself has not run on a board yet.
- **Your own build gets a different checksum,** because the commit hash is part of the firmware.

How to flash it: [English](../docs/EN/flashing.md), [German](../docs/DE/flashen.md).

## What has been tested with v11

| Where | What |
|---|---|
| On the machine (EC500 v5, X, Y and Z with DMA step generator) | start and enable, immediate stop at "machine off" while jogging, part of the inputs |
| On the PC | the tests in `tests/`, and the start, watchdog, crash and messages in an emulator |
| **Not tested on hardware yet** | everything else, for example pulling the network cable while the axes move, the spindle output during a restart, encoders, the software step generator, the axes A to C |
