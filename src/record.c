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

#include "record.h"
#include "audio/aencoder.h"
#include "config.h"
#include "util.h"

static AVRational recordStreamTimeBase(RSRecord *record, int stream) {
   return record->output.formatCtx->streams[stream]->time_base;
}

static int recordDrainAudio(RSRecord *record) {
   int ret;
   const AVRational codecTimeBase = {1, record->audio->buffer.params->sample_rate};
   while ((ret = rsEncoderNextPacket(&record->audioEncoder, record->packet)) >= 0) {
      av_packet_rescale_ts(record->packet, codecTimeBase, recordStreamTimeBase(record, 1));
      record->packet->stream_index = 1;
      if ((ret = rsOutputWrite(&record->output, record->packet)) < 0) {
         return ret;
      }
   }
   if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
      return 0;
   }
   return ret;
}

static int recordSendAudio(RSRecord *record, int count) {
   int ret;
   RSAudioBuffer *buffer = &record->audio->buffer;
   AVFrame *frame = record->frame;
   frame->format = buffer->params->format;
   if ((ret = av_channel_layout_copy(&frame->ch_layout, &buffer->params->ch_layout)) <
       0) {
      return ret;
   }
   frame->sample_rate = buffer->params->sample_rate;
   frame->nb_samples = count;
   frame->pts = record->audioPos - record->audioStart;
   if ((ret = av_frame_get_buffer(frame, 0)) < 0) {
      return ret;
   }
   rsAudioBufferRead(buffer, record->audioPos, count, frame);
   record->audioPos += count;
   ret = rsEncoderSendFrame(&record->audioEncoder, frame);
   av_frame_unref(frame);
   return ret;
}

// Encodes all complete audio frames available so far (or everything, if final).
static int recordPullAudio(RSRecord *record, int final) {
   int ret = 0;
   if (record->audio == NULL || record->state != RS_RECORD_ACTIVE) {
      return 0;
   }

   RSAudioBuffer *buffer = &record->audio->buffer;
   int frameSize = record->audioEncoder.params->frame_size;
   if (frameSize <= 0) {
      frameSize = 1024;
   }
   rsAudioThreadLock(record->audio);
   int64_t bufStart = buffer->endTime - buffer->size;
   if (record->audioPos < bufStart) {
      av_log(NULL, AV_LOG_WARNING, "Recording fell behind audio buffer, skipping\n");
      record->audioPos = bufStart;
   }
   // Drain after every frame: the encoder only queues a few frames and returns EAGAIN
   while (ret >= 0 && buffer->endTime - record->audioPos >= frameSize) {
      if ((ret = recordSendAudio(record, frameSize)) >= 0) {
         ret = recordDrainAudio(record);
      }
   }
   if (ret >= 0 && final && buffer->endTime > record->audioPos) {
      if ((ret = recordSendAudio(record, (int)(buffer->endTime - record->audioPos))) >=
          0) {
         ret = recordDrainAudio(record);
      }
   }
   rsAudioThreadUnlock(record->audio);
   if (ret < 0) {
      return ret;
   }

   if (final && (ret = rsEncoderSendFrame(&record->audioEncoder, NULL)) < 0) {
      return ret;
   }
   return recordDrainAudio(record);
}

int rsRecordStart(RSRecord *record, const AVCodecParameters *videoParams,
                  RSAudioThread *audio, int64_t startAfter) {
   int ret;
   rsClear(record, sizeof(RSRecord));
   record->audio = audio;
   record->startAfter = startAfter;
   record->packet = av_packet_alloc();
   record->frame = av_frame_alloc();
   if (record->packet == NULL || record->frame == NULL) {
      ret = AVERROR(ENOMEM);
      goto error;
   }
   if (audio != NULL) {
      if ((ret = rsAudioEncoderCreate(&record->audioEncoder, audio->buffer.params)) < 0) {
         goto error;
      }
   }
   if ((ret = rsOutputCreate(&record->output, rsConfig.recordFile)) < 0) {
      goto error;
   }
   rsOutputAddStream(&record->output, videoParams);
   if (audio != NULL) {
      rsOutputAddStream(&record->output, record->audioEncoder.params);
   }
   // No faststart: rewriting a long recording on stop would stall capture
   if ((ret = rsOutputOpen(&record->output, 0)) < 0) {
      goto error;
   }

   av_log(NULL, AV_LOG_INFO, "Recording started\n");
   record->state = RS_RECORD_WAITING;
   return 0;
error:
   rsRecordDestroy(record);
   return ret;
}

int rsRecordAddPacket(RSRecord *record, const AVPacket *packet) {
   int ret;
   if (record->state == RS_RECORD_IDLE) {
      return 0;
   }
   if (record->state == RS_RECORD_WAITING) {
      if (!(packet->flags & AV_PKT_FLAG_KEY) || packet->pts < record->startAfter) {
         return 0;
      }
      record->videoStart = packet->pts;
      if (record->audio != NULL) {
         record->audioStart =
             av_rescale(packet->pts, record->audio->buffer.params->sample_rate, AV_TIME_BASE);
         record->audioPos = record->audioStart;
      }
      record->state = RS_RECORD_ACTIVE;
   }

   if ((ret = av_packet_ref(record->packet, packet)) < 0) {
      return ret;
   }
   record->packet->pts -= record->videoStart;
   record->packet->dts -= record->videoStart;
   record->packet->stream_index = 0;
   av_packet_rescale_ts(record->packet, AV_TIME_BASE_Q, recordStreamTimeBase(record, 0));
   if ((ret = rsOutputWrite(&record->output, record->packet)) < 0) {
      return ret;
   }
   return recordPullAudio(record, 0);
}

int rsRecordStop(RSRecord *record) {
   int ret;
   if (record->state == RS_RECORD_IDLE) {
      return 0;
   }
   if (record->state == RS_RECORD_WAITING) {
      av_log(NULL, AV_LOG_WARNING, "Recording stopped before it started\n");
      char *path = record->output.path;
      record->output.path = NULL;
      rsRecordDestroy(record);
      if (path != NULL) {
         remove(path);
         av_freep(&path);
      }
      return 0;
   }

   if ((ret = recordPullAudio(record, 1)) < 0) {
      goto error;
   }
   if ((ret = rsOutputClose(&record->output, rsConfig.recordCommand)) < 0) {
      goto error;
   }
   av_log(NULL, AV_LOG_INFO, "Recording stopped\n");

   ret = 0;
error:
   rsRecordDestroy(record);
   return ret;
}

void rsRecordDestroy(RSRecord *record) {
   rsOutputDestroy(&record->output);
   rsEncoderDestroy(&record->audioEncoder);
   av_frame_free(&record->frame);
   av_packet_free(&record->packet);
   rsClear(record, sizeof(RSRecord));
}
