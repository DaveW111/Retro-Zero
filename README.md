# Retro-Zero

![Retro Zero running on Cardputer Zero](retro_zero_01.jpg)

Retro-Zero is a  Libretro-based emulator frontend designed for the **Cardputer Zero**.


## Supported systems

| Name | Core | Supported extensions |
|---|---|---|
| Nintendo Entertainment System | QuickNES | `.nes`, `.fds`, `.unf`, `.unif` |
| Super Nintendo | Snes9x | `.sfc`, `.smc`, `.fig`, `.swc`, `.bs`, `.st` |
| Game Boy | Gearboy | `.gb` |
| Game Boy Color | Gearboy | `.gbc`, `.gb` |
| Game Boy Advance | mGBA | `.gba`, `.gbc`, `.gb`, `.zip` |
| Nintendo 64 | Mupen64Plus GLES2 | `.n64`, `.v64`, `.z64`, `.bin` |
| Mega Drive / Genesis | Genesis Plus GX | `.md`, `.gen`, `.bin`, `.smd` |
| Master System | Genesis Plus GX | `.sms` |
| Game Gear | Genesis Plus GX | `.gg` |
| Dreamcast | Flycast | `.cdi`, `.gdi`, `.chd` |
| Naomi / Atomiswave | Flycast | `.zip` |
| Neo Geo | FBNeo | `.zip` |
| Neo Geo Pocket | Mednafen NGP | `.ngp`, `.ngc` |
| FBNeo Arcade | FBNeo | `.zip` |
| MAME 2010 | MAME 2010 | `.zip` |
| PlayStation | PCSX ReARMed | `.cue`, `.bin`, `.chd`, `.pbp`, `.iso`, `.m3u` |
| PSP | PPSSPP | `.iso`, `.cso`, `.pbp`, `.elf`, `.prx`, `.chd` |
| PC Engine | Mednafen PCE Fast | `.pce`, `.sgx` |
| MSX / MSX2 | blueMSX | `.rom`, `.mx1`, `.mx2` |
| Atari 2600 | Stella 2014 | `.a26`, `.bin` |
| Atari 7800 | ProSystem | `.a78`, `.bin` |
| Atari Lynx | Handy | `.lnx` |
| WonderSwan | Mednafen WonderSwan | `.ws`, `.wsc` |


## Emulator cores

The emulator cores used by this project are prebuilt Libretro `.so` cores for the **Cardputer Zero / ARM64 Linux** environment.

Cores are **not all required to be present upfront**. Each core is downloaded on demand the first time it is needed, if the corresponding `.so` file is not already available locally.

If needed, cores can also be added manually by placing the `.so` files in:

```txt
/home/pi/retrozero/cores
```

For example:

```txt
/home/pi/retrozero/cores/quicknes_libretro.so
/home/pi/retrozero/cores/snes9x_libretro.so
/home/pi/retrozero/cores/mupen64plus_libretro.so
/home/pi/retrozero/cores/ppsspp_libretro.so
```

## ROM directories

By default, ROMs are expected under:

| System | Directory |
|---|---|
| NES | `/home/pi/roms/nes` |
| SNES | `/home/pi/roms/snes` |
| GB | `/home/pi/roms/gb` |
| GBC | `/home/pi/roms/gbc` |
| GBA | `/home/pi/roms/gba` |
| N64 | `/home/pi/roms/n64` |
| Mega Drive | `/home/pi/roms/md` |
| Master System | `/home/pi/roms/sms` |
| Game Gear | `/home/pi/roms/gg` |
| Dreamcast | `/home/pi/roms/dc` |
| Naomi / Atomiswave | `/home/pi/roms/naomi` |
| Neo Geo | `/home/pi/roms/neogeo` |
| FBNeo | `/home/pi/roms/fbn` |
| MAME | `/home/pi/roms/mame` |
| PS1 | `/home/pi/roms/ps1` |
| PSP | `/home/pi/roms/psp` |
| PC Engine | `/home/pi/roms/pce` |
| MSX | `/home/pi/roms/msx` |
| Atari 2600 | `/home/pi/roms/a2600` |
| Atari 7800 | `/home/pi/roms/a7800` |
| Atari Lynx | `/home/pi/roms/lynx` |
| WonderSwan | `/home/pi/roms/ws` |

You can use the **ROM Upload** features to directly import ROM to your device.

## Controls
You can rebind the keys to external USB or Bluetooth controllers, making the controls more flexible.

[Cardputer-Accessories repo](https://github.com/AndreiVladescu/Cardputer-Accessories) to get the 3D model for D-Pad that you can put on the Cardputer's keys. 

[![A render of the 3D DPAD model](https://github.com/geo-tp/Cardputer-Game-Station-Emulators/raw/xip_load/images/cardputer_gamepad_render.jpg
)](https://github.com/AndreiVladescu/Cardputer-Accessories)


## Display modes

Choose the default in **Settings > Video: Default mode** (Right/Enter = next, Left = previous):

| Mode | What it does |
|---|---|
| Fullscreen | Stretches the game to the whole 320x170 panel. |
| 4:3 | Pillarboxed 4:3 picture (226x170), nearest-neighbor scaling. Fast, but when a game is larger than the box some rows/columns are skipped. |
| 4:3 SS | Same 4:3 box, but **supersampled**: the core still renders at its native resolution and every screen pixel is the area-weighted average of all game pixels under it, so no pixel is dropped and small text stays readable. When a game is smaller than the box (e.g. Game Boy) it acts like sharp-bilinear: crisp pixels with only the seams blended. |
| 3:2 | 3:2 picture (255x170), nearest-neighbor. Matches the Game Boy Advance's shape. |
| 3:2 SS | 3:2 box, supersampled like 4:3 SS. |
| Original | No scaling at all: one game pixel per screen pixel, centered. Smaller games get black borders (GBA 240x160 shows pixel-perfect with 40 px left/right and 5 px top/bottom); larger games are cropped equally on each side. |

The mode is stored in `~/.cp0-libretro.cfg` as `default_view_mode=` `fullscreen`, `4:3`, `4:3ss`, `3:2`, `3:2ss` or `original`, and can also be forced with `CP0_DEFAULT_VIEW_MODE`.

## Saves

Save files are stored under:

```txt
/home/pi/retrozero/saves/
```

Each system has its own save subdirectory.

Example:

```txt
/home/pi/retrozero/saves/n64
/home/pi/retrozero/saves/ps1
/home/pi/retrozero/saves/psp
/home/pi/retrozero/saves/gba
```

---
