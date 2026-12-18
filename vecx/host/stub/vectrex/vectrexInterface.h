/* host bench: what the emulator core uses of the baremetal tree's library. The console's
 * side (the real VIA, the bus delays) is nothing here; what the core asks to be DRAWN outside
 * its own list of lines is recorded by bench.c. */
#ifndef HOST_VI_H
#define HOST_VI_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define VIA_t1_cnt_lo 0x04
#define VIA_t1_cnt_hi 0x05
#define DELAY_Y_SET_DIRECT 0
#define SET_YSH_IMMEDIATE_8(v)  ((void)0)
#define SET_XSH_IMMEDIATE_8(v)  ((void)0)
#define SET_SHIFT_REG(v)        ((void)0)
#define I_SET(a, v)             ((void)0)
#define GET(a)                  0
#define ADD_DELAY_CYCLES(n)     ((void)0)

/* The core calls the library without always agreeing with its prototypes (its own files are
 * built with implicit declarations allowed): only the variables are declared here, and
 * bench.c defines the functions. */
extern int cycleEquivalent, swapPorts;
extern int8_t currentJoy1X, currentJoy1Y, currentJoy2X, currentJoy2Y;
extern uint8_t currentButtonState;
extern int usePipeline, bufferType;
#endif
