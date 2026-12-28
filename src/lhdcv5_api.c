/*
 * Public encoder API: parameter handling, frame queueing.
 * Copyright (C) 2025, The Android Open Source Project
 * SPDX-License-Identifier: Apache-2.0
 */
#include "lhdcv5_int.h"

#ifndef LHDCV5_NO_MALLOC
#include <stdlib.h>
#endif

/* ---------------- constants ---------------- */

#define LV5E_VERSION_1 1u

static const uint32_t g_bitrate_table_44k[15] = {64,   160,  192,  240,  320,
                                                 400,  480,  900,  1000, 1100,
                                                 1200, 1300, 1400, 99999, 1536000};
static const uint32_t g_bitrate_table_48k[15] = {64,   160,  192,  256,  320,
                                                 400,  500,  900,  1000, 1100,
                                                 1200, 1300, 1400, 99999, 1536000};
static const uint32_t g_bitrate_table_96k[15] = {64,   160,  192,  256,  320,
                                                 400,  500,  900,  1000, 1100,
                                                 1200, 1300, 1400, 99999, 1536000};
static const uint32_t g_bitrate_table_192k[15] = {64,   160,  192,  256,  320,
                                                  400,  500,  900,  1000, 1100,
                                                  1200, 1300, 1400, 99999, 1536000};

#define BITRATE_TABLE_LEN 15

/* Internal failures are collapsed into one code; the public API reports
 * them all as LHDC_FRET_ERROR. */
#define LV5E_INT_OK 0
#define LV5E_INT_ERR (-1)

/* ---------------- encoder parameters ---------------- */

typedef struct {
  uint32_t version;
  uint32_t sample_rate;
  uint32_t bits_per_sample;
  uint32_t last_bitrate;
  uint32_t quality_status;
  uint32_t actual_bitrate;
  uint32_t max_bitrate_inx;
  uint32_t min_bitrate_inx;
  uint32_t samples_per_frame;
  uint32_t frame_duration;
  uint32_t max_frame_per_packet;
  uint32_t frame_per_packet;
  uint32_t host_mtu_size;
  uint32_t target_mtu_size;
  uint32_t encode_interval;
  uint32_t encoded_frame_size;
  uint32_t max_frame_per_interval;
  bool update_frame_info;
  const uint32_t *bitrate_table; /* 15 entries */
  /* encoded frames waiting for their packet */
  uint32_t queued_frames;
  uint32_t queued_bytes;
  uint8_t queue[LV5E_QUEUE_BYTES];
  lv5e_core_t core;
} lv5e_parameters_t;

struct lhdcv5_enc {
  uint32_t enc_type;
  int32_t err;
  lv5e_parameters_t enc;
};

static int params_new(lv5e_parameters_t *p, uint32_t version) {
  if (version != LV5E_VERSION_1) {
    return LV5E_INT_ERR;
  }
  memset(p, 0, sizeof(*p));
  p->version = version;
  p->sample_rate = LHDC_SR_48000HZ;
  p->bits_per_sample = LHDCBT_SMPL_FMT_S24;
  p->quality_status = LHDC_QUALITY_LOW;
  p->last_bitrate = g_bitrate_table_44k[LHDC_QUALITY_LOW];
  p->actual_bitrate = p->last_bitrate * 1000;
  p->max_bitrate_inx = LHDC_QUALITY_MAX_BITRATE;
  p->min_bitrate_inx = LHDC_QUALITY_LOW0;
  p->frame_duration = LHDC_FRAME_5MS;
  p->host_mtu_size = LHDC_MTU_2MBPS;
  p->encode_interval = LHDC_ENC_INTERVAL_20MS;
  p->bitrate_table = g_bitrate_table_44k;
  p->update_frame_info = false;
  return LV5E_INT_OK;
}

