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

#ifndef RS_OVERLAY_H
#define RS_OVERLAY_H
#include "device/x11dev.h"

typedef struct RSOverlay {
   RSXClient client;
   uint32_t windows[4];
   int shown;
} RSOverlay;

// Shows a thin coloured outline around the whole screen.
int rsOverlayShow(RSOverlay *overlay, uint32_t color, int width);
void rsOverlayHide(RSOverlay *overlay);

#endif
