// The benchmark: the title's demo race on each course in a fixed order, from fixed random seeds, with the time of every
// picture. The options' menu starts it (pad/menu.c), or the setting "bench" at the game's start: "<pictures a course>
// [course,course...]". title.c calls these.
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
// The menu's row: asks for the tour, or takes that back, or ends the tour.
void ps3_bench_toggle(void);
// The tour was asked for and has not begun. mode.c begins it once the game is in the title or the main menu.
int ps3_bench_wanted(void);
void ps3_bench_begin(void);
void ps3_bench_stop(void);
// The course's place in the tour, from 1, and how many there are. 0: the tour does not run.
int ps3_bench_place(int* of);

#endif