static int32_t cal_frame_size_and_frames_in_packet(lv5e_parameters_t *handle) {
  uint32_t bytes_per_sample, bytes_per_frame, target_bytes_per_second, bytes_per_second;
  float compress_rate, max_output_bytes_per_frame;
  uint32_t bytes_per_tick, frames_per_tick, max_output_bytes_per_tick, packet_per_tick;
  uint32_t max_mtu_limit;

  if (handle->bits_per_sample != LHDCBT_SMPL_FMT_S16 &&
      handle->bits_per_sample != LHDCBT_SMPL_FMT_S24) {
    return LHDC_FRET_CODEC_NOT_READY;
  }
  if (handle->frame_duration == LHDC_FRAME_5MS) {
    switch (handle->sample_rate) {
      case 44100:
        if (handle->samples_per_frame != 240) return LHDC_FRET_CODEC_NOT_READY;
        break;
      case 48000:
        if (handle->samples_per_frame != 240) return LHDC_FRET_CODEC_NOT_READY;
        break;
      case 96000:
        if (handle->samples_per_frame != 480) return LHDC_FRET_CODEC_NOT_READY;
        break;
      case 192000:
        if (handle->samples_per_frame != 960) return LHDC_FRET_CODEC_NOT_READY;
        break;
      default:
        return LHDC_FRET_CODEC_NOT_READY;
    }
  } else {
    return LHDC_FRET_CODEC_NOT_READY;
  }
  if (handle->encode_interval != LHDC_ENC_INTERVAL_10MS &&
      handle->encode_interval != LHDC_ENC_INTERVAL_20MS) {
    return LHDC_FRET_CODEC_NOT_READY;
  }
  if (handle->host_mtu_size < LHDC_MTU_MIN || handle->host_mtu_size > LHDC_MTU_MAX) {
    return LHDC_FRET_CODEC_NOT_READY;
  }
  bytes_per_sample = handle->bits_per_sample / 8 * 2;
  bytes_per_frame = handle->samples_per_frame * bytes_per_sample;
  target_bytes_per_second = handle->actual_bitrate / 8;
  bytes_per_second = handle->sample_rate * bytes_per_sample;
  compress_rate = (float)target_bytes_per_second / (float)bytes_per_second;
  max_output_bytes_per_frame = (float)bytes_per_frame * compress_rate;
  bytes_per_tick =
      handle->sample_rate * bytes_per_sample * handle->encode_interval / 1000;
  frames_per_tick = (uint32_t)((float)bytes_per_tick / (float)bytes_per_frame + 0.5f);
  max_output_bytes_per_tick =
      (uint32_t)(max_output_bytes_per_frame * (float)frames_per_tick);
  packet_per_tick = max_output_bytes_per_tick / handle->host_mtu_size;
  packet_per_tick = (packet_per_tick == 0) ? 1 : packet_per_tick;
  handle->frame_per_packet = frames_per_tick / packet_per_tick;
  handle->max_frame_per_packet = handle->frame_per_packet;
  max_mtu_limit = handle->host_mtu_size;
  for (;;) {
    if (max_output_bytes_per_frame * (float)handle->frame_per_packet >
        (float)max_mtu_limit) {
      handle->frame_per_packet -= 1;
    } else {
      if (max_output_bytes_per_frame * (float)handle->frame_per_packet <
          (float)handle->host_mtu_size) {
        handle->target_mtu_size = (uint32_t)max_output_bytes_per_frame;
      } else {
        handle->target_mtu_size = handle->host_mtu_size / handle->frame_per_packet;
      }
      break;
    }
  }
  return LHDC_FRET_SUCCESS;
}

static uint32_t expected_samples_per_frame(uint32_t sample_rate) {
  switch (sample_rate) {
    case 44100:
    case 48000:
      return 240;
    case 96000:
      return 480;
    case 192000:
      return 960;
    default:
      return 0;
  }
}

