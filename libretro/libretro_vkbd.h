#ifndef _LIBRETRO_VKBD_H
#define _LIBRETRO_VKBD_H

#include "config.h"

/* the core option; Select does nothing when it is off */
extern bool vkbd_enabled;

/* reads port 1's pad: Select, and the keys while the keyboard is shown */
void VKBD_Input(void);
bool VKBD_Visible(void);
/* hides it and lets go of the keys it holds */
void VKBD_Disable(void);
/* sends a frame to the frontend, with the keyboard drawn over it when shown;
 * changed false sends a dupe when it is not */
void VKBD_Present(const Bit8u *frame, bool changed, unsigned w, unsigned h, unsigned pitch);

#endif
