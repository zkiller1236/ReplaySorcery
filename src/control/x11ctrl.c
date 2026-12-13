/*
 * Copyright (C) 2020-2021  Joshua Minter
 *
 * This file is part of ReplaySorcery.
 *
 * ReplaySorcery is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * ReplaySorcery is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with ReplaySorcery.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "../config.h"
#include "../device/x11dev.h"
#include "control.h"
#include "rsbuild.h"
#include <stdlib.h>
#ifdef RS_BUILD_X11_FOUND
#include <X11/Xlib.h>
#endif

#define X11_CONTROL_MASK_CAPSLOCK XCB_MOD_MASK_LOCK
#define X11_CONTROL_MASK_ALT XCB_MOD_MASK_1
#define X11_CONTROL_MASK_NUMLOCK XCB_MOD_MASK_2
#define X11_CONTROL_MASK_SUPER XCB_MOD_MASK_4

#ifdef RS_BUILD_X11_FOUND
static void x11ControlGrabKey(RSXClient *client, int key, uint16_t mods, int *ret) {
   if (*ret < 0) {
      return;
   }

   xcb_generic_error_t *err;
   const RSXScreen *screen = rsXClientGetScreen(client, client->screenIndex);
   xcb_void_cookie_t ckvoid =
       xcb_grab_key_checked(client->xcb, 0, screen->root, mods, (xcb_keycode_t)key,
                            XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC);
   if ((err = xcb_request_check(client->xcb, ckvoid)) != NULL) {
      av_log(NULL, AV_LOG_ERROR, "Failed to grab key: %" PRIu8 "\n", err->error_code);
      *ret = AVERROR_EXTERNAL;
   }
}
#endif

typedef struct X11Control {
   RSXClient client;
   int saveKey;
   int recordKey;
} X11Control;

#ifdef RS_BUILD_X11_FOUND
static uint16_t x11ControlMods(int configMods) {
   uint16_t mods = 0;
   if (configMods & RS_CONFIG_KEYMOD_CTRL) {
      mods |= XCB_MOD_MASK_CONTROL;
   }
   if (configMods & RS_CONFIG_KEYMOD_SHIFT) {
      mods |= XCB_MOD_MASK_SHIFT;
   }
   if (configMods & RS_CONFIG_KEYMOD_ALT) {
      mods |= X11_CONTROL_MASK_ALT;
   }
   if (configMods & RS_CONFIG_KEYMOD_SUPER) {
      mods |= X11_CONTROL_MASK_SUPER;
   }
   return mods;
}

static int x11ControlGrab(RSXClient *client, const char *keyName, int configMods) {
   int ret = 0;
   int key = rsXClientGetKeyCode(client, (uint32_t)XStringToKeysym(keyName));
   if (key < 0) {
      return key;
   }

   uint16_t mods = x11ControlMods(configMods);
   x11ControlGrabKey(client, key, mods, &ret);
   // Also allow capslock and numslock to be enabled
   x11ControlGrabKey(client, key, mods | X11_CONTROL_MASK_CAPSLOCK, &ret);
   x11ControlGrabKey(client, key, mods | X11_CONTROL_MASK_NUMLOCK, &ret);
   x11ControlGrabKey(client, key,
                     mods | X11_CONTROL_MASK_CAPSLOCK | X11_CONTROL_MASK_NUMLOCK, &ret);
   if (ret < 0) {
      return ret;
   }
   return key;
}
#endif

static void x11ControlDestroy(RSControl *control) {
#ifdef RS_BUILD_X11_FOUND
   X11Control *x11 = control->extra;
   if (x11 != NULL) {
      rsXClientDestroy(&x11->client);
      av_freep(&control->extra);
   }

#else
   (void)control;
#endif
}

static int x11ControlWantsSave(RSControl *control) {
#ifdef RS_BUILD_X11_FOUND
   int ret = RS_CONTROL_NONE;
   X11Control *x11 = control->extra;
   xcb_generic_event_t *event;
   while ((event = xcb_poll_for_event(x11->client.xcb)) != NULL) {
      if ((event->response_type & 0x7f) == XCB_KEY_PRESS) {
         xcb_key_press_event_t *press = (xcb_key_press_event_t *)event;
         if (press->detail == x11->recordKey) {
            ret = RS_CONTROL_RECORD;
         } else if (press->detail == x11->saveKey && ret == RS_CONTROL_NONE) {
            ret = RS_CONTROL_SAVE;
         }
      }
      free(event);
   }
   return ret;

#else
   (void)control;
   return AVERROR(ENOSYS);
#endif
}

int rsX11ControlCreate(RSControl *control) {
   int ret = 0;
   X11Control *x11 = av_mallocz(sizeof(X11Control));
   control->extra = x11;
   control->destroy = x11ControlDestroy;
   control->wantsSave = x11ControlWantsSave;
   if (x11 == NULL) {
      ret = AVERROR(ENOMEM);
      goto error;
   }
   x11->saveKey = -1;
   x11->recordKey = -1;
   if ((ret = rsXClientCreate(&x11->client, NULL)) < 0) {
      goto error;
   }

#ifdef RS_BUILD_X11_FOUND
   if ((ret = x11ControlGrab(&x11->client, rsConfig.keyName, rsConfig.keyMods)) < 0) {
      goto error;
   }
   x11->saveKey = ret;
   if ((ret = x11ControlGrab(&x11->client, rsConfig.recordKeyName,
                             rsConfig.recordKeyMods)) < 0) {
      av_log(NULL, AV_LOG_WARNING, "Failed to grab record key: %s\n", av_err2str(ret));
   } else {
      x11->recordKey = ret;
   }
   ret = 0;
#endif

   return 0;
error:
   rsControlDestroy(control);
   return ret;
}
