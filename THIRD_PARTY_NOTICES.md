# Third-party notices

The code here is under the MIT License ([LICENSE](LICENSE)), **except** for what follows, which
keeps its own.

## In this repository

| component | where | licence |
|---|---|---|
| **VMMenu**, © Chad Gray | `vmmenu/third_party/VMMenu/`, and the logos in `vmmenu/assets/logos/` converted from its drawings | GPL v3 (`LICENSE` there). The menu links it: the menu as a whole is GPL v3. |
| **iniparser**, © Nicolas Devillard | `vmmenu/third_party/VMMenu/iniparser/` | MIT |
| **Plan 9's bcm4330 WiFi driver**, by way of Circle | `wifi/plan9/` (`ether4330.c`, `etherevent.h`; `p9emmc.c` follows its `emmc.c`) | GPL v2 (`wifi/plan9/Plan9License`). The monitor links it: the monitor as a whole is GPL v2. |
| **BearSSL**, © Thomas Pornin | `netaudio/bearssl/` | MIT (`LICENSE.txt` there) |
| **minimp3** | `netaudio/src/minimp3.h` | CC0 (`minimp3_LICENSE.txt`) |
| **The voice saying "PiTrex"** | `card/pitrexSample.raw` | from Malban's PiTrex card, believed to be his own voice; no licence stated |
| **Original Vectrex cartridges and console ROM** | `cartridges/` | their owners'; here with the authorisation of the owner of the Vectrex brand, and not under this repository's licence |
| **Root certificates** | `netaudio/src/trust_anchors.c` | public keys taken from Mozilla's list (`make_trust_anchors.sh`) |

The monitor's connection chime (`netmon/jingle.c`) was generated with ElevenLabs.

## Used at build time, not copied here

| component | notes |
|---|---|
| [pitrex-baremetal](https://github.com/malbanGit/pitrex-baremetal), Malban and the PiTrex project | A submodule: his repository, unchanged. **It publishes no licence.** It is built in a copy under `build/`; `malban_vecx/` patches that copy. Every image links it, so **ask him before distributing built images.** It includes uspi (GPL v3), by Rene Stange. |
| [uvmc2-sdk](https://github.com/tullulah/uvmc2-sdk) | A submodule, with notices of its own. |
| [raspberrypi/firmware](https://github.com/raspberrypi/firmware) | The Pi's start-up files: Broadcom's licence, for use on a Raspberry Pi. Downloaded by `make`. |
| [firmware-nonfree](https://github.com/RPi-Distro/firmware-nonfree), [bluez-firmware](https://github.com/RPi-Distro/bluez-firmware) | The radio chips' firmware, under Broadcom's and Cypress's licences. Downloaded by `make`. |

## Trademarks

Vectrex, and the companies' names and logos the menu shows beside their games, belong to their
owners. This project is not affiliated with or endorsed by any of them.
