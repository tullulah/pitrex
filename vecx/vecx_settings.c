/* vecx_settings.c -- the SDK's OPTIONS screen before the emulated console starts: REFRESH,
 * BRIGHTNESS, CONTROLS and CALIBRATE, where STAGE W / H / X / Y set the picture's size and place
 * (to fit an overlay). One file for every cartridge, config/VECXSDK.CFG: they share the tube.
 * With START IN GAME the cartridge starts at once, and button 4 held at start-up opens it. */
#include "uvm2_config.h"
#include "vecx_seams.h"

/* What is drawn while the size is set: the BIOS's outer frame (its intro), as a console has it. */
#define SDK_SCALE 160                      /* DRAW_SCALE as it comes; a constant table needs one */
#define AT(v) ((int16_t)((v) * VECX_SDK_UNIT / SDK_SCALE))
#define FRAME_X AT(FRAME_RAW_X)
#define FRAME_Y AT(FRAME_RAW_Y)
enum { FRAME_RAW_X = 11219, FRAME_RAW_Y = 16321 };     /* host/bench's P lines, the farthest from the centre */
static const int16_t s_frame[] = { 5, -FRAME_X, -FRAME_Y, FRAME_X, -FRAME_Y, FRAME_X, FRAME_Y, -FRAME_X, FRAME_Y, -FRAME_X, -FRAME_Y, 0 };

void uvm2_game_settings(void)
{
    uvm2_config_title("VECTREX");
    uvm2_config_game("VECXSDK", UVM2_SETTING_OPTIONS);
    uvm2_config_stage_ref(s_frame);
    uvm2_config_load();
}
