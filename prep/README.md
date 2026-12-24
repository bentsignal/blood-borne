# prep

`bb-prep.exe` makes what the game needs out of the player's own files, runs `bb-blood.exe` with it, and takes the
view of the game folder away when the game has ended. The launcher starts it at every **Play**. It replaces the
original port's `run.py` and the scripts that starts. Nothing here needs Python any more, except `compare.py`, the test.

It takes everything from `BB_…` variables, as `run.py` did (`launcher/play.blood` sets them), and stands in the
port's `bin` folder, from which it finds the port. `--after PID` waits for another start to end first: that is the
command the game gets for its own restart.

## A start, in order

| Step | Original | Here | Reads | Writes, below `out` of the data folder |
| --- | --- | --- | --- | --- |
| Settings, folders, what is missing | `run.py` | `start`, `settings`, `child` | `bbport.ini`, `BB_…` | |
| A patched executable back to the clean one | `clean_eboot.py` | `restore` | `eboot.bin` | `eboot.bin` in the game folder |
| Which built-in patches fit | `patches.py` | `patches`, `xml` | `patches\Bloodborne.xml` | |
| Menu texts, PC Settings, Quit to Desktop | `quit_menu.py`, `pc_menu.py` | `layers`, `texts`, `movies`, `swf` | `msg`, `menu` | `quit_text` |
| Rebirth at the Doll | `rebirth.py`, `esd.py` | `layers`, `esd` | `msg`, `script\talk`, `param` | `rebirth`, `rebirth-weapons.txt` |
| Names of the co-op items | `bbsc_items.py` | `layers` | `msg` | `bbsc_items` |
| HUD for wide screens | `hud_layout.py` | `hud` | `menu` | `hud_layout` |
| Field of view | `fov.py` | `layers` | `param` | `fov` |
| Mods, and the view of the game with all that | `mods.py` | `mods`, `links` | `mods`, `mods.json` | `mod-game-…`, `bbport-mod-copies` |
| The executable and its two libraries as one image | `prepare.py`, `link_libc.py`, `link_modules.py`, `cpu_compat.py`, `content_profile.py` | `elf`, `prepare`, `link`, `code`, `cpu` | `eboot.bin`, `sce_module`, `redzone.json`, `legacy-cpu-plan.json` | `boot-linked.bin`, `analysis.json`, `link.json`, `content.bin`, `content-profile.json` |
| Sizes, live resolution, small graphics cards | `run.py` | `start`, `settings` | `bb-gpu-capabilities.exe` | |
| Trophy names and pictures | `run.py` | `trophies`, `icons` | `trophy00.trp` | `trophies.tsv`, `trophy_icons` |
| Patches, switches and cheats | `patches.py`, `cloth.py` and the other tweaks | `patches`, `tweaks` | `patches`, `patches.json` | `patches.bin` |
| Saves: writable, backed up, repaired | `run.py` | `saves` | `user\savedata` | `user\save-backups` |

The layers, the image, the pictures and the question to the graphics driver run at the same time; files of a layer do too.

## Not ported, because this launcher never gets there

- `game_files.py`, `fetch_fsr4vk.py`, `fetch_yharnam.py`, `discord_names.py`: only the original's launcher runs them.
- `linux_start.py`, `vulkan_check.py`: Linux.
- Seamless co-op and online play, trophy texts in other languages, a backup at the game's end, the temperature log.
- The check that the port's own scripts are unchanged: they are not used.
- Guessing the game folder: the launcher always names it.

Still from the original's download: DLSS and FSR, `Bloodborne.xml`, `redzone.json`, `legacy-cpu-plan.json`, the local
chalice catalogue, and `bb-gpu-capabilities.exe`.

## Different on purpose

- `boot.bin`, `eboot.elf`, `entry.bin`, `boot-libc.bin` and `libc-link.json` are not written: only the original's next
  step read them, and they are 390 MB at every start. Those of an earlier installation are deleted.
- A layer that fails is left out whole; the original kept the files it had written.
- A damaged game file is named in the log. Some of the original's scripts showed a window and waited.
- A mod with a file where the game has a folder (or the other way round) stops the start and is named. The original
  sometimes started a game without its texts.
- A damaged `patches.json` is reported and each patch file's own choices count; the original stopped.
- Trophy pictures are found in a system folder named `Sc0` too.
- If the view cannot be made with the layers, PC Settings is off as well: its texts are missing then.

What a start is ended in is never taken for good: the layers and the image are made anew each time, and what is kept
(the pictures, the field of view, copies of mods from another drive) gets its mark or its name last.

## Comparing

    BB_GAME=… BB_PORT=… python prep/compare.py [--keep] [case…]

runs the original's packaged Python and this for every case (settings, mods, patches, saves, odd and damaged folders,
a restart, starts ended by force) and compares every file, every link of the view, the arguments, the environment and
the log. A stand-in takes the game's place. `meant` marks the differences above.
