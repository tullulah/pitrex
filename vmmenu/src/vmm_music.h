/* vmm_music.h — the menu's music (menu.ym or menu.pcm at the card's top); vmm_music.c says how. */
#ifndef VMM_MUSIC_H
#define VMM_MUSIC_H

void vmm_music_start(void);   /* the one chosen; loads its file the first time, silent if there is none */
void vmm_music_frame(void);   /* after each frame goes out: what is due of it */
void vmm_music_stop(void);    /* silence; the writes go out with the next frame */
void vmm_greeting(void);      /* the start-up voice (pitrexSample.raw), with the bus to itself */

/* Settings > Sound: which music, and whether the start-up voice is heard; kept on the card
 * (config/sound.cfg). The setters apply at once and answer 0 if the card was not written. */
enum { VMM_MUSIC_OFF, VMM_MUSIC_CHIP, VMM_MUSIC_RECORDING };
int vmm_music_has(int which);     /* the card has it (off: always) */
int vmm_music_choice(void);
int vmm_music_choose(int which);
int vmm_voice(void);
int vmm_voice_set(int on);

#endif
