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

#include "audio/abuffer.h"
#include "audio/audio.h"
#include "buffer.h"
#include "command/command.h"
#include "config.h"
#include "control/control.h"
#include "device/device.h"
#include "encoder/encoder.h"
#include "log.h"
#include "output.h"
#include "overlay.h"
#include "record.h"
#include "util.h"
#include <libavutil/avutil.h>
#include <libavutil/time.h>
#include <signal.h>

static RSDevice videoDevice;
static RSEncoder videoEncoder;
static RSBuffer videoBuffer;
static AVPacket *videoPacket;
static AVFrame *videoFrame;
static RSAudioThread audioThread;
static RSControl controller;
static RSRecord record;
static RSOverlay overlay;
// While the start outline is shown, the time at which to hide it and begin recording
static int64_t recordPendingUntil = 0;
static int silence = 0;
static volatile sig_atomic_t running = 1;

static void mainSignal(int sig) {
   av_log(NULL, AV_LOG_INFO, "\nExiting...\n");
   running = 0;
   signal(sig, SIG_DFL);
}

static int mainCommand(const char *name) {
   if (strcmp(name, "kms-devices") == 0) {
      return rsKmsDevices();
   } else if (strcmp(name, "kms-service") == 0) {
      return rsKmsService();
   } else if (strcmp(name, "save") == 0) {
      return rsControlSave();
   } else if (strcmp(name, "record") == 0) {
      return rsControlRecord();
   } else {
      av_log(NULL, AV_LOG_ERROR, "Unknown command: %s\n", name);
      return AVERROR(ENOSYS);
   }
}

static void mainUnsilence(void) {
   if (silence) {
      rsLogSilence(-1);
      silence = 0;
   }
}

static int mainStep(void) {
   int ret;
   while ((ret = rsEncoderNextPacket(&videoEncoder, videoPacket)) == AVERROR(EAGAIN)) {
      if ((ret = rsDeviceNextFrame(&videoDevice, videoFrame)) < 0) {
         av_log(NULL, AV_LOG_WARNING, "Failed to get frame from device: %s\n",
                av_err2str(ret));
         if (!silence) {
            rsLogSilence(1);
            silence = 1;
         }
         return 0;
      }

      mainUnsilence();
      if ((ret = rsEncoderSendFrame(&videoEncoder, videoFrame)) < 0) {
         return ret;
      }
   }
   if ((ret = rsRecordAddPacket(&record, videoPacket)) < 0) {
      av_log(NULL, AV_LOG_ERROR, "Recording failed: %s\n", av_err2str(ret));
      rsRecordDestroy(&record);
   }
   if ((ret = rsBufferAddPacket(&videoBuffer, videoPacket)) < 0) {
      return ret;
   }
   return 0;
}

#define RECORD_OUTLINE_COLOR 0x1e90ff
#define RECORD_OUTLINE_WIDTH 5
#define RECORD_OUTLINE_DURATION (AV_TIME_BASE / 10)
// Extra margin so the frame containing the outline is never part of the recording
#define RECORD_OUTLINE_MARGIN (AV_TIME_BASE / 20)

static void mainRecordBegin(void) {
   int ret;
   rsOverlayHide(&overlay);
   int64_t startAfter = av_gettime_relative() + RECORD_OUTLINE_MARGIN;
   if ((ret = rsRecordStart(&record, videoEncoder.params,
                            audioThread.running ? &audioThread : NULL, startAfter)) < 0) {
      av_log(NULL, AV_LOG_ERROR, "Failed to start recording: %s\n", av_err2str(ret));
   }
}

static void mainRecordToggle(void) {
   int ret;
   if (recordPendingUntil != 0) {
      // Pressed again during the outline flash: cancel
      recordPendingUntil = 0;
      rsOverlayHide(&overlay);
   } else if (record.state != RS_RECORD_IDLE) {
      if ((ret = rsRecordStop(&record)) < 0) {
         av_log(NULL, AV_LOG_WARNING, "Failed to save recording: %s\n", av_err2str(ret));
      }
   } else if (rsOverlayShow(&overlay, RECORD_OUTLINE_COLOR, RECORD_OUTLINE_WIDTH) >= 0) {
      recordPendingUntil = av_gettime_relative() + RECORD_OUTLINE_DURATION;
   } else {
      mainRecordBegin();
   }
}

static void mainRecordUpdate(void) {
   if (recordPendingUntil != 0 && av_gettime_relative() >= recordPendingUntil) {
      recordPendingUntil = 0;
      mainRecordBegin();
   }
}

