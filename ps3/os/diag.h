// Counters and states that the VI heartbeat logs once a second (step 3 diagnostics). Defined in intr.c.
#ifndef PS3_OS_DIAG_H
#define PS3_OS_DIAG_H

#define PS3_CALLTRACE_DEPTH 64
#define PS3_CALLTRACE_RECENT 8
#define PS3_MAIN_WHERE 8

typedef struct Ps3Diag {
    // OSDisableInterrupts calls made by the main thread.
    volatile unsigned main_disables;
    volatile unsigned alarms, pad_reads, retrace_waits, card_calls;
    volatile unsigned dvd_reads, dvd_callbacks, arq_posts, arq_callbacks;
    // What the GP thread waits for: 0 nothing, 1 ring data, 2 a display flip, 3 an RSX label.
    volatile unsigned gp_wait;
    volatile unsigned gp_op, gp_draw;
    // 1 while the GX producer waits for ring space.
    volatile unsigned ring_space_wait;
    // The longest a ready game thread waited for a less urgent one to call the OS (thread.c), in time base ticks.
    volatile unsigned long long switch_late_max;
    volatile unsigned vblanks;
    // Connected pads, and the first one's PS3_PAD_* buttons (ps3/pad/pad_cell.h).
    volatile unsigned pads, pad0_buttons;
    // A/B (Select): pad.c names its modes (2^26, 2^27 the GP's). Older: 1 no batching/list cache, 1024 no list cache,
    // 2 VP reloads, 4 all consts, 8/32 wait/flush a draw, 64/128/256 barrier before consts/VPs/texs, 512 present wait.
    volatile unsigned gx_ab;
    // Set by the RPCS3 build's automatic press: log each interrupt taken.
    volatile unsigned trace;
    // Call trace build only (calltrace.c): the main thread's function entries and its open calls, innermost last.
    volatile unsigned main_calls, main_depth;
    unsigned long long watch_value, watch_seen;
    volatile unsigned watch_hit, watch_on_main, watch_depth;
} Ps3Diag;

// Long waits for a thread switch (thread.c): the main thread's last OS call before the wait, and the call that ended it.
#define PS3_LATE_SITES 16
typedef struct Ps3Late {
    unsigned long long ticks;
    void* before[PS3_MAIN_WHERE];
    void* after[PS3_MAIN_WHERE];
    unsigned thread; // its slot; the places are the main thread's
} Ps3Late;

// Apart, because the *_cell.c files have 8-byte pointers and the others 4-byte ones (ps3/Makefile).
typedef struct Ps3DiagAt {
    // The return addresses up the main thread's stack at its last OSDisableInterrupts, innermost first: where a
    // stop happened (vi.c logs them once the main thread stops).
    void* volatile main_where[PS3_MAIN_WHERE];
    // The thread that holds the interrupt lock, by name; NULL when none does.
    const char* volatile intr_owner;
    // The handler step that runs, by name; NULL outside the handlers.
    const char* volatile intr_site;
    // The GP thread's step (a name), the last opcode it read, and the backend's last draw: where it stopped.
    const char* volatile gp_site;
    // The thread queue the main thread sleeps on (OSSleepThread), NULL while it runs.
    const void* volatile main_sleep;
    void* volatile main_stack[PS3_CALLTRACE_DEPTH];
    void* volatile main_recent[PS3_CALLTRACE_RECENT];
    // A software watchpoint: the first traced call, on any thread, that sees *watch differ from watch_value.
    // watch_site is in the function that ran when the word changed; the main stack is copied at that call.
    unsigned long long* volatile watch;
    void* volatile watch_fn;
    void* volatile watch_site;
    void* volatile watch_stack[PS3_CALLTRACE_DEPTH];
} Ps3DiagAt;

extern Ps3Diag ps3_diag;
extern Ps3DiagAt ps3_diag_at;
extern Ps3Late ps3_late[PS3_LATE_SITES];
extern volatile unsigned ps3_late_count;

// The free memory after the arena (OSInit), in MB. The heartbeat repeats it: a console's network loses the first lines.
extern unsigned ps3_free_mb;

// Weak: the host tests link intr.c without calltrace.c.
void ps3_calltrace_main(void) __attribute__((weak));

#endif
