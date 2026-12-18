/* psg_bt.h — the console's sound chip played on the Bluetooth speaker. psg_bt.c says how. */
#ifndef PSG_BT_H
#define PSG_BT_H
#include <stdint.h>
enum { PSG_BT_HZ = 32000 };                     /* samples a second: the SDK's jack rate */
int     psg_bt_on(void);                        /* 1 while the monitor has a speaker taking sound */
void    psg_bt_write(int reg, uint8_t value);   /* a register, 0..13 */
uint8_t psg_bt_reg(int reg);
int     psg_bt_space(void);                     /* samples to render now for the speaker never to run dry */
void    psg_bt_render(int samples);             /* with the registers as they are */
#endif
