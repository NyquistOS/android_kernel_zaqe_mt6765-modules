/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (c) 2019 MediaTek Inc.
 * Author: Michael Hsiao <michael.hsiao@mediatek.com>
 */

/******************************************************************************
 *
 *
 * Filename:
 * ---------
 *   mtk-soc-pcm-common
 *
 * Project:
 * --------
 *   mtk-soc-pcm-common function
 *
 * Description:
 * ------------
 *   Common function
 *
 * Author:
 * -------
 *   Chipeng Chang (MTK02308)
 *
 *---------------------------------------------------------------------------
---
 *

*******************************************************************************/

#ifndef AUDIO_MT_SOC_COMMON_H
#define AUDIO_MT_SOC_COMMON_H

#include <asm/div64.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/irq.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/semaphore.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <mt-plat/aee.h>
#include "mtk-soc-pcm-platform.h"
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/platform_device.h>
#include <linux/slab.h>
#include <sound/core.h>
#include <sound/jack.h>
#include <sound/soc.h>
#include <sound/soc-dapm.h>

/*
 * define for PCM settings
 */
#define MAX_PCM_DEVICES 4
#define MAX_PCM_SUBSTREAMS 128
#define MAX_MIDI_DEVICES

#define SND_SOC_ADV_MT_FMTS                                                    \
	(SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S16_BE |                   \
	 SNDRV_PCM_FMTBIT_U16_LE | SNDRV_PCM_FMTBIT_U16_BE |                   \
	 SNDRV_PCM_FMTBIT_S24_LE | SNDRV_PCM_FMTBIT_S24_BE |                   \
	 SNDRV_PCM_FMTBIT_U24_LE | SNDRV_PCM_FMTBIT_U24_BE |                   \
	 SNDRV_PCM_FMTBIT_S32_LE | SNDRV_PCM_FMTBIT_S32_BE |                   \
	 SNDRV_PCM_FMTBIT_U32_LE | SNDRV_PCM_FMTBIT_U32_BE)

/*
 * Formats the I2S1 (external DAC) playback front ends really handle:
 * S16_LE, and S32_LE with the 24 significant bits MSB-aligned as ALSA
 * defines it. The memif cannot fetch big-endian, unsigned or packed data.
 */
#define SND_SOC_I2S1_DL_FMTS                                                   \
	(SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S32_LE)

#define SND_SOC_STD_MT_FMTS                                                    \
	(SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S16_BE |                   \
	 SNDRV_PCM_FMTBIT_U16_LE | SNDRV_PCM_FMTBIT_U16_BE)

#define SOC_NORMAL_USE_RATE                                                    \
	(SNDRV_PCM_RATE_CONTINUOUS | SNDRV_PCM_RATE_8000_48000)
#define SOC_NORMAL_USE_RATE_MIN 8000
#define SOC_NORMAL_USE_RATE_MAX 48000
#define SOC_NORMAL_USE_CHANNELS_MIN 1
#define SOC_NORMAL_USE_CHANNELS_MAX 2
#define SOC_NORMAL_USE_PERIODS_MIN 1
#define SOC_NORMAL_USE_PERIODS_MAX 16
#define SOC_NORMAL_USE_BUFFERSIZE_MAX                                          \
	(48 * 1024) /* TODO: KC: need to reserve 4k for md32 */

#define SOC_HIFI_BUFFER_SIZE (Dl1_MAX_BUFFER_SIZE * 4)

#ifdef Dl1_DATA2_MAX_BUFFER_SIZE
#define SOC_HIFI_DEEP_BUFFER_SIZE (Dl1_DATA2_MAX_BUFFER_SIZE * 4)
#else
#define SOC_HIFI_DEEP_BUFFER_SIZE (Dl1_MAX_BUFFER_SIZE * 4)
#endif

#define SOC_HIGH_USE_RATE                                                      \
	(SNDRV_PCM_RATE_CONTINUOUS | SNDRV_PCM_RATE_8000_192000)
