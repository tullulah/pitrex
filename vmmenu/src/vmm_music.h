/* vmm_music.h — the menu's music (menu.ym at the card's top); vmm_music.c says how. */
#ifndef VMM_MUSIC_H
#define VMM_MUSIC_H

void vmm_music_start(void);   /* loads the file the first time; silent if there is none */
void vmm_music_frame(void);   /* between frames: the registers of the tune's current tick */
void vmm_music_stop(void);    /* silence; the writes go out with the next frame */
void vmm_greeting(void);      /* the start-up voice (pitrexSample.raw), with the bus to itself */

#endif
