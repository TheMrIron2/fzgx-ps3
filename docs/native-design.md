# F-Zero GX as a native PS3 game

How the port is meant to use the PS3, what it does today, and the order of the work. The rule: ask how a PS3 game would do it. Work that only makes a GameCube interface faster is not done when the native form is to replace it.

**ORIGINAL and NATIVE.** ORIGINAL means the game's own picture, not its own method. A change that leaves the picture the same is always on. Only a change that can be seen becomes a choice in the GRAPHICS menu.

## What the console says

A run of the Ruby Cup at 1920x1080, 23 December 2026, before HAZE AND GLASS and SOLID DRAWS. Each value is a mean of one second, a picture:

| Part | Median | 95% | Kind of work |
|---|---|---|---|
| Game thread (PPE) | 8.5 ms | 10.4 ms | The game, and writing GameCube commands |
| Graphics thread (PPE): draws | 4.2 ms | 6.9 ms | Turning GameCube state into RSX state |
| Graphics thread (PPE): other | 0.8 ms | 1.3 ms | Reading commands |
| RSX draws | 800 | 1300 | |
| Models' display lists | 520 | 990 | All from `avdisp.c` |
| Vertex jobs (SPE) | 310 | 730 | Vertices the game writes each picture |

Limit: 16.7 ms. In the heaviest corner of Sand Ocean the RSX needs 17.2 ms, and turning tiled memory off makes that 40 ms. So at 1080p **the RSX's memory traffic is the limit, not the processors.**

A game has six SPEs. How busy each was in 82 s of a Big Blue race on the PS3, at 1920x1080 with MLAA:

| Program | At work | Longest piece |
|---|---|---|
| Sound | 11% | 0.65 ms |
| Vertices | 3% | 0.01 ms |
| Command reader | 45% | 7.8 ms |
| MLAA, each of three | 15% | 3.1 ms |

So sound and vertices now share an SPE: the audio program converts vertices while it waits and between two voices, at most four windows of the queue at a time. It does not share with the command reader, whose pieces are longer than the 5 ms that sound has. The SPE this frees is a fourth one for MLAA. The last MLAA worker also decodes the start line's video. The vertices and the command reader exist only because the game speaks GameCube.

## What the RSX draws is already hardware

Dust, haze and the heat shimmer are drawn by the RSX, with its own programs, blending and textures. No processor touches their pixels. The dust is large clear sheets; the shimmer is one copy of part of the picture at a smaller size and one draw. Two parts were not native:

- Each sheet was drawn twice, for a GameCube feature the RSX lacks. At 1920x1080 the port draws it once; at lower sizes twice, as the RSX has the time.
- The PPE reads depths back from the RSX for lights that something may hide (`GXPeekZ`), about 10 a picture in a race. Every picture sent 1.2 MB of depths to main memory for that, with the slower of the RSX's two copies. Now a scaling blit takes one depth for each GameCube pixel, 0.35 MB: 0.14 ms instead of 0.41 in the test on the PS3. What the rest of the 1.07 ms is that a race without antialiasing has as "copies" is not known. A PS3 game would let the RSX count the visible pixels of a small shape. To do.

### Sand Ocean's dust

Measured per draw, the heavy corner is not many small effects but one: up to 15 clouds of dust that drift just in front of the camera, each often larger than the screen. In one picture they were 9 of the 11 screens of pixels.

They have three properties that the GameCube had no use for and the RSX has:

- They ignore depth and come one after the other.
- Their blend is 1 - (1 - picture) * (1 - cloud). So the clouds can be joined with each other first, in any order, and the result laid over the picture.
- Their texture is 64x32 texels, so one texel covers some 30 pixels at 1920x1080. A quarter of the size, across and down, loses nothing of it.

So the game draws them as one group, a veil (`ps3_gx_veil`). The RSX joins them in a 480 pixel wide picture and draws that once over the screen. It is not a choice in the menu, because the picture is the same to within the rounding of 8 bits. `veils=0` in options.txt turns it off to measure it.

The glow of engines does test depth, so it needs one step more (`ps3_gx_glow`). A flame is up to 21 sprites that face the camera, each a little farther, and only adds light. They are joined in the same small picture without depth. That picture is then laid over the screen in one draw at the depth of the farthest sprite, so it covers just what is behind the whole flame. Where the scene is between the nearest and the farthest sprite, they are drawn as before. The depth bounds test of the RSX, which the GameCube does not have, limits them to those pixels. No smaller depth buffer is needed, and edges stay as sharp as they were. This is done only when the sprites together cover more than 1.5 screens.

## The design

### Data: converted ahead of time

A converter on the PC reads the user's own disc image and writes one pack file beside it. The package never has game data in it, and the pack is never shared or committed.

- **Models:** each material becomes one indexed triangle list in the RSX's vertex formats, ordered for its vertex cache.
- **Materials:** the finished RSX state and the finished fragment and vertex programs. No program is built during a race.
- **Textures:** in the RSX's formats and layout, with their levels. Loading one is one read into its place.

This removes the format conversion that the log shows in the long pictures at course loads. The time to read the disk remains, so the pack keeps the files of a course together.

### Drawing: models, not commands

Every model goes through four functions of `avdisp.c`. Each has a model, a matrix, a set of lights and a small state. The native renderer takes over there: the game adds a small packet to a list instead of writing hundreds of GameCube commands. Solid draws can then be put in the RSX's best order: near ones first, so that it rejects hidden pixels early, and equal materials together. Clear draws keep the game's order.

Menus, text, trails and particles use the GX interface directly. They get a small native batch interface afterwards. When nothing in a race uses GX any more, the command reader, the vertex converter and the graphics thread's translation go.

### The processors