#define SOC_HIGH_USE_RATE_MIN 8000
#define SOC_HIGH_USE_RATE_MAX 260000
#define SOC_HIGH_USE_CHANNELS_MIN 1
#define SOC_HIGH_USE_CHANNELS_MAX 8

/*#ifdef AUDIO_ALLOCATE_SMP_RATE_DECLARE*/

/* Conventional and unconventional sample rate supported */
static const unsigned int soc_fm_supported_sample_rates[3] = {32000, 44100,
							      48000};

static const unsigned int soc_btdai_supported_sample_rates[2] = {8000, 16000};

static const unsigned int soc_voice_supported_sample_rates[4] = {8000, 16000,
								 32000, 48000};

/* Conventional and unconventional sample rate supported */
static const unsigned int soc_normal_supported_sample_rates[9] = {
	8000, 11025, 12000, 16000, 22050, 24000, 32000, 44100, 48000};

/* Conventional and unconventional sample rate supported */
static const unsigned int soc_high_supported_sample_rates[14] = {
	8000,  11025, 12000, 16000, 22050,  24000,  32000,
	44100, 48000, 88200, 96000, 176400, 192000, 260000};

/*
 * Rates of the external I2S1 output (AFE_I2S_CON3): the rate codes that the
 * audio PLL clocks exactly. The MT6765 has a single audio PLL, which is
 * retuned between 180.6336 MHz for the 11.025 kHz family and 196.608 MHz
 * for the 8 kHz family, and divided by 128 * fs for MCLK. The 260 kHz code
 * is a 26 MHz rate the PLL does not divide into, and the rate fields have
 * no 352.8 kHz code. They have one for 384 kHz (I2S1/I2S3 and the DL
 * memifs), which the PLL can clock (64 * fs = 196.608 MHz / 8), but that
 * is beyond the rates the I2S timing is specified for, so it is not
 * offered until it has been shown to work on the hardware.
 */
#define SOC_I2S1_RATE_MAX 192000
static const unsigned int soc_i2s1_supported_sample_rates[13] = {
	8000,  11025, 12000, 16000, 22050,  24000,  32000,
	44100, 48000, 88200, 96000, 176400, 192000};

/*
 * Rates of the ADDA uplink, which takes the MT6357 ADC samples over MTKAIF:
 * the rates the PMIC uplink has and AFE_ADDA_UL_SRC_CON0 has a code for.
 */
#define SOC_ADDA_UL_RATES                                                      \
	(SNDRV_PCM_RATE_8000 | SNDRV_PCM_RATE_16000 | SNDRV_PCM_RATE_32000 |   \
	 SNDRV_PCM_RATE_48000)
#define SOC_ADDA_UL_RATE_MIN 8000
#define SOC_ADDA_UL_RATE_MAX 48000
static const unsigned int soc_adda_ul_supported_sample_rates[4] = {
	8000, 16000, 32000, 48000};

/*
 * Samples of the ADDA uplink: up to 24 bits from the PMIC ADC, which the VUL
 * memif stores as S16_LE or in the upper 24 bits of S32_LE. Two channels,
 * from the left and right preamplifier and ADC of the MT6357.
 */
#define SOC_ADDA_UL_FMTS (SNDRV_PCM_FMTBIT_S16_LE | SNDRV_PCM_FMTBIT_S32_LE)
#define SOC_ADDA_UL_SIG_BITS 24
#define SOC_ADDA_UL_CHANNELS_MAX 2

/* Conventional and unconventional channels supported */
static const unsigned int soc_multiple_supported_channels[3] = {1, 2, 4};

unsigned long audio_frame_to_bytes(struct snd_pcm_substream *substream,
				   unsigned long count);
unsigned long audio_bytes_to_frame(struct snd_pcm_substream *substream,
				   unsigned long count);

extern void *AFE_BASE_ADDRESS;

extern int mtk_soc_always_hd;
extern int extcodec_echoref_control;

#endif
