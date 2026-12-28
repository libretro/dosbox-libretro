# DOSBox-X libretro core

A libretro core of [DOSBox-X](https://github.com/joncampbell123/dosbox-x) for [RetroArch](https://www.retroarch.com) and other libretro frontends. It emulates IBM PC compatibles from the 8088 to the Pentium era: DOS, Windows 3.x and Windows 9x, and the NEC PC-98. The core file is `dosbox_libretro`, so it takes the place of the older DOSBox core of that name.

The emulator is the upstream DOSBox-X source; the libretro layer is in `libretro/`. The upstream project, its documentation and its wiki are at [dosbox-x.com](https://dosbox-x.com).

**Upstream:** DOSBox-X 2026.12.01, with upstream's later NE2000 fix (#6952, 16 December 2026). The frontend shows the core's version as `2026.12.01 (libretro core <commit>)`.

## Content

| Content | What the core does |
|---------|--------------------|
| `.zip`, `.7z` | Mounted as drive C: without unpacking. If everything in the archive is in one folder, the prompt starts there, and if one program in that folder is clearly the game (the only `.exe`, `.com` or `.bat` that is not a setup program, or the one named like the folder or the archive), it is started. |
| `.iso`, `.cue`, `.chd` | Mounted as CD-ROM drive D:, the prompt on D:. |
| `.m3u` | A list of a game's discs (CD images) or floppies, one per line, relative to the list: mounted together as D: (CDs) or A: (floppies), swapped from RetroArch's Disc Control menu. |
| `.conf` | A DOSBox-X configuration: its settings and its `[autoexec]` decide everything (machine, mounts, the program or `BOOT`). The core options are not applied over it, as an installed Windows would see different hardware. |
| `.exe`, `.com`, `.bat` | Its folder is mounted as C: and the program is started. |
| `.img`, `.ima`, `.vhd` | A floppy or hard disk image, handed to DOSBox-X as it is. |

Paths from the frontend's virtual file system (Android's `saf://` and the like) work for all of them.

### Configurations

A `.conf` can use everything DOSBox-X supports, among it:

- Differencing VHDs: `vhdmake -f -l parent.vhd child.vhd` creates a child disk that holds only the changes, so a read-only base disk (an installed Windows) can be shared. The child stores its parent's path relative to itself.
- `MOUNT C "game.zip/Folder"` mounts a folder inside a ZIP as the root of C: (a ZIP mounted directly shows its folder as `C:\Folder`). Writes go to the archive's write folder, the ZIP itself is never changed. A folder inside the ZIP works for `MOUNT -t cdrom` too. This is an addition of the core, not in upstream DOSBox-X.
- `MOUNT -t overlay` puts a writable folder over a read-only one.

Relative paths in a `.conf` (`MOUNT C GAME`, `IMGMOUNT D CD\GAME.CUE`) are from the configuration's folder, as when DOSBox runs from there. Collections such as eXoWin3x and eXoWin9x ship one configuration per game with such paths.

A game started as a program, an archive or an image can have its own configuration beside it: `GAME.conf` next to `GAME.EXE` (or `GAME.ZIP`), else `dosbox.conf` or `dosbox-x.conf` in its folder. Its settings apply instead of the core options, its `[autoexec]` runs before the game is started (relative paths from its folder), so a configuration without an `[autoexec]` and a `.bat` that starts the game work together. `dosbox-x.conf` in the frontend's system folder applies to every game, before a game's own; `CONFIG -wcd` at the DOS prompt writes the current settings there.

## Controls

Keyboard and mouse work as on a PC. With a gamepad:

| Pad | PC |
|-----|----|
| D-pad | Arrow keys |
| Start | Enter |
| Select | Esc |
| X | Space |
| Y | Left Ctrl |
| L | Left Alt |
| R | Left Shift |
| A, B | Joystick buttons 1 and 2 (with the joystick option off: keypad Enter and Backspace) |
| Left stick | Joystick (with the joystick option off: arrow keys) |
| Right stick | Mouse |
| L2, R2 | Left and right mouse button |
| L3 | On-screen keyboard (D-pad or left stick to move, A to press, B to close) |

On a touchscreen, a finger dragged across the picture moves the mouse and a short tap clicks the left button.

## Core options

| Option | Values |
|--------|--------|
| Machine | `svga_s3` (default), `vgaonly`, `svga_et4000`, `svga_paradise`, `ega`, `cga`, `tandy`, `pcjr`, `hercules`, `pc98` |
| Memory in MB | 16 (default), 1 to 512 |
| CPU core | `auto` (default), `dynamic`, `normal`, `simple` |
| CPU cycles | `max` (default), `auto`, fixed counts from 3000 to 200000 |
| Sound Blaster | `sb16` (default), `sbpro2`, `sb2`, `sb1`, `gb`, `ess1688`, `none` |
| Gravis Ultrasound | off (default), on |
| XMS, EMS, upper memory blocks | on (default), off |
| CPU type | `auto` (default), `386`, `486`, `pentium`, `pentium_mmx`, `ppro_slow`, `pentium_ii`, `286`, `8086` |
| DOS keyboard layout | `us` (default) and the layouts DOS knows (`uk`, `fr`, `gr`, `it`, `sp`...), or `auto` |
| MIDI | `default`, `soundfont`, `mt32`, `retroarch`, `none` (see MIDI) |
| Gamepad as joystick | on (default), off |
| Frame rate | `60` (default), `emulated`: the emulated monitor's refresh rate (70 Hz for most VGA games), for a VRR or 70 Hz display; on a 60 Hz display with vsync, a 70 Hz game then runs slower |

All but the last two take effect when content is started again. They are not used for `.conf` content or a game with its own configuration, whose settings apply.

## MIDI

Games that play music through the MPU-401 (General MIDI, MT-32) are heard through one of these:

- `soundfont`: a General MIDI synthesizer (TinySoundFont) with a SoundFont from the frontend's system directory: the first `.sf2` file there, or the one `midiconfig` names in a configuration.
- `mt32`: an emulated Roland MT-32 / CM-32L (munt), with the ROMs in the system directory: `MT32_CONTROL.ROM` and `MT32_PCM.ROM`, or `CM32L_CONTROL.ROM` and `CM32L_PCM.ROM`.
- `retroarch`: the frontend's MIDI output (in RetroArch, Settings > MIDI > Output), to a hardware synthesizer or the host's own.

`default` takes the first of `soundfont`, `retroarch` and `mt32` that is available. A configuration's `[midi] mididevice` picks one too.

## Memory

The emulated machine's memory is the frontend's system RAM (cheats, RetroAchievements), all of it from address 0.

## Save states

Save states, and so run-ahead and rewind, hold the whole machine (DOSBox-X's own save state parts, in memory). A state loads into the same version of the core, with the same memory size and machine, while the same program runs as when it was saved; otherwise the frontend shows why it is not loaded. One loaded as the content starts (resuming a game) waits for that program: the machine runs on, unseen, for up to 10 seconds. A state is about as large as the emulated memory plus the CPU core's cache (around 40 MB with 16 MB of memory).

Closing the content quits without asking.

## Not supported

- Printing: there is no printer emulation, LPT1 is a file.
- Networking (no NE2000 / slirp).

## Platforms

The libretro buildbot jobs in `.gitlab-ci.yml` build Linux (x86_64, i686, aarch64), Windows (x86_64, i686), macOS (x86_64, arm64), iOS and tvOS (arm64), Android (armeabi-v7a, arm64-v8a, x86, x86_64), Nintendo Switch (libnx), Switch 2 (libounce), PlayStation Vita and webOS (armv7a). On iOS, tvOS and Vita the dynamic recompiler is off and the CPU is emulated by the interpreter: each needs its own way to get memory that generated code can run from, which the core does not have yet. The 3DS and Wii U have no buildbot jobs: the C libraries of the buildbot's images for them have no POSIX threads, which DOSBox-X's SDL and its CHD, OPL and mapper code use.

Install the core in RetroArch with Online Updater → Core Downloader, or get a nightly build from [buildbot.libretro.com](https://buildbot.libretro.com/nightly/).

## Building

```
make -C libretro -j$(nproc)
```

This builds `libretro/dosbox_libretro.so` (`.dll` on Windows, `.dylib` on macOS). `platform=` selects another target as in other libretro cores; `libretro/Makefile` lists them.

## Fixes in the core

Besides the libretro layer, the core fixes some problems that show in it:

- A missing printer port no longer renumbers the Plug and Play nodes, which made Windows 98 find new hardware and ask for a restart at every boot.
- A very small FAT drive made from a folder or a ZIP gets at least one cylinder; it was invisible to Windows.
- Closing the content with a mounted ZIP no longer crashes (the archive library was shut down before the drives' files were closed).
- `MOUNT -t overlay` no longer crashes when a program sets attributes of a file whose folder is not in the overlay folder yet (Windows 3.1 and its swap file).

## License

GNU General Public License v2 or later, as DOSBox-X. See `COPYING`. TinySoundFont (`src/libs/tsf`) is under the MIT license, see its `LICENSE`.
