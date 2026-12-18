# PiTrex

Everything a [PiTrex](https://github.com/malbanGit/pitrex-baremetal) needs on its card, built from
one place, for the Pi Zero W and the Pi Zero 2 W: a Raspberry Pi in a Vectrex's cartridge slot,
with no operating system.

| folder | what it is |
|---|---|
| `vmmenu/` | the menu: Chad Gray's VMMenu, drawn with the uvmc2-sdk, its logos as curves |
| `netmon/` | the resident monitor: WiFi, and Bluetooth sound and controllers, kept on inside a program |
| `wifi/` | the radio's driver and the tools that send programs to the console over WiFi |
| `radio/`, `podcasts/`, `netaudio/` | internet radio and podcasts, with TLS |
| `calibra/`, `malban-settings/` | the two calibration screens: the SDK's and the original library's |
| `vecx/` | a Vectrex emulator drawn with the uvmc2-sdk, not on the card: the exact one took its place |
| `malban_vecx/` | Malban's exact Vectrex emulators, what the menu plays cartridges with: the reset button, the WiFi and Bluetooth put in |
| `cartridges/` | the original Vectrex cartridges, with permission ([README](cartridges/README.md)) |
| `vi_on_sdk/` | the original library's drawing calls, answered by the uvmc2-sdk |
| `card/`, `firmware.lst` | the card's own files, and where the Pi's firmware is downloaded from |
| `uvmc2-sdk/` | submodule: the SDK everything is drawn with |
| `third_party/pitrex-baremetal/` | submodule: Malban's library (start-up, card, pins) and emulators |

## Build

You need GCC 10.3 for `arm-none-eabi` (Arm's "gnu-rm" 10.3-2021.10), Rust with `rustup` (the
SDK pins its version), Python 3, `make` and `curl`.

```sh
git clone --recurse-submodules https://github.com/tullulah/pitrex.git
cd pitrex
(cd uvmc2-sdk && rustup target add arm-unknown-linux-gnueabihf armv7-unknown-linux-gnueabihf)
make PITREX_TOOLCHAIN=/path/to/gcc-arm-none-eabi-10.3/bin
```

Copy what is inside `build/card/` to an empty FAT32 card. `make zip` gives the same as one file,
`build/pitrex-card.zip`. Built on macOS and on Ubuntu 24.04; `.github/workflows/card.yml` builds it
on GitHub.

- **WiFi:** save `config/wifi.cfg.example` as `config/wifi.cfg` on the card, with your network.
- **Games:** put their `.uvp` packages at the card's top; the menu installs them when it starts.
- **Vectrex cartridges:** the 31 original ones are on the card, in the menu under Vectrex, played by
  Malban's exact emulator. For another, put it in `roms/vectrex/` and give it a line in `vmmenu.base`:
  `Vectrex|Title|key|vectrexexact.img,FILE.BIN`. There are no arcade ROMs here.
- **Menu music and voice:** the music is ours (`music/menu_tune.py` is its score), for the console's own
  sound chip. A recording can play instead: `music/recording.py` makes a `menu.pcm` from any audio file,
  for the card's top. Settings > Sound chooses between them, or none, and switches off the voice at
  power-on (`card/pitrexSample.raw`: 8-bit, 15 kHz). They play on the console's speaker, the music on a
  Bluetooth one while it is connected.
- **Where things are on the card:** every setting in `config/` (the calibration, each game's, the WiFi, the
  Bluetooth); what the games read and save in `gamedata/`, hidden, a folder per game; ROMs in `roms/`. An
  older card's `.conf/` is moved into `config/` when the menu starts.
- **Files of yours on every card you build:** in `card-extra/`, laid out as on the card.

## Send a program without moving the card

With the console on the network (its address is in the menu):

```sh
python3 wifi/tools/wifipush.py --save games/mygame.img <address> mygame.img
```

## WiFi and Bluetooth in your own program

A program built with the SDK's `pitrex.mk` keeps both on if it is built with the monitor's client:

```sh
make pitrex PITREX_BOARD=zero1 PITREX_WITH=/path/to/pitrex/netmon/guest.mk \
            PITREX_BM=/path/to/pitrex/build/baremetal
```

## Licences

Our own code is MIT. The menu as a whole is GPL v3 and the monitor GPL v2, because of what they
include, and Malban's library publishes no licence: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
