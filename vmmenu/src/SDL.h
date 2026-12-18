/* SDL.h — not SDL. VMMenu's sources name its keys by SDL's scancodes (vmmstddef.h) when built
 * for Linux, which is the build this port takes; these are those numbers (the USB keyboard
 * usage codes SDL2 uses), and nothing else of SDL. The stock vmmenu.cfg spells the same
 * numbers out (k_startgame = 0x001e ...). */
#ifndef VMM_UVM2_SDL_H
#define VMM_UVM2_SDL_H

#define SDL_SCANCODE_1       0x1E
#define SDL_SCANCODE_2       0x1F
#define SDL_SCANCODE_5       0x22
#define SDL_SCANCODE_ESCAPE  0x29
#define SDL_SCANCODE_SPACE   0x2C
#define SDL_SCANCODE_GRAVE   0x35
#define SDL_SCANCODE_RIGHT   0x4F
#define SDL_SCANCODE_LEFT    0x50
#define SDL_SCANCODE_DOWN    0x51
#define SDL_SCANCODE_UP      0x52
#define SDL_SCANCODE_LCTRL   0xE0
#define SDL_SCANCODE_LSHIFT  0xE1
#define SDL_SCANCODE_LALT    0xE2
#define SDL_SCANCODE_RSHIFT  0xE5

#endif
