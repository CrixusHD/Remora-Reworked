# Remora-Reworked – work in progress

## Use at your own risk

To the extent permitted by law, the authors of this project accept **no liability for any harm or loss** resulting from its use. This covers the firmware, the LinuxCNC components, the example configurations and the guides. There is no warranty. Details: [LICENSE](LICENSE)

**Flashing can make your board permanently unusable.** It also overwrites the manufacturer's firmware for Mach3, and we have no file to restore it.

**Deutsch: Benutzung auf eigene Gefahr.** Soweit gesetzlich zulässig, übernehmen die Autoren dieses Projekts **keine Haftung für Schäden**, die durch die Benutzung entstehen. Das gilt für die Firmware, die LinuxCNC-Komponenten, die Beispielkonfigurationen und die Anleitungen. Es gibt keine Gewährleistung. Einzelheiten: [LICENSE](LICENSE)

**Beim Flashen kann dein Board dauerhaft unbrauchbar werden.** Außerdem wird die Hersteller-Firmware für Mach3 überschrieben, und wir haben keine Datei, um sie wiederherzustellen.

## What this is

Firmware and LinuxCNC driver that let you run a Mach3 Ethernet controller board **EC500 with the NXP i.MX RT1052** from LinuxCNC instead of Mach3.

> **Warning: not released for machining.**
> - This is a work in progress, and it moves a real machine. An error can injure people and destroy machines.
> - The hardware test of the current version v11 is **not finished**. Only a small part of it has been passed, on one board (EC500 v5) and one machine with three axes.
> - Do the first tests with drives and spindle **without power**. An E-stop button connected to the board is software. You need an electrical E-stop that cuts the power of the drives and the spindle.

## Is this for my board?

| Board | State |
|---|---|
| EC500 with `MIMXRT1052` on the processor | in use on one machine, hardware test not finished |
| EC500 with `STM32F407` | **not supported, do not flash our file.** A firmware of its own should be possible, with limits. What we know and what has to be checked: [Remora-STM32F407-cpp](Remora-STM32F407-cpp/README.md) |
| EC300, NVEM with RT1052 | **untested.** Same processor, and the example configurations use the same step and direction pins, so the chances are good. We are looking for people who can test it |

> **Warning, NVEM v5 with 2 MB flash:** Do not upload a configuration. The firmware stores it right behind the first 2 MB of flash, so on a 2 MB chip the upload probably overwrites the firmware. This is calculated from the code, not tested on a board.

## Start here

| Guide | English | German |
|---|---|---|
| 1. Flash the board | [flashing.md](docs/EN/flashing.md) | [flashen.md](docs/DE/flashen.md) |
| 2. Connect it to LinuxCNC | [installation.md](docs/EN/installation.md) | [installation.md](docs/DE/installation.md) |
| 3. All settings, pins and lock reasons | [configuration-reference.md](docs/EN/configuration-reference.md) | [konfigurationsreferenz.md](docs/DE/konfigurationsreferenz.md) |

The German text is the original, the English one is a translation of it.

## What is in here

| Folder | Content |
|---|---|
| [`Firmware/`](Firmware/README.md) | the firmware v11, ready to flash, with its checksum |
| `Remora-RT1052-cpp/` | source code of the firmware (MCUXpresso project) |
| [`Remora-STM32F407-cpp/`](Remora-STM32F407-cpp/README.md) | notes on the EC500 with STM32F407, no firmware yet |
| [`LinuxCNC/`](LinuxCNC/README.md) | HAL components and example configurations. The examples are checked on the PC only |
| `docs/` | guides, and [how to build and test](docs/EN/building-and-testing.md) |
| `tests/` | tests that run the firmware code on a PC against simulated hardware. They also check your own configuration file before you upload it |
| `tools/` | `remora_gui.py`, a window to check and upload a configuration, to read the messages of the board and to flash the firmware. The same as single scripts, and the script that builds the firmware |

Firmware and HAL component belong together. Always take both from the same download.

## Main differences from the original

- If the firmware crashes or hangs, the steps stop and the board restarts by itself.
- LinuxCNC notices a lost connection after about 3 ms (with a servo period of 1 ms). A single lost packet does not stop the machine.
- After a restart of the board, the axes have to be homed again.
- The board refuses a faulty configuration and says what is wrong with it.
- The messages of the board can be read over the network, without a serial adapter.

[CHANGES.md](CHANGES.md) has the full list and says for each item how it was checked.

## Where it comes from

This project is based on [Remora-RT1052-cpp](https://github.com/scottalford75/Remora-RT1052-cpp) by Scott Alford (commit `8d44d17`, June 2025) and has been changed a lot since. It is developed independently. Please report problems with this version here and not to the original project.

Thanks to Scott Alford, who wrote Remora and its port to the RT1052, and to Rene Bobey Reyes, Geramy and cakeslob, who contributed to the original.

Much of the code, the tests and the documentation since then was written with the help of AI tools (Claude, reviewed with Codex). Keep that in mind when you judge how far to trust it.

## Support

This is a hobby project. There is no promise of support, fixes or dates. Reports are welcome, especially from other EC500 boards: say which board and chip you have and which version, and add the output of `python3 tools/board_meldungen.py`.

## Donations

If this project helps you, you can [buy me a coffee with PayPal](https://paypal.me/NickEngl). Donations are voluntary. You get nothing in return for them, no support and no priority either.

## License

The firmware is under the GPL, version 3 or later ([LICENSE](LICENSE)). The HAL components are under the GPL, version 2 ([text](lizenzen/GPL-2.0.txt)). Third-party parts have their own licenses: see [THIRD-PARTY.md](THIRD-PARTY.md).