/* Validates frame_duration + sample_rate/samples_per_frame consistency */
static int check_frame_config(const lv5e_parameters_t *p) {
  uint32_t expect;
  if (p->frame_duration != LHDC_FRAME_5MS) {
    return LV5E_INT_ERR;
  }
  expect = expected_samples_per_frame(p->sample_rate);
  if (expect == 0 || p->samples_per_frame != expect) {
    return LV5E_INT_ERR;
  }
  return LV5E_INT_OK;
}

static int params_init(lv5e_parameters_t *p, uint32_t sampling_freq,
                       uint32_t bits_per_sample, uint32_t bitrate_inx,
                       uint32_t frame_duration, uint32_t mtu, uint32_t interval) {
  uint32_t tmp_bitrate_inx = 0;

  if (p->version != LV5E_VERSION_1) {
    return LV5E_INT_ERR;
  }
  if (sampling_freq != 44100 && sampling_freq != 48000 && sampling_freq != 96000 &&
      sampling_freq != 192000) {
    return LV5E_INT_ERR;
  }
  if (bits_per_sample != 16 && bits_per_sample != 24) {
    return LV5E_INT_ERR;
  }
  if (bitrate_inx > LHDC_QUALITY_AUTO) {
    return LV5E_INT_ERR;
  }
  if (frame_duration != 25 && frame_duration != LHDC_FRAME_5MS) {
    return LV5E_INT_ERR;
  }
  if (mtu < LHDC_MTU_MIN || mtu > LHDC_MTU_MAX) {
    return LV5E_INT_ERR;
  }
  if (interval != LHDC_ENC_INTERVAL_10MS && interval != LHDC_ENC_INTERVAL_20MS) {
    return LV5E_INT_ERR;
  }
  if (p->min_bitrate_inx > LHDC_QUALITY_LOW) {
    return LV5E_INT_ERR;
  }
  if (p->max_bitrate_inx < LHDC_QUALITY_LOW ||
      p->max_bitrate_inx > LHDC_QUALITY_MAX_BITRATE) {
    return LV5E_INT_ERR;
  }
  if (p->min_bitrate_inx > p->max_bitrate_inx) {
    return LV5E_INT_ERR;
  }
  switch (sampling_freq) {
    case 44100:
      p->bitrate_table = g_bitrate_table_44k;
      break;
    case 96000:
      p->bitrate_table = g_bitrate_table_96k;
      break;
    case 192000:
      p->bitrate_table = g_bitrate_table_192k;
      break;
    default:
      p->bitrate_table = g_bitrate_table_48k;
      break;
  }
  p->quality_status = bitrate_inx;
  if (bitrate_inx < LHDC_QUALITY_AUTO) {
    tmp_bitrate_inx = bitrate_inx;
    if ((int32_t)tmp_bitrate_inx < (int32_t)p->min_bitrate_inx) {
      tmp_bitrate_inx = p->min_bitrate_inx;
    }
    if ((int32_t)tmp_bitrate_inx > (int32_t)p->max_bitrate_inx) {
      tmp_bitrate_inx = p->max_bitrate_inx;
    }
    p->last_bitrate = p->bitrate_table[tmp_bitrate_inx];
    p->quality_status = tmp_bitrate_inx;
  } else if (bitrate_inx == LHDC_QUALITY_AUTO) {
    tmp_bitrate_inx = LHDC_QUALITY_LOW;
    if ((int32_t)tmp_bitrate_inx < (int32_t)p->min_bitrate_inx) {
      tmp_bitrate_inx = p->min_bitrate_inx;
    }
    if ((int32_t)tmp_bitrate_inx > (int32_t)p->max_bitrate_inx) {
      tmp_bitrate_inx = p->max_bitrate_inx;
    }
    p->last_bitrate = p->bitrate_table[tmp_bitrate_inx];
  }
  p->sample_rate = sampling_freq;
  p->bits_per_sample = bits_per_sample;
  p->frame_duration = frame_duration;
  p->host_mtu_size = mtu;
  p->encode_interval = interval;
  p->max_frame_per_interval = interval * 10 / frame_duration;
  p->queued_bytes = 0;
  if (lv5e_core_init(&p->core, sampling_freq, bits_per_sample, p->last_bitrate * 1000) != 0) {
    return LV5E_INT_ERR;
  }
  p->samples_per_frame = (uint32_t)p->core.n;
  if (check_frame_config(p) != LV5E_INT_OK) {
    return LV5E_INT_ERR;
  }
  p->encoded_frame_size = (uint32_t)lv5e_core_frame_bytes(&p->core);
  p->actual_bitrate = p->encoded_frame_size * 8 * 10000 / p->frame_duration;
  if (p->sample_rate == 44100) {
    p->actual_bitrate = (uint32_t)((float)p->actual_bitrate * (float)0.91875);
  }
  p->update_frame_info = false;
  cal_frame_size_and_frames_in_packet(p);
  return LV5E_INT_OK;
}