| Unit | Work |
|---|---|
| PPE thread 1 | The game's simulation, and packets for what it draws |
| PPE thread 2 | Starts the frame's jobs, hands the finished commands to the RSX, reads files |
| SPE 1 | Sound, and vertices while GX is there |
| SPE 2 to 6 | One libspumars queue of short jobs |
| RSX | All pixels |

Jobs of the queue, by frame order:

1. **Cull and sort** the frame's packets. In the demos of 8 courses 40% of the draws have nothing in the picture, and one more in six is wholly hidden. Near things first would save up to 14% of the pixels (`tools/lostwork.py`). Looking for wholly hidden draws on SPEs is not worth it: they have 0 to 2% of the pixels in Big Blue, Sand Ocean, Casino Palace and Port Town. In Big Blue and Casino Palace most of what is painted over is one large early background, so drawing that one later gets most of the gain.
2. **Skin** the models that have bones.
3. **Expand** trails, sparks and particles to vertices.
4. **Build RSX commands**, some tens of packets a job, each job into its own part of the frame's command buffer. The RSX runs the parts in order.
5. **Decode video** where there is any.

Why this shape:

- **Sound stays out of the queue.** It shares its SPE only with the vertices, whose pieces are some 10 us. nucleus-ps3 tried its mixer in the shared queue and it missed its time, because long jobs hold their SPEs.
- **Short jobs share the rest.** An SPE is free as soon as its job ends, and libspumars loads the next job while one runs.
- **The simulation stays on the PPE.** An SPE rounds single precision numbers another way than the GameCube and the PPE, so races, ghosts and replays could come out different. Only work whose result is the same bit for bit may move.
- **SPEs do not draw pixels.** Nucleus lights whole pictures on SPEs, which suits a deferred renderer with many lights. This game has little lighting for each pixel. Its cost is blending, and that is the RSX's own job.

### What this gives, and what it does not

It frees most of the graphics thread, the GameCube commands' part of the game thread and two SPEs. It takes conversion out of loading. **It does not by itself make the RSX faster** in the dusty corner: there only fewer pixels help, from near-first order, from drawing each layer once, and from smaller effect targets where they look right.

## Later: antialiasing and a sharp HUD

For after the native renderer, except the race display at 2x and anisotropic filtering, which can be tried now. Nothing here is measured on the PS3 yet. The aim is 1920x1080 at a locked 60 with antialiasing on top, so a picture needs a reserve on the RSX, not just to fit in 16.7 ms.

**Antialiasing**, a choice in the GRAPHICS menu:

| Way | Where it runs | What it costs | Fit |
|---|---|---|---|
| MSAA 2x | RSX | Twice the pixels in memory, each shaded once. About 22 MB more | First to try. Edges only |
| MSAA 4x | RSX | Twice the samples of 2x | Built, at every resolution. At 1920x1080 the PS3 took 11 to 12 ms a picture in the two heaviest courses, with 1% late. A blit of 2160 lines hung it at first; it is split now |
| SSAA 2x | RSX | Twice everything | Smooths textures and shading too. An estimate from the times at 720p and 1080p: Mute City about 14 ms, Sand Ocean 16 to 17, Casino Palace 20, so it needs the native renderer's savings |
| SSAA 4x | RSX | Four times everything | Not at 60 Hz: today's pictures take 10 to 17 ms without it |
| FXAA | RSX | One pass over the screen | Simple, but soft. The maintainer prefers the next row |
| MLAA or SMAA | SPEs | A copy to main memory and back, then SPE time | The best match: it uses the SPEs that native drawing frees, not the RSX |
| TAA | RSX or SPEs | Last picture kept, and how each pixel moved | Last. This game's speed is the hard case for it |

The menu, Antialiasing: Off, Auto (the default), MLAA, MSAA 2x and MSAA 4x. The whole benchmark on the PS3 at 1920x1080, 20 courses and 54,000 pictures: MSAA 2x has 6 late pictures and MLAA 3, and takes the RSX 8.2 ms a picture against 7.4. 81% of its seconds are below 10 ms and 99.9% below 16.7. The one second above is an eruption in Fire Field (17). SMAA is not built: its three passes would cost an estimated 2 to 3 ms in every picture. The other ways of the table are not built either.

