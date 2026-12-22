// The benchmark: the title's demo race on each course in a fixed order, from fixed random seeds, with the time of every
// picture. The setting "bench" turns it on: "<pictures a course> [course,course...]". title.c calls these.
#ifndef PS3_OS_BENCH_H
#define PS3_OS_BENCH_H

// Replaces a random seed that comes from the clock, if the benchmark is on: the game's at its start, and the other
// machines' at each race (the one that a replay keeps).
void ps3_bench_seed(unsigned* seed);
// The next course of the tour, or `chosen` with no benchmark or after its end.
int ps3_bench_course(int chosen);
// True from the choice of a course until the end of the tour.
int ps3_bench_on(void);
// For the same race every time: while the tour runs, sets the game's random numbers and frame counters back. The loading
// takes a varying number of frames, so each step into the race calls this.
void ps3_bench_restart(void);
// Once a picture of the demo race. Returns 1 on a course's first picture, 2 once it has shown them all, 0 otherwise.
int ps3_bench_picture(void);

// For measurements: whether the setting "options" has this word. "no-reader": the GP thread reads the GX commands, not an
// SPU. "no-overlap": the game waits for the end of each picture's drawing before it goes on.
int ps3_option(const char* word);
// The second, for the game's files.
int ps3_frames_apart(void);

#endif