static int encoder_get_bitrate(uint32_t bitrate_inx, const uint32_t *bitrate_table,
                               uint32_t *out) {
  if (bitrate_inx >= BITRATE_TABLE_LEN) {
    return LV5E_INT_ERR;
  }
  *out = bitrate_table[bitrate_inx];
  return LV5E_INT_OK;
}

static int encoder_get_bitrate_inx(uint32_t bitrate, const uint32_t *bitrate_table,
                                   uint32_t *out) {
  uint32_t index = 0;
  if (bitrate > bitrate_table[BITRATE_TABLE_LEN - 1]) {
    return LV5E_INT_ERR;
  }
  while (index < BITRATE_TABLE_LEN) {
    if (bitrate_table[index] >= bitrate) {
      break;
    }
    index += 1;
  }
  *out = index;
  return LV5E_INT_OK;
}

static int encoder_set_target_bitrate_inx(lv5e_parameters_t *lhdc, uint32_t bitrate_inx) {
  uint32_t last_bitrate_inx;
  if (bitrate_inx > LHDC_QUALITY_MAX_BITRATE) {
    return LV5E_INT_ERR;
  }
  if (encoder_get_bitrate_inx(lhdc->last_bitrate, lhdc->bitrate_table,
                              &last_bitrate_inx) != LV5E_INT_OK) {
    return LV5E_INT_ERR;
  }
  if (bitrate_inx != last_bitrate_inx) {
    if (encoder_get_bitrate(bitrate_inx, lhdc->bitrate_table, &lhdc->last_bitrate) !=
        LV5E_INT_OK) {
      return LV5E_INT_ERR;
    }
    lhdc->update_frame_info = true;
  }
  return LV5E_INT_OK;
}

static int encoder_set_max_bitrate_inx(lv5e_parameters_t *lhdc, uint32_t max_bitrate_inx) {
  if (max_bitrate_inx < LHDC_QUALITY_LOW || max_bitrate_inx > LHDC_QUALITY_MAX_BITRATE) {
    return LV5E_INT_ERR;
  }
  if (max_bitrate_inx != lhdc->max_bitrate_inx) {
    uint32_t upd_max_bitrate;
    lhdc->max_bitrate_inx = max_bitrate_inx;
    if (lhdc->quality_status < LHDC_QUALITY_AUTO &&
        lhdc->quality_status > lhdc->max_bitrate_inx) {
      /* savitech: for downgrade target bitrate limited by max bitrate */
      lhdc->quality_status = lhdc->max_bitrate_inx;
    }
    if (encoder_get_bitrate(lhdc->max_bitrate_inx, lhdc->bitrate_table,
                            &upd_max_bitrate) != LV5E_INT_OK) {
      return LV5E_INT_ERR;
    }
    if (lhdc->last_bitrate > upd_max_bitrate) {
      if (encoder_set_target_bitrate_inx(lhdc, lhdc->max_bitrate_inx) != LV5E_INT_OK) {
        return LV5E_INT_ERR;
      }
    }
  }
  return LV5E_INT_OK;
}

