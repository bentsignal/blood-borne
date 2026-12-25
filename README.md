# blood-borne

Bloodborne in Blood:
[Supermedo's Bloodborne port](https://github.com/Supermedo/bloodborne_pc), piece by piece rewritten in
[Blood](https://blood-lang.org).

**[Download the installer](https://github.com/bentsignal/blood-borne/releases/latest/download/blood-borne-Setup.exe)**
(Windows 10 or 11, 64-bit).
Choose your own game folder, press **Install** once and then **Play**. New versions appear in the
launcher as an **Update** button. No game files are included.

It keeps its saves, settings and caches in `%LOCALAPPDATA%\blood-borne`, apart from every
other installation of the port.

## What is Blood so far

| Part | Written in |
| --- | --- |
| Launcher: window, settings, downloads, updates | Blood |
| Loader: maps the game, links its imports, handles faults, starts and restarts it | Blood |
| Calls between the PlayStation's and Windows' conventions | Blood, writing the machine code |
| The system's services: memory, threads, locks, files, saves, sound, pads, small ones | Blood |
| Graphics, with the shader recompiler | Blood, after shadPS4 and the original port ([how](GRAPHICS.md)) |
| Preparing the game's files, and mods, patches and save backups | Blood |
| Online play | Blood, after shadPS4 and shadNet. Not in the launcher yet, and not tried with a real server ([how](ONLINE.md)) |
| Vulkan with its memory allocator (VMA), SDL, FFmpeg, FSR, DLSS, LibAtrac9, Dear ImGui, stb_truetype, xxHash, miniupnpc | libraries, called from Blood |

The game itself is the PlayStation 4 program. Its machine code runs as it is.

## Building

`host/build.sh` builds the libraries that have no DLL of their own into `bbhost.dll`, in the MSYS2 setup the original
port [describes](old/packaging/windows/README.md). A clone needs `git submodule update --init` first. Nothing in it is the port's. `tools/release.sh --pack 0.0.1` then builds and packs the rest.

    old/                 the original port, for reference and for the tests; nothing of it is in the program
    third_party/         the libraries that are built from source, and our patches to one
    guest/               raw memory, atomics and locks for the runtime, and the table of the game's imports
    runtime/             the PlayStation's system services, a file for each of the original's old/src/runtime_*.c
    vk/                  Vulkan for Blood, made from vk.xml; vk_smoke/ tries it without the game
    gpu/                 the graphics (GRAPHICS.md); its shaders' SPIR-V is made from gpu/host_shaders by tools/shaders.py
    host/                bbhost.dll: which functions of the libraries it has (bbhost.def), and how it is built
    gpu_tests/           runs graphics pieces in Blood and in the original's C++, and compares
    net/                 online play (ONLINE.md). net_gen/ writes
                         its messages from the .proto file, net_tests/ compares it with the original's C++
    shader/              the shader recompiler (SHADER.md)
    tests/               runs services in Blood and in the original's C, and compares
    ports/               the runtime's functions by their C names, for the tests
    bridge/              machine code between the two calling conventions, and the memory it lives in
    loader/              bb-blood.exe, which replaces old/src/probe.c
    prep/                bb-prep.exe, which prepares the game's files and runs the game; see its README
    launcher/            BloodborneBlood.exe
    win/                 the Windows calls the launcher needs
    abi_probe/           a small test of calls and faults across the languages
