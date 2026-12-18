# VMMenu — the Vector Mame Menu, by Chad Gray

Copied unmodified from https://github.com/gtoal/pitrex (folder `VMMenu/`, commit `af698a7`,
2023-12-19), which is the PiTrex project's copy of https://github.com/ChadsArcade/VMMenu.
GPL v3 (`LICENSE`). `iniparser/` is Nicolas Devillard's, under its own (MIT) terms.

What is here is what the bare-metal build compiles, and the two headers that declare the host
layer it expects:

    VMMSrc/               the menu itself
    iniparser/            its settings file reader
    Linux/LinuxVMM.h      \  the functions a host provides (declared; ours are in ../../src)
    VMMSDL/VMM-SDL.h      /
    vmmenu.cfg            the stock settings

Not copied: the DOS, Windows, SDL and ZVG/DVG host layers, the sounds and the pictures.