static int encoder_set_min_bitrate_inx(lv5e_parameters_t *lhdc, uint32_t min_bitrate_inx) {
  if (min_bitrate_inx > LHDC_QUALITY_LOW) {
    return LV5E_INT_ERR;
  }
  if (min_bitrate_inx != lhdc->min_bitrate_inx) {
    uint32_t upd_min_bitrate;
    lhdc->min_bitrate_inx = min_bitrate_inx;
    if (lhdc->quality_status < LHDC_QUALITY_AUTO &&
        lhdc->quality_status < lhdc->min_bitrate_inx) {
      lhdc->quality_status = lhdc->min_bitrate_inx;
    }
    if (encoder_get_bitrate(lhdc->min_bitrate_inx, lhdc->bitrate_table,
                            &upd_min_bitrate) != LV5E_INT_OK) {
      return LV5E_INT_ERR;
    }
    if (lhdc->last_bitrate < upd_min_bitrate) {
      if (encoder_set_target_bitrate_inx(lhdc, lhdc->min_bitrate_inx) != LV5E_INT_OK) {
        return LV5E_INT_ERR;
      }
    }
  }
  return LV5E_INT_OK;
}

static int encoder_get_frame_len(const lv5e_parameters_t *lhdc, uint32_t *out) {
  if (check_frame_config(lhdc) != LV5E_INT_OK) {
    return LV5E_INT_ERR;
  }
  *out = lhdc->samples_per_frame;
  return LV5E_INT_OK;
}

/*
 * Encode one PCM frame.
 * Returns LV5E_INT_OK, LV5E_INT_ERR, or LHDC_FRET_BUF_NOT_ENOUGH when the
 * caller's output buffer is too small for a completed packet.
 */
static int encoder_encode(lv5e_parameters_t *lhdc, const uint8_t *in_0, size_t in_len,
                          uint8_t *out, size_t out_len, uint32_t *written_bytes,
                          uint32_t *out_frames) {
  uint32_t frame_size;

  *out_frames = 0;
  *written_bytes = 0;
  if (lhdc->version != LV5E_VERSION_1 || check_frame_config(lhdc) != LV5E_INT_OK) {
    return LV5E_INT_ERR;
  }
  /* A new bitrate starts with a new packet. */
  if (lhdc->update_frame_info && lhdc->queued_bytes == 0) {
    lhdc->update_frame_info = false;
    if (lv5e_core_set_bitrate(&lhdc->core, lhdc->last_bitrate * 1000) != 0) {
      return LV5E_INT_ERR;
    }
    lhdc->encoded_frame_size = (uint32_t)lv5e_core_frame_bytes(&lhdc->core);
    lhdc->actual_bitrate = lhdc->encoded_frame_size * 8 * 10000 / lhdc->frame_duration;
    if (lhdc->sample_rate == 44100) {
      lhdc->actual_bitrate = (uint32_t)((float)lhdc->actual_bitrate * (float)0.91875);
    }
    cal_frame_size_and_frames_in_packet(lhdc);
  }
  if (lhdc->max_frame_per_packet == 0 ||
      lhdc->max_frame_per_packet > lhdc->max_frame_per_interval) {
    return LV5E_INT_ERR;
  }
  frame_size = lhdc->encoded_frame_size;
  if (frame_size == 0 || frame_size >= LHDC_MTU_3MBPS ||
      in_len < lhdc->samples_per_frame * 2 * lhdc->bits_per_sample / 8) {
    return LV5E_INT_ERR;
  }
  /* The queue only fills up when the caller ignores LHDC_FRET_BUF_NOT_ENOUGH: then the newest frame replaces the one before. */
  if (lhdc->queued_bytes + frame_size > sizeof(lhdc->queue)) {
    lhdc->queued_bytes = lhdc->queued_bytes > frame_size ? lhdc->queued_bytes - frame_size : 0;
  }
  lv5e_core_encode(&lhdc->core, in_0, lhdc->queue + lhdc->queued_bytes);
  lhdc->queued_bytes += frame_size;
  lhdc->queued_frames += 1;
  if (lhdc->queued_frames >= lhdc->frame_per_packet) {
    if (out_len < lhdc->queued_bytes) {
      return LHDC_FRET_BUF_NOT_ENOUGH;
    }
    memcpy(out, lhdc->queue, lhdc->queued_bytes);
    *written_bytes = lhdc->queued_bytes;
    *out_frames = lhdc->queued_frames;
    lhdc->queued_bytes = 0;
    lhdc->queued_frames = 0;
  }
  return LV5E_INT_OK;
}