static int mainOutput(void) {
   int ret;
   RSOutput output = {0};
   rsAudioThreadLock(&audioThread);
   if ((ret = rsOutputCreate(&output, rsConfig.outputFile)) < 0) {
      goto error;
   }

   const AVCodecParameters *audioParams;
   if ((ret = rsAudioBufferGetParams(&audioThread.buffer, &audioParams)) < 0) {
      goto error;
   }

   rsOutputAddStream(&output, videoEncoder.params);
   rsOutputAddStream(&output, audioParams);
   if ((ret = rsOutputOpen(&output, 1)) < 0) {
      goto error;
   }

   int64_t startTime;
   if ((startTime = rsBufferGetStartTime(&videoBuffer)) < 0) {
      ret = (int)startTime;
      goto error;
   }
   if ((ret = rsAudioBufferWrite(&audioThread.buffer, &output, 1, startTime)) < 0) {
      goto error;
   }
   if ((ret = rsBufferWrite(&videoBuffer, &output, 0)) < 0) {
      goto error;
   }
   if ((ret = rsOutputClose(&output, rsConfig.outputCommand)) < 0) {
      goto error;
   }

   ret = 0;
error:
   rsOutputDestroy(&output);
   rsAudioThreadUnlock(&audioThread);
   return ret;
}

static int mainOutputVideo(void) {
   int ret;
   RSOutput output = {0};
   if ((ret = rsOutputCreate(&output, rsConfig.outputFile)) < 0) {
      goto error;
   }

   rsOutputAddStream(&output, videoEncoder.params);
   if ((ret = rsOutputOpen(&output, 1)) < 0) {
      goto error;
   }
   if ((ret = rsBufferWrite(&videoBuffer, &output, 0)) < 0) {
      goto error;
   }
   if ((ret = rsOutputClose(&output, rsConfig.outputCommand)) < 0) {
      goto error;
   }

   ret = 0;
error:
   rsOutputDestroy(&output);
   return ret;
}

int main(int argc, char *argv[]) {
   int ret;
   if ((ret = rsLogInit()) < 0) {
      goto error;
   }
   if (argc >= 2) {
      ret = mainCommand(argv[1]);
      goto error;
   }
   if ((ret = rsConfigInit()) < 0) {
      goto error;
   }

   av_log(NULL, AV_LOG_INFO, "%s\n",
          RS_NAME "  Copyright (C) 2020-2021  ReplaySorcery developers\n"
                  "This program comes with ABSOLUTELY NO WARRANTY.\n"
                  "This is free software, and you are welcome to redistribute it\n"
                  "under certain conditions; see COPYING for details.");
   av_log(NULL, AV_LOG_INFO, "FFmpeg version: %s\n", av_version_info());

   if ((ret = rsVideoDeviceCreate(&videoDevice)) < 0) {
      goto error;
   }
   if ((ret = rsVideoEncoderCreate(&videoEncoder, videoDevice.params,
                                   videoDevice.hwFrames)) < 0) {
      goto error;
   }
   if ((ret = rsBufferCreate(&videoBuffer)) < 0) {
      goto error;
   }

   videoPacket = av_packet_alloc();
   videoFrame = av_frame_alloc();
   if (videoPacket == NULL || videoFrame == NULL) {
      ret = AVERROR(ENOMEM);
      goto error;
   }
   if ((ret = rsAudioThreadCreate(&audioThread)) < 0) {
      av_log(NULL, AV_LOG_WARNING, "Failed to create audio thread: %s\n",
             av_err2str(ret));
   }
   if ((ret = rsDefaultControlCreate(&controller)) < 0) {
      goto error;
   }

   signal(SIGINT, mainSignal);
   signal(SIGTERM, mainSignal);
   while (running) {
      if ((ret = mainStep()) < 0) {
         goto error;
      }
      mainRecordUpdate();
      if ((ret = rsControlWantsSave(&controller)) < 0) {
         goto error;
      }
      if (ret == RS_CONTROL_RECORD) {
         mainRecordToggle();
      } else if (ret == RS_CONTROL_SAVE) {
         if (audioThread.running) {
            ret = mainOutput();
         } else {
            ret = mainOutputVideo();
         }
         if (ret < 0) {
            av_log(NULL, AV_LOG_WARNING, "Failed to output video: %s\n", av_err2str(ret));
         }
      }
   }

   ret = 0;
error:
   if (record.state == RS_RECORD_ACTIVE) {
      int stopRet = rsRecordStop(&record);
      if (stopRet < 0) {
         av_log(NULL, AV_LOG_WARNING, "Failed to save recording: %s\n",
                av_err2str(stopRet));
      }
   }
   rsRecordDestroy(&record);
   rsOverlayHide(&overlay);
   mainUnsilence();
   rsControlDestroy(&controller);
   rsAudioThreadDestroy(&audioThread);
   av_frame_free(&videoFrame);
   av_packet_free(&videoPacket);
   rsBufferDestroy(&videoBuffer);
   rsEncoderDestroy(&videoEncoder);
   rsDeviceDestroy(&videoDevice);
   rsConfigExit();
   rsLogExit();
   if (ret < 0) {
      av_log(NULL, AV_LOG_FATAL, "%s\n", av_err2str(ret));
      return EXIT_FAILURE;
   }
   return EXIT_SUCCESS;
}
