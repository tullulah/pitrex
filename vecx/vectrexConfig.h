/* vectrexConfig.h — which emulator the baremetal tree's vectrexBase/ builds into, here.
 *
 * Each of the tree's Vectrex emulators is the same sources with its own copy of this file
 * (vecx.speedy, vecx.exact, vecx.vectorblade, vecx.lineart), and every one of those defines
 * DIRECT_EMULATION: the emulated program's writes to its VIA are passed on to the console's
 * real VIA, with the emulated time between them. That is exactly what this board does badly —
 * every access costs two bus cycles — and it is why those programs depend on a calibration.
 *
 * THIS ONE DOES NOT DEFINE IT. The sources then do what vecx did before PiTrex existed: they
 * emulate the VIA, the DAC and the integrators as well, follow the beam, and end each frame
 * with a list of the lines it drew. That list is drawn with v_directDraw32 — here, the
 * uvmc2-sdk, with its calibration and its own timing of the bus.
 */
#ifndef __VECX_CONFIG_H
#define __VECX_CONFIG_H

#define CUTOM_INIT              /* the game to run is the menu's first parameter (customInit) */

#include <vectrex/osWrapper.h>
#include <vectrex/vectrexInterface.h>

#include "e6522.h"
#include "e6809.h"
#include "edac.h"

extern uint8_t cart[32768*9];
void loadVectrexBin(char *selectedName, uint8_t *loadMem);

/* if 1 is returned, the normal vecx init is also run! (the tree's own customInit) */
static inline int customInit()
{
  char *p = getLoadParameter(0);
  if (p == 0) return 1;
  if (*p == 0) return 1;
  loadVectrexBin(p, cart);
  return 0;
}

#endif
