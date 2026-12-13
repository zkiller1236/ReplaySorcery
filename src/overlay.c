/*
 * Copyright (C) 2026  ReplaySorcery developers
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

#include "overlay.h"
#include "rsbuild.h"
#include "util.h"
#include <stdlib.h>

int rsOverlayShow(RSOverlay *overlay, uint32_t color, int width) {
#ifdef RS_BUILD_X11_FOUND
   int ret;
   rsOverlayHide(overlay);
   if ((ret = rsXClientCreate(&overlay->client, NULL)) < 0) {
      return ret;
   }

   const RSXScreen *screen = rsXClientGetScreen(&overlay->client, overlay->client.screenIndex);
   int sw = screen->width_in_pixels;
   int sh = screen->height_in_pixels;
   // top, bottom, left, right
   const int rects[4][4] = {
       {0, 0, sw, width},
       {0, sh - width, sw, width},
       {0, 0, width, sh},
       {sw - width, 0, width, sh},
   };
   uint32_t values[] = {color, 1};
   for (int i = 0; i < 4; ++i) {
      xcb_window_t window = xcb_generate_id(overlay->client.xcb);
      xcb_create_window(overlay->client.xcb, XCB_COPY_FROM_PARENT, window, screen->root,
                        (int16_t)rects[i][0], (int16_t)rects[i][1],
                        (uint16_t)rects[i][2], (uint16_t)rects[i][3], 0,
                        XCB_WINDOW_CLASS_INPUT_OUTPUT, screen->root_visual,
                        XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT, values);
      xcb_map_window(overlay->client.xcb, window);
      overlay->windows[i] = window;
   }
   xcb_flush(overlay->client.xcb);
   overlay->shown = 1;
   return 0;

#else
   (void)overlay;
   (void)color;
   (void)width;
   return AVERROR(ENOSYS);
#endif
}

void rsOverlayHide(RSOverlay *overlay) {
#ifdef RS_BUILD_X11_FOUND
   if (overlay->shown) {
      for (int i = 0; i < 4; ++i) {
         xcb_destroy_window(overlay->client.xcb, overlay->windows[i]);
      }
      // Wait for the server to process the destroys before continuing
      free(xcb_get_input_focus_reply(overlay->client.xcb,
                                     xcb_get_input_focus(overlay->client.xcb), NULL));
      overlay->shown = 0;
   }
   rsXClientDestroy(&overlay->client);

#else
   (void)overlay;
#endif
}
