/* radios.h — the resident monitor (Bluetooth, WiFi) inside Malban's emulator. radios.c says how. */
#ifndef RADIOS_H
#define RADIOS_H
#include <stdint.h>
void    radios_idle(int waiting);                               /* the emulated program asks whether the frame's timer is out */
void    radios_overdue(void);                                   /* between slices: the turn of a program that never asks */
uint8_t radios_buttons(uint8_t v);                              /* the console's buttons as read (0: held), with the controller's */
uint8_t radios_port_b(uint8_t v, uint8_t orb, uint8_t ora);     /* port B as read, its comparator answering for the controller */
int     radios_take(int reg, uint8_t value);                    /* a PSG register written; 1: it is Bluetooth's now, not the console's */
uint8_t radios_strobe(uint16_t address, uint8_t data, int reg); /* a VIA write on its way to the console */
#endif
