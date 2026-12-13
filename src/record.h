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

#ifndef RS_RECORD_H
#define RS_RECORD_H
#include "audio/audio.h"
#include "encoder/encoder.h"
#include "output.h"
#include <libavcodec/avcodec.h>

#define RS_RECORD_IDLE 0
#define RS_RECORD_WAITING 1
#define RS_RECORD_ACTIVE 2

// A manually started/stopped recording that streams straight to disk.
typedef struct RSRecord {
   int state;
   RSOutput output;
   RSAudioThread *audio;
   RSEncoder audioEncoder;
   AVPacket *packet;
   AVFrame *frame;
   int64_t startAfter;
   int64_t videoStart;
   int64_t audioStart;
   int64_t audioPos;
} RSRecord;

// Starts a recording beginning at the first video key-frame at or after `startAfter`
// (in AV_TIME_BASE units). `audio` may be NULL for video-only recordings.
int rsRecordStart(RSRecord *record, const AVCodecParameters *videoParams,
                  RSAudioThread *audio, int64_t startAfter);
// Feeds a newly encoded video packet (not consumed) and pulls any new audio.
int rsRecordAddPacket(RSRecord *record, const AVPacket *packet);
int rsRecordStop(RSRecord *record);
void rsRecordDestroy(RSRecord *record);

#endif
