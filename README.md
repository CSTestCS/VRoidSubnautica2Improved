# VRoid Avatar for Subnautica 2 - wetness settings

Adds a settings file to VRoid Avatar 1.1.1 that controls how each material option looks and moves when wet.

## Use

Install the zip like the original mod and start the game once. This creates
`Subnautica2\Binaries\Win64\ue4ss\Mods\VRoidAvatar\wetness.ini`, with one section per entry of the mod's material
list and the mod's own values filled in (see [wetness.default.ini](wetness.default.ini)):

```ini
; Cotton jersey
[cotton]
roughness    = 0.25
metallic     = 0
specular     = 1
darkening    = 0.4
transparency = 0
gravity      = 1
```

| Setting | Range | Fully wet result |
|---|---|---|
| `roughness` | 0-1 | 0 is a mirror-like shine, 1 is no shine |
| `metallic` | 0-1 | 1 is metal |
| `specular` | 0-2 | strength of highlights compared with dry |
| `darkening` | 0-1 | 0 keeps the dry colour, 1 is black |
| `transparency` | 0-1 | 0 is solid, 1 is invisible |
| `gravity` | 0-5 | pull on wet hair and cloth compared with normal |

- Saving the file while the game runs applies it within a second. Deleting it restores the defaults.
- The dry look never changes; materials fade between dry and wet as before.
- `gravity` only affects parts that swing (hair, skirts, and so on).
- `transparency` and `specular` depend on what the game ships. If something is missing, the mod keeps the
  solid or unchanged look and says so in `VRoidWetness.log`, next to `wetness.ini`. Mistakes in the file are listed
  there too.
- See-through parts use blended rendering, so overlapping layers (hair especially) can sort imperfectly.

## How it works

`VRoidAvatar.dll` is unmodified. `VRoidWetness.dll` (`src/wetness.cpp`) hooks it in memory, only when it is exactly
version 1.1.1; with any other version it does nothing and logs that. `Scripts/main.lua` loads it.

`./build.sh` builds the DLL and `dist/*.zip`. `tests/run.sh` runs the real `VRoidAvatar.dll` under Wine against a fake
engine.
