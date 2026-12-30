# F-Zero GX PS3

A port of F-Zero GX to PS3 from the [matching decompilation](https://github.com/karamzov123/fzero-gx-decomp).

F-Zero GX PS3 offers:

- Faithful 480p support
- 4:3 and 16:9 at any resolution
- Sharp, integer-scaled HUD at 1080p
- Locked 1080p 60FPS with 2x MSAA
- Support for MLAA and MSAA
- Dynamic graphics optimisation^
- 16x anisotropic filtering

^ Under heavy load at 1080p, certain effects will reduce to save bandwidth. Antialiasing also has an "auto" option that will select 2x or 4x MSAA depending on load.

## Installation

Install the PKG file to your PS3 and copy an NTSC ISO of F-Zero GX to /game/FZGX00001/USRDIR/games/.

### Thanks & Acknowledgements

- Mayo1970: Initial porting assistance and plan; Melee-PS3 reference
- Gadega: Duskdega reference
- shagkur: nucleus-PS3 reference
- ps3dev: ps3toolchain, PSL1GHT, and the tireless work of maintainers throughout the years to make the PS3 development environment possible
- karamzov123: F-Zero GX decompilation