/* ---------------- public API ---------------- */

#define LHDC_ENC_TYPE_LHDC 1u

size_t lhdcv5_enc_context_size(void) { return sizeof(struct lhdcv5_enc); }

lhdcv5_enc_t *lhdcv5_enc_setup_mem(void *mem, uint32_t version) {
  lhdcv5_enc_t *h = (lhdcv5_enc_t *)mem;
  if (mem == NULL) {
    return NULL;
  }
  if (params_new(&h->enc, version) != LV5E_INT_OK) {
    return NULL;
  }
  h->enc_type = LHDC_ENC_TYPE_LHDC;
  h->err = 0;
  return h;
}

#ifndef LHDCV5_NO_MALLOC
lhdcv5_enc_t *lhdcv5_enc_new(uint32_t version) {
  void *mem = malloc(sizeof(struct lhdcv5_enc));
  lhdcv5_enc_t *h;
  if (mem == NULL) {
    return NULL;
  }
  h = lhdcv5_enc_setup_mem(mem, version);
  if (h == NULL) {
    free(mem);
  }
  return h;
}

void lhdcv5_enc_free(lhdcv5_enc_t *h) { free(h); }
#endif

int32_t lhdcv5_enc_init_encoder(lhdcv5_enc_t *h, uint32_t sampling_freq,
                                uint32_t bits_per_sample, uint32_t bitrate_inx,
                                uint32_t mtu, uint32_t interval) {
  uint32_t frame_duration = LHDC_FRAME_5MS;
  uint32_t frame_len;
  if (h == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  if (sampling_freq != LHDC_SR_44100HZ && sampling_freq != LHDC_SR_48000HZ &&
      sampling_freq != LHDC_SR_96000HZ && sampling_freq != LHDC_SR_192000HZ) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (bits_per_sample != LHDCBT_SMPL_FMT_S16 && bits_per_sample != LHDCBT_SMPL_FMT_S24) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (bitrate_inx > LHDC_QUALITY_AUTO) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (frame_duration != LHDC_FRAME_5MS) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (mtu < LHDC_MTU_MIN || mtu > LHDC_MTU_MAX) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (interval != LHDC_ENC_INTERVAL_10MS && interval != LHDC_ENC_INTERVAL_20MS) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (h->enc_type != LHDC_ENC_TYPE_LHDC) {
    return LHDC_FRET_INVALID_CODEC;
  }
  if (params_init(&h->enc, sampling_freq, bits_per_sample, bitrate_inx, frame_duration,
                  mtu, interval) != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  h->enc.frame_duration = frame_duration;
  if (encoder_get_frame_len(&h->enc, &frame_len) != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_get_block_size(const lhdcv5_enc_t *h, uint32_t *samples_per_frame) {
  if (h == NULL || samples_per_frame == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  if (h->enc_type != LHDC_ENC_TYPE_LHDC) {
    return LHDC_FRET_INVALID_CODEC;
  }
  if (encoder_get_frame_len(&h->enc, samples_per_frame) != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_encode(lhdcv5_enc_t *h, const uint8_t *in_pcm, size_t in_pcm_len,
                          uint8_t *out_buf, size_t out_buf_len, uint32_t *written_bytes,
                          uint32_t *written_frames) {
  int ret;
  if (h == NULL || in_pcm == NULL || out_buf == NULL || written_bytes == NULL ||
      written_frames == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  if (h->enc_type != LHDC_ENC_TYPE_LHDC) {
    return LHDC_FRET_INVALID_CODEC;
  }
  ret = encoder_encode(&h->enc, in_pcm, in_pcm_len, out_buf, out_buf_len, written_bytes,
                       written_frames);
  if (ret == LHDC_FRET_BUF_NOT_ENOUGH) {
    return LHDC_FRET_BUF_NOT_ENOUGH;
  }
  if (ret != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_set_bitrate_index(lhdcv5_enc_t *h, uint32_t bitrate_inx,
                                     bool update_quality_status) {
  uint32_t upd_bitrate_inx;
  if (h == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  if (bitrate_inx > LHDC_QUALITY_AUTO) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (h->enc_type != LHDC_ENC_TYPE_LHDC) {
    return LHDC_FRET_INVALID_CODEC;
  }
  if (bitrate_inx == LHDC_QUALITY_AUTO) {
    upd_bitrate_inx = LHDC_QUALITY_LOW;
  } else {
    upd_bitrate_inx = bitrate_inx;
  }
  if (upd_bitrate_inx < h->enc.min_bitrate_inx) {
    upd_bitrate_inx = h->enc.min_bitrate_inx;
  }
  if (upd_bitrate_inx > h->enc.max_bitrate_inx) {
    upd_bitrate_inx = h->enc.max_bitrate_inx;
  }
  if (update_quality_status) {
    if (bitrate_inx == LHDC_QUALITY_AUTO) {
      h->enc.quality_status = LHDC_QUALITY_AUTO;
    } else {
      h->enc.quality_status = upd_bitrate_inx;
    }
  }
  if (encoder_set_target_bitrate_inx(&h->enc, upd_bitrate_inx) != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_set_max_bitrate_index(lhdcv5_enc_t *h, uint32_t max_bitrate_inx) {
  if (h == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  if (max_bitrate_inx < LHDC_QUALITY_LOW || max_bitrate_inx > LHDC_QUALITY_MAX_BITRATE) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (h->enc_type != LHDC_ENC_TYPE_LHDC) {
    return LHDC_FRET_INVALID_CODEC;
  }
  if (encoder_set_max_bitrate_inx(&h->enc, max_bitrate_inx) != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_set_min_bitrate_index(lhdcv5_enc_t *h, uint32_t min_bitrate_inx) {
  if (h == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  if (min_bitrate_inx > LHDC_QUALITY_LOW) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (h->enc_type != LHDC_ENC_TYPE_LHDC) {
    return LHDC_FRET_INVALID_CODEC;
  }
  if (encoder_set_min_bitrate_inx(&h->enc, min_bitrate_inx) != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_get_bitrate_index(const lhdcv5_enc_t *h, uint32_t bitrate_kbps,
                                     uint32_t *bitrate_inx) {
  uint32_t inx;
  if (h == NULL || bitrate_inx == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  if (bitrate_kbps > h->enc.bitrate_table[BITRATE_TABLE_LEN - 1]) {
    return LHDC_FRET_INVALID_INPUT_PARAM;
  }
  if (encoder_get_bitrate_inx(bitrate_kbps, h->enc.bitrate_table, &inx) != LV5E_INT_OK) {
    return LHDC_FRET_ERROR;
  }
  *bitrate_inx = inx;
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_get_last_bitrate(const lhdcv5_enc_t *h, uint32_t *bitrate_kbps) {
  if (h == NULL || bitrate_kbps == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  *bitrate_kbps = h->enc.last_bitrate;
  return LHDC_FRET_SUCCESS;
}

int32_t lhdcv5_enc_get_quality_mode(const lhdcv5_enc_t *h, uint32_t *quality_status) {
  if (h == NULL || quality_status == NULL) {
    return LHDC_FRET_INVALID_HANDLE_CB;
  }
  *quality_status = h->enc.quality_status;
  return LHDC_FRET_SUCCESS;
}
