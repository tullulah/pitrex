/* vi_on_sdk.h — what a program of the baremetal tree may use beyond the names
 * vectrexInterface.h already declares, when it is drawn with the uvmc2-sdk (vi_on_sdk.c says
 * how each name is provided, and vi_on_sdk.mk how a project links it).
 */
#ifndef VI_ON_SDK_H
#define VI_ON_SDK_H

#include "uvm2_pitrex_loader.h"   /* the kept block, and starting a program */

/* Declare his picture's field to the SDK (done by his v_init; a program that does not go
 * through it on every start calls this). */
void vi_tube_field(void);

/* A message that stays until button 4 is pressed. */
void vi_message(char *text);

#endif /* VI_ON_SDK_H */
