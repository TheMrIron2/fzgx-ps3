# F-Zero GX PS3

A port of F-Zero GX to PS3 from the matching decompilation.

F-Zero GX aims to deliver a sharp, locked 1080p 60FPS experience. It has some quality of life features:

- Original 480p support
- 4:3 and 16:9 at any resolution
- Sharp, integer-scaled HUD at 1080p

We're using libspumars to dynamically spread work to all the SPEs in queues, which allows us to push high performance targets.

### Thanks & Acknowledgements

- Mayo1970: Initial porting assistance, documentation and plans; Melee-PS3 reference
- Gadega: Duskdega reference
- shagkur: nucleus-PS3 reference
- ps3dev: ps3toolchain, PSL1GHT, and the tireless work of maintainers throughout the years to make the PS3 development environment possible