/* vecx_dump.c — what the emulator draws ON THE BOARD and what the SDK makes of it, written to
 * the card (the VECX_TEST_DUMP variant only: it is the layer's taps on every line and every
 * frame of a program, vi_draw_tap and vi_frame_tap).
 *
 * The last RING_FRAMES frames are kept as the game runs. THE MOMENT THE FOUR BUTTONS ARE
 * DOWN TOGETHER — the gesture that leaves the game, made while the picture is wrong — they
 * are written out, oldest first, and nothing is taken after that:
 *
 *   logs/vecx_lines.txt   an F line per frame (the controller as render() saw it, the time)
 *                         and an L line per line asked of v_directDraw32, in host/bench's
 *                         format, numbered by frame
 *   logs/vecx_cmds.bin    per frame two 32-bit counts (little endian: the commands the list
 *                         had when the frame was closed, and how many of them follow) and
 *                         that many x 3 bytes — the list core 1 puts on the bus
 *                         (uvm2_bus.h, UVM2_CMD_PACK)
 *
 * A clock was tried first ("90 s after start-up") and caught the title screen.
 */
#ifdef VECX_TEST_DUMP
#include <stdint.h>
#include <stdio.h>
#include "baremetal/ff.h"

#define RING_FRAMES   8
#define LINES_MAX     400         /* a frame of Web Wars is about 160 lines */
#define CMD_MAX       6000        /* ...and about 3600 commands */
#define CMD_BYTES     3
#define ALL_BUTTONS   0x0F
#define LINE_FILE     "logs/vecx_lines.txt"
#define CMD_FILE      "logs/vecx_cmds.bin"
#define LINE_TEXT_MAX 64

extern uint32_t uvm2_now_us(void);
extern const uint8_t *uvm2_list_buffer(void);      /* the list being built: this frame's */
extern uint32_t uvm2_list_commands(void);
extern int8_t   currentJoy1X, currentJoy1Y;
extern unsigned char currentButtonState;

static struct frame {
    struct { int32_t x0, y0, x1, y1; uint8_t bright; } lines[LINES_MAX];
    int      line_count;
    int8_t   x, y;
    uint8_t  buttons;
    uint32_t us, cmd_real, cmd_count;
    uint8_t  cmds[CMD_MAX * CMD_BYTES];
} s_ring[RING_FRAMES];
static uint32_t s_frame_no;       /* frames closed so far; the one being drawn goes in slot % RING_FRAMES */
static int s_written;

void vi_draw_tap(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t brightness)
{
    struct frame *f = &s_ring[s_frame_no % RING_FRAMES];
    if (s_written || f->line_count >= LINES_MAX) return;
    f->lines[f->line_count].x0 = x0; f->lines[f->line_count].y0 = y0;
    f->lines[f->line_count].x1 = x1; f->lines[f->line_count].y1 = y1;
    f->lines[f->line_count].bright = brightness;
    f->line_count++;
}

static void put(FIL *file, const char *text, int n)
{
    UINT done;
    if (n > 0) f_write(file, text, (UINT)n, &done);
}

static void write_out(void)
{
    char text[LINE_TEXT_MAX];
    FIL file;
    UINT done;
    const uint32_t have = s_frame_no < RING_FRAMES ? s_frame_no : RING_FRAMES;
    const uint32_t first = s_frame_no - have;
    if (f_open(&file, LINE_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        for (uint32_t n = 0; n < have; n++) {
            const struct frame *f = &s_ring[(first + n) % RING_FRAMES];
            put(&file, text, snprintf(text, sizeof text, "F %u stick %d %d buttons %02X us %u\n", (unsigned)n,
                                      f->x, f->y, f->buttons, (unsigned)f->us));
            for (int i = 0; i < f->line_count; i++)
                put(&file, text, snprintf(text, sizeof text, "L %u %d %d %d %d %d\n", (unsigned)n, (int)f->lines[i].x0,
                                          (int)f->lines[i].y0, (int)f->lines[i].x1, (int)f->lines[i].y1, f->lines[i].bright));
        }
        f_close(&file);
    }
    if (f_open(&file, CMD_FILE, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        for (uint32_t n = 0; n < have; n++) {
            const struct frame *f = &s_ring[(first + n) % RING_FRAMES];
            f_write(&file, &f->cmd_real, sizeof f->cmd_real, &done);
            f_write(&file, &f->cmd_count, sizeof f->cmd_count, &done);
            f_write(&file, f->cmds, f->cmd_count * CMD_BYTES, &done);
        }
        f_close(&file);
    }
}

/* A frame is being closed: its list is complete. */
void vi_frame_tap(void)
{
    struct frame *f = &s_ring[s_frame_no % RING_FRAMES];
    if (s_written) return;
    const uint8_t *list = uvm2_list_buffer();
    uint32_t n = uvm2_list_commands();
    f->cmd_real = n;
    if (n > CMD_MAX) n = CMD_MAX;
    f->cmd_count = n;
    for (uint32_t i = 0; i < n * CMD_BYTES; i++) f->cmds[i] = list[i];
    f->x = currentJoy1X; f->y = currentJoy1Y; f->buttons = currentButtonState; f->us = uvm2_now_us();
    s_frame_no++;
    if ((currentButtonState & ALL_BUTTONS) == ALL_BUTTONS) { s_written = 1; write_out(); return; }
    s_ring[s_frame_no % RING_FRAMES].line_count = 0;
}
#endif
