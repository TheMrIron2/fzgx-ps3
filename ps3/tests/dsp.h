#ifndef PS3_TESTS_DSP_H
#define PS3_TESTS_DSP_H

// An interpreter of the GameCube's DSP, to run the game's own mixer program beside the port's.
#include <stdint.h>

// Starts a program at its first instruction. aram has 16 MB. coef has the 2048 words of the coefficient ROM.
void dsp_start(const uint16_t* program, unsigned words, unsigned entry, const uint8_t* aram, const uint16_t* coef);
// Gives the program one mail, and runs until it waits for the next one.
void dsp_mail(uint32_t mail);
// Runs until the program waits for a mail.
void dsp_run(void);
// The last mail from the program.
extern uint32_t dsp_last_mail;
extern uint64_t dsp_steps;
// Prints each instruction's address and the registers to stderr if set.
extern int dsp_trace;
extern uint8_t dsp_seen[0x2000];

#endif
