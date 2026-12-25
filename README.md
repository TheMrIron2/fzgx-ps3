# F-Zero GX PS3

A port of F-Zero GX to PS3 from the matching decompilation.

F-Zero GX PS3 offers:

- Faithful 480p support
- 4:3 and 16:9 at any resolution
- Sharp, integer-scaled HUD at 1080p
- Locked 1080p 60FPS
- Support for MLAA and 2x MSAA^
- 16x anisotropic filtering

^ MSAA struggles to hold 60FPS at 1080p. Recommended for 720p. At 1080p, MLAA is recommended for a solid 60FPS instead.

The MLAA solution is spread across 3 or 4 SPEs for high performance.

### Thanks & Acknowledgements

- Mayo1970: Initial porting assistance, documentation and plans; Melee-PS3 reference
- Gadega: Duskdega reference
- shagkur: nucleus-PS3 reference
- ps3dev: ps3toolchain, PSL1GHT, and the tireless work of maintainers throughout the years to make the PS3 development environment possible