- **At 60 on the PS3:** all of these. In a Sand Ocean replay at 1920x1080, MLAA adds 1.1 ms to the RSX's 6.6 ms and MSAA 2x 2.3 ms.
- MLAA: where the 3D ends (`ps3_gx_scene_end`), the RSX's blit takes it to main memory (1.02 ms at 1920x1080) and four SPEs smooth it. The 2D is drawn on the 3D of the picture before, which they have finished. So the RSX does not wait, the 3D is one picture later and the 2D is not. A scene like a race takes 3.2 ms on four SPEs, a hard one 5.7 ms; after 13 ms the rest stays as it was. A way without that delay, in which the RSX waited for the SPEs, cost about 3 ms more of each picture and is gone.
- The RSX clears whole blocks of lines, so a clear can write past the end of a target with two samples: here over the copies' fragment program. Such a target has a multiple of 64 lines of memory. RPCS3 does not show this.
- MSAA 2X: the EFB has two samples in each pixel, and every copy of it, for shimmer, glow, shadows and the screen, takes the mean with one filtered read. The HUD is drawn there too: its two samples are the same, so it stays as sharp. Its memory is the start of one block of 80 MB, set aside when the game starts, because later no piece of that size is left. What the antialiasing in use does not need of it is lent to the pool of full-size surfaces. The EFB's memory cannot become the picture on the screen, as it does without MSAA, so there is one copy more in each picture.
- MSAA 4x: the same with 2x2 samples in each pixel. At 1920x1080 it takes the whole block of 80 MB. The RSX's memory, of the 234 MB that a game gets, in MB: the block 80, six surfaces of its own 60, converted vertices 16, programs 2. About 75 are left for textures and copies of the EFB. An AX race at 1920x1080 with 4x in RPCS3 used 5 to 8 of them within two seconds; some 60 more were only kept from earlier, and go when the room is needed. Before, the block (40) and nine surfaces of 10.9 were separate, with 4x at 1080p left out as too large; that was wrong.
- Light at half the size, for Fire Field's eruption, was built and taken out: draws that only add light went into a picture of half the width and height with its own copy of the depths. On the PS3 it was slower in all twelve comparisons with MSAA 4x at 1920x1080, by 4 to 12 ms, whether a program or the blit copied the depths. The cause is not known, so a smaller target needs a test of its own on the PS3 before the next try. Fewer layers cost nothing extra.
- Engine jets follow the RSX's load, at every resolution and antialiasing (`jets.c`). All sprites are drawn while there is time. When a picture took more than 14.5 ms and halving would save at least 0.15 ms, every second sprite of a flame and of its trails gives its light to the one before it and goes (`burner.c`). First this is only for jets more than 10 units from the camera, if that makes up for it, and for the nearer ones after that; the nearer ones come back first. In a race the player's own jets are nearer than that, and the others are half of the pixels. Of the jets beyond 20 units it is only one pixel in twenty there, as far ones are small, so leaving out just those would save nothing. They come back after 60 pictures that would each have taken less than 13 ms with all of them, or when the jets have become too small to help. The saving is an estimate: the part of the screen that the sprites cover, times what a screen of added light takes (3 ms with 4x at 1920x1080, by Fire Field's eruption). The light moves over in 8 pictures and back in 32, so nothing jumps. Where two sprites' light is more than the blend can add, the rest is lost, so the brightest middle can be a little dimmer. Auto antialiasing counts on it: four samples with half of the sprites come before two with all of them. `jets_test` runs it against a model of the RSX, also with the estimate wrong by half and by double. The log has the count of changes and the estimate every 1800 pictures. Before aa47 this was a choice in the menu, and Half was drawn at 1920x1080 with 4x or Auto even with time left.
- Machine shadows (`shadowmap.c`): the game draws each machine from above once for a whole cup, 128x128 in the EFB, and keeps a quarter of the pixels. So these copies stay when graphics memory runs short (`TexEntry.keep`), until the game makes them again (`ps3_gx_copies_over`): in aa65 one shortage on the settings screen made every rival's shadow noise for the rest of the cup. Here the texture keeps all of them (`ps3_gx_copy_whole`), 384x308 at 1920x1080, about 10 MB more for 30 machines. The quad on the road is cut by a test of the texture's alpha, the only such hard edge in the game, and MSAA does not smooth that. So the alpha now rises over half a texel at the same place, and with MSAA it is the part of the samples that is drawn (`dev_alpha_cover`, the RSX's alpha to coverage). Without MSAA the test stays. The blend uses the EFB's alpha, so a soft edge by blending would need a second pass. The texture has 0.56 inside: with too flat a ramp RPCS3 showed the inside as dots.
- Machine models: the game takes one of four by its size in the GameCube's 448 lines, 50, 30 and 20 pixels. Here these are pixels of the picture's own height (`ps3_picture_scale`), so at 1920x1080 a machine keeps its better model 2.4 times as far away. The size below which it goes to the last one or is not drawn stays. The game also has a budget for all of them, in the times that it measured when the race began; it is larger by the same factor. In RPCS3 they took at most 566 us of 3857. The log has the numbers every 600 pictures.
- Quads without their clear parts (`cut.c`): on the PS3 they took 3 to 5 ms of the drawing thread in the menus. Keeping more of the shapes (512 by a hash, not 64) did not change that. The time went to the vertices: the machine select has 5,400 to 6,000 of them in a picture, from 67 cut quads, each worked out with about 15 compares and branches. Now `cut_plan` first finds which quads to cut, and `cut_write` writes only those, four numbers at a time and straight into the ring. In RPCS3 this went from 950 to 200 us a picture. On the PS3 the machine select's draws went from 14.3 to 11.7 ms, 2.8 ms of it the vertices; cut quads are still 1.6 ms. The log has the drawing thread's time for it ("cut quads").
- Big Blue's flyover drops pictures by the drawing thread, not the RSX: about 2000 draws at 6.8 us each, spread evenly over programs, state, textures and vertices. It did before too; the RSX's 4x hid it.
- Files: the read thread ran before the game's threads, so a read during play cost pictures: when a machine is selected, 12 reads made one picture 26 ms long and another 32 ms. It now has the game's own priority, and on the PS3 no picture was late there any more. Reads go to the system in parts of up to 256 KB, not block by block (`docs/PSL1GHT-fixes.md`, 25).
- Textures are converted by the four spare SPEs alone (`texjob.c`, `texspu.c`), up to four blocks of 64x64 texels a job, or one where the texture has at most eight, and the small levels together in one. The jobs are in the display lists' queue ("Loading", below). The PPU only plans a texture, and looks through its source for clear texels where the draw needs to know at once whether there are any. A block goes straight to its place in the RSX's memory; its clear parts, which only spare work, are known once the job is done. Those with a palette and the very long and flat stay on the PPU, as do all of them with MLAA. The code of a block (`texblock.c`) is the same on both sides; a check build (`TEX_CHECK`) compares each texture with the PPU's. In the first form of this the PPU worked along, on textures of at least 128x64 only. On the PS3 the 101 slow textures in the logs before this took 14.4 ms each: 9.9 to convert, 2.7 for the clear parts, 1.8 to send. In RPCS3, 960 textures were the same as the PPU's.
- The spare SPEs have one program for this and for the start line's video. The antialiasing program fills 249 of an SPE's 256 KB, so with MLAA it takes the SPEs over, and the PPU converts alone until MLAA is off again (`vxjob_cell.c`).
- Blocks shared with SPEs must be at a multiple of 128 bytes: atomic commands ignore the lower bits of the address and change what is there. `melee.ld` had SUBALIGN(32), which also lowers what a variable asks for; it is 128 now, and a program with a wrong address does not start.
- Looked at for the SPEs and not built (2026-12-29), as pictures made from the game's: ambient occlusion from the depths shows on a machine close up and next to nothing on seven course pictures. Glow around bright parts, a wide blur of a quarter-size picture, whitens the already bright road of Aeropolis.
- Solid surfaces with a constant alpha to write: the program gives the constant, so the RSX blends nothing (`put_alpha`). It is on in every mode.
- The pilots' faces beside a race are six small pictures. The game draws each in a corner of the EFB and copies it to a texture. With MSAA 4x at 1920x1080 the RSX's copies take 1.47 ms a picture more in a race than in the demos, which have no faces. Memory of its own with one sample for that corner did not help: on Big Blue's starting grid, where aa37 and aa39 draw the same picture, the copies took 0.58 ms less and the solid draws 0.71 ms more. It is gone. Now one face a picture is drawn again, in turn, and the others keep their textures (`face_due` in `face.c`). One with another pilot, or that flashes, is drawn at once. That is only with 4x at 1920x1080, and is to be measured.
- MLAA with MSAA was tried and taken out: the SPUs smoothed the mean of the samples. On the PS3 the user saw only the harshest edges get a little softer, and with 4x at 1920x1080 it took the RSX 17 to 21 ms in the opening of Fire Field.
- Auto: 4x, and 2x while the RSX has too much to do. The memory for 4x is reserved anyway and 2x fits into it, so a change is two memory tiles and ZCull bound anew. A third step, one sample, was tried and taken out: it saved only 1 ms against 2x in Big Blue's opening, and two slow pictures in a row, which made nothing late, turned all smoothing off for 14 s. It works at every resolution, with the estimates scaled to the pixels. It goes to 2x when a picture took more than 16.2 ms (15 until aa42), and back after 120 pictures that would each have had time for 4x, by a cautious estimate: on the times of aa37 all of Big Blue would run at 2x, 3 s of 194 in Port Town and 148 s of 859 in the benchmark. The RSX's time is known three pictures late, so 2x also comes when the load, rising as over the last two known pictures, would pass 16.2 ms by then. One slow picture alone counts for a third of its rise. A load that jumps at once can still make a picture late.
- Anisotropy on what one sees through: rain, crowds and tree sprites face the camera and take next to no samples more at 16X (0.2 million in Lightning and in Green Plant, where solid surfaces take 3.5). Big Blue's water does: one texture on 0.8 million pixels takes 4.6 million more, twice as many as all solid draws there. So while Auto is at 2x, draws that blend and write no depth have 4X at most.
- Leaves under load, built for aa65 and taken out: the RSX's alpha test dropped the faint edges of Green Plant's trees. On the PS3 the same view took 12.7 ms with it and 12.7 to 13.0 without, so pixels that the test drops cost as much as drawn ones. A smaller mipmap for the leaves saved 0.7 ms, no leaves at all 2.6, no fog 1.0 to 1.9.
- Fog (`fog_ratio_of`): each pixel's program made the fog's curve from the depth, and on the PS3 that was 1.0 to 1.9 ms of every picture on Green Plant: Intersection. The RSX has a unit for it with the GameCube's curves (`dev_fog`), so now the vertex program gives the fog's distance and the pixel only mixes the colours. On the PC the pictures differ by at most 2 of 255 in Fire Field: Cylinder Knot and Split Oval. The console's flip takes the curve away, which RPCS3 does not show, so it goes to the RSX again after each present (`fog_curve`); the PC's renderer now loses it too. Not in the unit: the reversed curves. The unit mirrors the squared curve where its distance is below 0, so at first that stayed in the pixel's program, for most of Big Blue: Ordeal. Now the vertex program stops the distance at 0. That is exact but for triangles that cross the fog's start, where the fog begins a little nearer. In 14 pairs of pictures of Big Blue: Ordeal and Drift Highway no colour differs by more than 1 of 255. At Ordeal the pixels' instructions went down by 13 to 26 percent, and on solid surfaces by 26 to 33. No course is left out: the 37 course files and the zones with a fog of their own (`lbl_1_rodata_3278`) have only linear, exponential and squared fog, or none (1, 3, 25, 26 and 43), and in the benchmark's first 650 to 700 pictures of the other 32 and of four of those, every draw with fog used the unit. Squared fog that starts away from the eye, which is what the change was for, is on 14, 27 and AX's 32 only. On 32 the pixels' instructions went down by 17 to 25 percent, and its pictures differ no more than two runs of one build do. Graphics has RSX fog unit to compare the two, until the PS3 has shown how exact the unit is. It need not match the GameCube's to the last step: it must look right to a player.
- Lists that face away (`fe_facing.h`): when the graphics thread converts a list, it also notes which ways its triangles face. The command reader's SPE drops a list when the GameCube would leave out the side that each of its triangles shows. In Big Blue's flyover that is up to 229 of some 1,900 lists a picture (RPCS3), in its race 50 to 95. Also dropped: draws whose vertices are all the same, which the game sends before each sprite of an engine's flame, some 320 a picture at the start of a race.
- The command reader's SPE can itself be what holds up a picture: in Big Blue's flyover on the PS3 it was at work 90 to 100% of the time (`fzgx-aa52.pkg`, `fzgx-aa53.pkg`), with up to 1.6 seconds without a wait for the game. An SPE has only whole loads and stores of 16 bytes, and each trip to memory waits. So its tests use vectors, a list's data come in one trip, and a list with a valid box is not read again. The log gives its time by part ("commands' SPU"). Any new test there must be weighed against this.
- Not done yet: one material at a time. The same flyover has some 1,800 lists in some 500 materials, but changes the material 1,700 times a picture, as the game draws model by model. Solid parts could be drawn in the order of their materials, where `fe_sort.h` says that they may change places.
- Tried and removed: setups that were seen before. Most of the graphics thread's time for a display list goes into finding out from the GameCube's registers what it found out for the same material in the picture before. The command reader's SPE kept a hash of the registers that say how a draw is set up and sent it before each list; the graphics thread kept programs, textures and raster state by 4096 such hashes. 90 to 93% of the setups were known, and 1.98 million of them were compared with the full work, none different. But on the PS3 it saved nothing (`fzgx-recall-test.pkg`, 10,800 pictures each way): 5.29 ms a picture without it and 5.68 with it on Big Blue: Drift Highway, 4.30 and 4.28 on Green Plant: Intersection. Programs and textures went from 41 to 9 thousandths of the thread's time, but reading the kept setup from memory went from 29 to 98. So what it waits for is memory, not its calculations. The code is in commit 7549d93ca.
- "Far parts last" (`fe_sort.h`): the command reader's SPE holds back solid parts that are large and far, and has nearer ones drawn first. Two parts change places only when their boxes are apart by more than the depth buffer rounds, so the picture is the same. It is off at first. In traces of four courses it saved at most 0.07 of 3.6 screens of pixels. Most of what is painted over is one shell of the background over another, and those must keep their order: 30,000 units away a step of the depth buffer is some 500 units.
- The flat end of a menu (`bare_enter` in `backend.c`): the screens before a race draw the pilot and the machine, copy each to a texture, clear the EFB and draw everything else flat, without depths. Several samples in each pixel give nothing there, but at 1920x1080 with 4x each blended layer cost four times the memory work and the average at the end 4.1 ms. From the clear on, those pictures go into a plain surface, which is then shown as it is. A picture that is flat all through, as the main menu, is plain from its start. If a draw with depths does follow, the plain picture is laid over the one with samples, and the next 600 pictures are drawn as before; that did not happen in 1,800 pictures of the menus. Only the edges of a few slanted background shapes lose their smoothing. The machine select screen took 19.4 ms on the PS3 before.
- Black light (`adds_some`): Fire Field's flames and lava are layers that add their colour to the picture, 3 to 5 screens of them in one picture at the start of a race there. In a third of those pixels the colour is black or rounds to it, and with several samples the RSX read and wrote all of them for nothing. The program now drops such pixels, in two instructions (`fpgen.c`). In two traced pictures that leaves 3.4 of 5.0 and 2.2 of 3.2 screens, and three of 1.1 million colour values differ, by 1 of 255. One thing can differ from the GameCube: there a black pixel of a flame still raised the picture's alpha, and the machines' shadows leave out what has a full one. It is always on.
- Faint light (`GX_RSX_FAINT`), at 1920x1080 with MSAA 4x: the same drop for pixels whose red, green and blue together add 3 of 255 or less. In the heaviest shot of Fire Field's opening a third of the light is black and a tenth is faint; two thirds of what then is left is bright, so this cannot be enough there. Each fall of lava is two layers, some 23 falls deep. Leaving one out would show on the whole course, where the PS3 has time for both; for such a shot there is Auto.
- Shimmer (`calm`): Big Blue draws the light that ripples on its water twice in each picture, over nearly the same 0.6 of the screen: behind the scenery, then in front of it. Half leaves out the first and gives the second twice its light, only at 1920x1080 with MSAA 4x. The two layers bend differently, so one alone has somewhat stronger veins of light. In aa42 it did nothing: the game multiplies these layers by their alpha, which the RSX's program does here, so the condition for plain addition was right for the trace and wrong in `calm`. The haze there stays as it is: one of its layers carries the arches of the track. On the PS3 it saves some 0.5 ms. The user found the look fine in motion, so it is always on there, and the menu's switch is gone, as is the one for faint light.
- Ripples that wait (`layer_waits`): Big Blue: Ordeal also draws the ripples on its water twice, but blends them by their alpha, which `calm` does not know. The first time is before anything else, over the whole picture, and the track and the buildings then cover most of it: up to a screen of a program of 19 instructions and 5 textures for nothing. On the PS3 the ripples were 3.2 to 4.6 ms of the pictures that came late there. Both layers are one list with one program and the same textures, and differ only in the vertex program's constants. So the first one waits, with its constants, and is drawn just before the second, where the RSX leaves out what is hidden. In traced pictures the ripples went from 0.89 screens to 0.05 and from 2.67 to 1.34, and at most 301 colour values differed, by at most 2 of 255. Always on. What it saves on the PS3 is not measured yet. Since then the two are one draw (`layer_over`): where the alpha is `a`, one layer with `1 - (1 - a)^2` covers as much as both, 0.96 for the 0.8 of most of the water. That leaves out only how the first layer's colours differ from the second's. In traced pictures the ripples halved again, 2.65 screens to 1.33 and 1.34 to 0.67, and no colour value differed by more than 1 of 255.
- Smaller levels under load (`lean`): while Auto has two samples and the RSX takes more than 14.5 ms, what one sees through, mostly Green Plant's leaves, reads its textures up to one level smaller, a quarter of a level more in each picture. A whole level saved 0.7 of 12.9 ms in a heavy view on the PS3. In RPCS3 the leaves are slightly softer with all of it. The PC's renderer has no smaller levels and cannot show it.
- Bent textures (`config_bent`) get the game's own anisotropy, 1 nearly everywhere, and not 16x; so do the ones that bend them. The places where they are read jump from pixel to pixel, so the RSX would take the most samples for nearly all of them. A texture that the same program also reads at straight places keeps 16x. This is for the hangar's walls on Big Blue: half the screen, two bent reflections of 64x64 and three more textures, most of the 3.7 ms counted as shimmer there. In RPCS3 the walls look the same. On the PS3 the opening of a Big Blue replay went from 16.9 to 16.1 ms with 4x at 1920x1080. Blended draws with a bent texture, above all Big Blue's water, now get no more than the game's own on their straight textures too (`wet`). Of the water's five textures only one was still at 16x, and the game asks for no anisotropy on any of them.
- Shaders of rsx-cgc were tried and taken out (commit `1888521aa` has the switch). The port writes its fragment programs itself (`tevgen.c`, `fpgen.c`) and does not look at how the RSX pairs instructions into passes; rsx-cgc has a model of that. By the model 164 of 430 programs got shorter, a common road material from 7 passes to 5, for 0.1 to 0.6 ms a picture. On the PS3 at 1920x1080 with MSAA 4x: 13.15 ms and 13.04 parked in Big Blue, and 11.93 and 11.93 (within 0.08) over 196 seconds of the same Fire Field replay. So shading is not what the RSX waits for with 4x: only fewer samples blended, written or copied can help there. MLAA was not measured.
- A correction: traces with MSAA counted the average of the samples as a draw that covers the whole picture, so `tools/lostwork.py` gave 1 to 2 screens of covered pixels for them. Without that it is 0.1 to 1.1 screens, mostly below 0.7.
- One clear for a picture: a draw in a corner takes only that corner of a waiting clear, and parts with a side in common are joined (`wipes_due`).
- Post antialiasing runs before the HUD too, so text stays sharp.
- TAA needs each object's matrix of the last picture. The native renderer's packets have the matrices, so it should keep the last ones from the start. Duskdega's interpolation blends recorded matrices as well; it does not blend finished pictures.

**Anisotropic filtering**, always 16x. A slanted surface needs more samples along its slope than across it. The RSX's texture units do this while they shade, for the surfaces that need it. On the PS3 at 1920x1080 it costs 0.2 ms a picture in Fire Field and 0.6 ms in Sand Ocean's worst corner, so it is not a choice in the menu (`samples` in `options.txt` still is one). The game itself asks for 4 samples on a few textures: 15 of about 1,000 in the title demo. Only textures with smaller levels take part, so the 2D costs nothing more.

**Motion blur** was built for the SPEs and taken out (2026-12-30, by the user's judgement on the PS3). At 60 pictures a second the game already gives a good sense of speed, and the blur cost too much for what it added. The code is in `dc8d9c75b` and `3c96bcbb9`. For the next idea that sends the picture through the SPEs:

- The RSX copied the 3D of a picture and its depths to main memory, four SPEs gave each pixel the mean along its way since the last picture, and the 3D was shown one picture later with the current HUD over it. That order works, and the HUD never blurs.
- The first build took 13.1 ms a picture. The second, with cheaper tiles, took 5 to 10 ms in easy places and still 12 to 13 ms in Fire Field, where up to 29 of about 480 tiles a picture ran out of time. They were always at the bottom, which looked like tearing.
- Of the SPEs' 40 to 50 ms together, 30 went to the means, 9 to the motions and 8 to 12 to moving the tiles.
- It cost the RSX 1 ms to copy a picture at 1920x1080 and 1.8 ms for a scaled copy of the depths; drawing the depths small first was meant to be cheaper.

**Integer HUD** (GRAPHICS, RACE DISPLAY). Built for the race, the title screen and the company logos before it, 2X SMOOTH by default. The game lays its 2D out on 640x480 units. At 1080 lines a unit is 2.25 pixels, so every texel is blurred over its neighbours. At exactly 2 it is sharp, and the HUD is 89% of its size. At 720 lines a unit is 1.5 pixels, so there it is 1 or 2, neither a good size: 1080p is the case that works well.

- Nearly all sprites pass through one queue (`sprite.c`, `fn_1_4F734`), so one place can scale them. Three other places set up a 2D view of their own.
- Each group keeps its place on the screen. The game already groups the race's sprites around a point across, for its own 16:9; `HUD_LINE` in `enemy_ctrl_b.c` adds the height. With whole units and a height that is a multiple of 4, every texel is exactly 2x2 pixels.
- 2X SMOOTH keeps the game's filter, 2X SHARP takes the nearest texel.
- Message boxes are always at 2x at 1920x1080 (`POPUP_BEGIN` in `ps3_popup.h`).
- The course's name and the laps before a race always have 2x, as message boxes do. Menus and messages such as the countdown keep their size: the menus mix sprites with windows of 3D and with cut-out rectangles, which must shrink together.
- Backgrounds and fades that cover the screen stay as they are.
- A sprite that the game itself draws larger or smaller than its texture is not sharp by this alone.

## 4:3 and 16:9 at any resolution

Aspect ratio in the port's Graphics menu. A first start takes the resolution and the shape of the mode that the PS3 shows, which is the best one that its display settings allow. Only what the player then sets is saved. The game's own Screen Mode in OPTIONS changes the same setting. The RSX draws only the pixels of the shape, one for one with the display's, with black bars beside a 4:3 picture:

| Resolution | 4:3 | 16:9 |
|---|---|---|
| 480p | 640x448 | 854x448 |
| 720p | 960x720 | 1280x720 |
| 1080p | 1440x1080 | 1920x1080 |

- 480p at 16:9 is not a picture squeezed into 640, the one exception to the game's own way.
- 4:3 has a quarter fewer pixels to draw and is not rescaled across.
- The sizes across are not whole multiples of 640, so `EFB_SIZE` in `backend.c` has a fraction for x as it has for y; copies and scissors round as the lines do.
- MLAA works on lines of a multiple of 128 pixels. What lies past a narrower picture makes no edges (`shown` in `smooth_shared.h`).
- In 4:3 the game does not squeeze sprite groups. A unit is then 2.25 pixels both ways at 1440x1080, so the 2x HUD shrinks its groups across as well.

## Loading

The game reads a packed file on its own thread and unpacks it there, so a load stops the picture. On the PS3 the longest stop, into the machine select, was 1.06 s: 40 small files, one after the other. 0.37 s of that was sleep, as the original waits for a retrace each time a part of 32 KB is not there yet.

- `ps3/dvd/unpack.c` unpacks up to eight bytes at a time from what is already unpacked, instead of each byte through a window. All 605 packed files of the disc give the same bytes (`ps3/tests/unpack_test.c`).
- `som.c` waits for the read itself, and unpacks each 64 KB while the next are read.
- `dvd.c` keeps the last eight small reads, each made 128 KB. The game opens a packed file twice, first for the 32 bytes that say how large it is.
- A set of files that are already unpacked was the first idea. It would make the hard disk read twice as much (381 MB for 197 MB), and unpacking is the faster of the two.
- **Unpacked ahead** (`ps3/dvd/early.c`): the game reads the packed files of some scenes into ARAM while the scene before still shows,
  among them the machines of the machine select. A thread with the lowest priority unpacks them at once, into up to 36 MB of the
  PS3's own memory, and the opening scene copies. A file that is not ready is waited for, or unpacked as before when it was not begun.
  Whatever is written to a file's place in ARAM drops its copy.
- **Display lists by the SPEs** (`ps3/gx/listjob.c`, `listspu.c`): a scene's first picture converts up to 2,500 lists. The graphics thread
  finds a list's sizes and its place in the RSX's memory, and goes on to the draw; one of the four spare SPEs reads the list, writes its
  vertices and indices there, and finds the box and the directions for the command reader. Before the RSX may go on, and
  before the game hears that its draws are done, the graphics thread waits for what is missing. Lists of up to 8 vertices, those with indexed data and the
  largest stay on the PPU, as do all of them while MLAA has the SPEs. A check build (`GX_VCACHE_CHECK`) compares each cached list with
  the PPU's conversion.
- **Files that stay in memory** (`ps3/dvd/resident.c`): the sound packs, `init/`, the courses' collision and cameras, the menus' pictures, 32 MB in all, are
  read again each time a scene opens. The mode select waited 84 ms for one pack of 4.4 MB. The read thread now reads them once, 128 KB
  at a time, whenever nobody has asked it for anything for 60 ms, and later reads are copies. Until a file is there it comes from the disk as
  before. Not for a disc that is a folder of files.
- **Waits that the GameCube needed** and the PS3 does not. Before it frees the buffer of a menu's picture, the game waited for the drawing
  and then for a retrace, once for each buffer, up to eight; the drawing is enough. After a change of the television's mode it waited two
  retraces for the television. While it waited for files it looked once a retrace; now each millisecond (`ps3_thread_spin`). The machine settings, with
  four buffers and more, stood still for 521 ms on the PS3. It waited
  for the sound's next 5 ms before and after a new sound pack; now only before.
- **Copies** (`ps3/os/copy.c`): files in memory are copied with AltiVec, 128 bytes at a time, with the next lines asked for ahead and the
  target's lines cleared instead of read. On the PS3 newlib's `memcpy` took 9.6 ms for the machine settings' files.
- **Two copies of one file**: `bmp_sel.tpl.lz` and `bmp_selgf.tpl.lz` are read into ARAM by most menus. They stay unpacked, and a read of them into ARAM
  takes that copy (`ps3_early_file`), so nothing is unpacked again.
- **Read ahead**: when the game opens `vehicle/<name>_p.arc.lz`, a player has chosen that machine, and `dvd.c` reads the rest of its pictures
  (`vehicle/<name>/`, up to 1.7 MB) at once. The machine settings want them seconds later. The six machines chosen last stay.
- **The load queue** (`ps3_load_wait` in `load.c`): the game takes one step of its queue a turn, about 40 for the machine settings, and slept up to
  1 ms after each. Now it sleeps only when the queue did not move, and an interrupt's end wakes it. In RPCS3 that opening took 47 ms, now under 12.
- **The log's own thread** (`udplog_cell.c`): a line took the thread that wrote it 0.44 ms on the PS3, and the machine settings open
  100 files, each with a line. Lines now wait in memory for a thread that sends them. Times in the log are up to 4 ms late, or more under load, and a
  crash loses the last ones. A package without `LOG_IP` never had this cost.
- **Two samples as a scene opens** (`gx_rsx_scene`): with Auto antialiasing a calm menu had four samples, and the scene after it began with them. When
  the game opens a file it goes to two, and back to four after two calm seconds as before.
- The game drew each machine of a race with each of its models as the scene opened, to measure them (`fn_1_8DBB0`): up to 120 draws, with
  their lists and textures. The times choose the models only when all machines together would take too long, which no race came near. They
  are fixed now, so the same race also gives the same pictures each time.
- The packed files that a race, a flyover, the title demo, the menus or the results open themselves also stay unpacked (`ps3_early_keep`).
- To find such places: a package built with `EXTRA_CFLAGS="-finstrument-functions -DCALL_TIMES=200"` in a `BUILD` of its own logs the calls
  of a picture whose step took over 20 ms, and `tools/calltimes.py` shows them as a tree (`ps3/os/calltrace.c`).
- The log of late pictures says how long the game waited for reads, how long it unpacked, and how often the disk was read.

## Button pictures for the pad in use

The game draws its button symbols as characters of its font (0x839F to 0x83B5), in the prompts at the foot of the menus and inside messages. For the DualShock 3 the PS3 build draws another picture in the same place; the GameCube's stay as the other set.

- `BUTTONS` in the port's menu is AUTO, GAMECUBE or PLAYSTATION. With AUTO, the pad that was used last decides, whoever holds it: a new press, or a stick moved well past its rest. Before the first input it is the GameCube's set if an adapter pad is connected, otherwise the DualShock 3's.
- The set is made from the table in `ps3/pad/pad.c` that also translates the input, so the two cannot disagree. Today A is cross, B square, X circle, Y triangle, Z R1, L and R are L2 and R2, the C stick is the right stick.
- The pictures are Kenney's Input Prompts (CC0, `ps3/pad/glyphs`). `tools/glyphs.py` gives them a dark backing, as the game's own have, and packs them during the build as 64x64 textures with smaller levels, for a size of 48 pixels at 1080 lines.
- Texts that spelled "the A Button" out, all in the controller options, now have the symbol, as the Japanese and European texts do.
- Behind the list of the controller options is a DualShock 3, a CC0 drawing by Grumbel (`ps3/pad/ds3/LICENSE.txt`), in place of the GameCube pad. The controls of the chosen row light up in it as they do in the game's. `tools/pad_picture.py` draws it with a browser and packs it in the build; a pixel of it is a pixel at 1920x1080. The list says "Left Stick", "Right Stick" and "D-Pad".
- Open: a real GameCube adapter.

## Signs that named the GameCube

A few of the game's own pictures show the GameCube's logo or name. `ps3/os/signs.c` replaces them as the texture file is opened; the disc image is not changed.

- Replaced: the two turning neon signs of Casino Palace (`bg_cas`, and `bg_com` in the other courses with that sign), the same sign and the scrolling "f-zero grand prix GameCube version" at the winning run (`bg_win_gx`), and the small print on the monitors of the interview (`st49`).
- A sign is known by its file: number of textures, place in the list, size and offset. A file that differs in any of them is left alone.
- The pictures in `ps3/os/signs` are drawn by `tools/signs.py`, not taken from anywhere. The emblem and the name on them are Sony's trademarks, for whoever distributes a build to weigh.
- Left as they are: the splashes and copyright lines, the memory card's models in the arcade instructions, and two icons in the menu's file that nothing draws.

## The PPU: AltiVec and stalls

Counted in the program of `fzgx-aa54.pkg`, and estimated with `tools/ppeprof` over the start of Big Blue and Fire Field: a model
of the PPU, not a measurement on one.

- **Little is vector code.** 456 of 1,050,067 instructions calculate with vectors: cut quads (`cut_write`) by hand, the rest GCC's
  copies and clears. The game's code is built with `-mno-altivec`. Eleven of its busiest files built with AltiVec have 166 vector
  loads and stores more and no vector arithmetic: GCC finds nothing in them to calculate four at a time.
- **The game's matrix code stays scalar.** Products, inverses and points through a matrix are 4 to 5% of the game thread. Values
  go between the scalar and vector registers only through memory, which stalls.
- **AltiVec does not make replays drift by itself** (trial of 2027-01-01, not in the game). Matrix products, copies and points through a
  matrix in AltiVec, with the same order of operations, gave the bits of the GameCube's machine code in all of `mathutil_test`. Races on
  three courses, 7,557 pictures with 30 machines, had every machine at the same place to the last bit. `vec_madd`, `vec_add` and
  `vec_sub` round as the scalar instructions do. The order matters: the same product summed from the other end had machines 40 units away
  after 15 seconds. So would estimates (`vec_re`, `vec_rsqrte`). The vector unit's usual mode also takes denormals (below 1.2e-38)
  as 0, which showed only in random numbers, never in a race. All this was on the PC, in QEMU and RPCS3. The PS3
  gave the same bits.
- **It gains nothing either.** On the PS3 a product takes 57 ns scalar and 62 in AltiVec, a point 31 and 29, a push and pop 46 and 77.
  In races the game's thread took 7.1 ms instead of 6.5 at Big Blue: Drift Highway and 6.8 instead of 6.7 at Sand Ocean: Surface Slide. GCC
  already fills the scalar pipeline with the product's independent rows. (GCC's `vec_splat` had made it four times slower still:
  docs/PSL1GHT-fixes.md, entry 26.) So these kernels stay scalar.
- **What the time goes to** on the game thread: waiting for a result just calculated 26%, the L2 cache 15%, instruction fetch 12%, loads
  just after a store to the same place 7 to 8%. On the graphics thread the last is 4%.
- **Registers are safe.** lv2 keeps the vector registers of each thread. The port's inline assembly touches none. Functions save
  v20 to v31 where they use them. `ps3/os/setjmp.S` does not save them, but nothing in the program calls it.
- **Mended:** the fog's line was calculated again for each program key (three divisions, and registers through memory), the scissor
  took four divisions a draw, a texture's size two. Together some 4% of the graphics thread. The log's own clock for the game's
  tasks took 1.8% of the game thread and now takes 0.3%.
- **Left:** `rsqrt` in `ps3/math/mathutil.c`, 4 to 6% of the game thread. A third of that is stalls between the integer and float
  sides, which the exact bits of the Gekko's estimate need. That thread has time to spare.

## The order of the work

1. **Time the RSX by group of draws** on the console: course, machines, haze, shimmer, 2D. It decides which effects need a native form.
2. **The converter and the pack**, models first. Check: each converted model gives the same picture as today's path in the PC renderer.
3. **Native model drawing** from the pack, on the PPE first. Check: the same pictures; then the console's times.
4. **The queue:** command building, skinning and expansion as jobs; the video decoder moves in.
5. **The rest of GX** in a race: trails, particles, 2D. Then the reader and converter SPEs go.
6. **Native effects**, chosen by the numbers of step 1, each with ORIGINAL kept.

Steps 2 and 3 replace the translation; nothing more is spent on making it faster.

## Sources

- [nucleus-ps3](https://github.com/ps3dev/nucleus-ps3) (MIT, Copyright (c) 2026 ps3dev): jobs on libspumars, labels between SPEs and RSX, the experience with sound.
- libspumars, part of PSL1GHT.
- Duskdega (GPL-2.0-or-later): the short fragment programs in `ps3/gx/fpgen.c` and `tevgen.c`.
