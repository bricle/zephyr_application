/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/audio/codec.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/kernel.h>
#include <zephyr/linker/section_tags.h>
#include <zephyr/sys/printk.h>

#define SAMPLE_RATE_HZ   48000U
#define MCLK_HZ          (256U * SAMPLE_RATE_HZ)
#define TONE_PERIOD      (SAMPLE_RATE_HZ / 1000U)
#define FRAMES_PER_BLOCK (SAMPLE_RATE_HZ / 100U)
#define CHANNELS         2U
#define BLOCK_SIZE       (FRAMES_PER_BLOCK * CHANNELS * sizeof(int32_t))
#define BLOCK_COUNT      4U
#define QUEUED_TX_BLOCKS 3U
#define IO_TIMEOUT_MS    100

static const struct device *const codec = DEVICE_DT_GET(DT_ALIAS(codec0));
static const struct device *const tx = DEVICE_DT_GET(DT_ALIAS(i2s_tx));
static const struct device *const rx = DEVICE_DT_GET(DT_ALIAS(i2s_rx));

K_MEM_SLAB_DEFINE_IN_SECT_STATIC(tx_slab, __nocache, BLOCK_SIZE, BLOCK_COUNT, 32);
K_MEM_SLAB_DEFINE_IN_SECT_STATIC(rx_slab, __nocache, BLOCK_SIZE, BLOCK_COUNT, 32);

static int queue_tx_block(bool tone)
{
	void *block;
	int ret = k_mem_slab_alloc(&tx_slab, &block, K_MSEC(IO_TIMEOUT_MS));

	if (ret < 0) {
		return ret;
	}

	int32_t *samples = block;

	for (size_t i = 0; i < FRAMES_PER_BLOCK; ++i) {
		int32_t phase = i % TONE_PERIOD;
		int32_t triangle = MIN(phase, (int32_t)TONE_PERIOD - phase);
		int32_t sample = tone ? (triangle * 8192 / (int32_t)(TONE_PERIOD / 2U) - 4096) : 0;

		samples[i * CHANNELS] = sample * 65536;
		samples[i * CHANNELS + 1] = sample * 65536;
	}

	ret = i2s_write(tx, block, BLOCK_SIZE);
	if (ret < 0) {
		k_mem_slab_free(&tx_slab, block);
	}
	return ret;
}

static void accumulate_peaks(const int32_t *samples, size_t size, int32_t peaks[CHANNELS])
{
	for (size_t i = 0; i < size / sizeof(*samples); ++i) {
		int32_t amplitude = samples[i] / 65536;
		int32_t magnitude = amplitude < 0 ? -amplitude : amplitude;

		peaks[i % CHANNELS] = MAX(peaks[i % CHANNELS], magnitude);
	}
}

static int stream_audio(void)
{
	int32_t peaks[CHANNELS] = {0};
	uint32_t blocks = 0;
	bool tone = false;

	while (true) {
		void *block;
		size_t size;
		int ret = i2s_read(rx, &block, &size);

		if (ret < 0) {
			return ret;
		}
		accumulate_peaks(block, size, peaks);
		k_mem_slab_free(&rx_slab, block);

		ret = queue_tx_block(tone);
		if (ret < 0) {
			return ret;
		}
		if (++blocks == SAMPLE_RATE_HZ / FRAMES_PER_BLOCK) {
			printk("Capture peak L=%d R=%d / 32768, TX %s\n", peaks[0], peaks[1],
			       tone ? "1 kHz" : "silent");
			peaks[0] = 0;
			peaks[1] = 0;
			blocks = 0;
			tone = !tone;
		}
	}
}

int main(void)
{
	struct i2s_config rx_cfg = {
		.word_size = 32,
		.channels = CHANNELS,
		.format = I2S_FMT_DATA_FORMAT_I2S | I2S_FMT_CLK_NF_NB,
		.options = I2S_OPT_BIT_CLK_TARGET | I2S_OPT_FRAME_CLK_TARGET,
		.frame_clk_freq = SAMPLE_RATE_HZ,
		.mem_slab = &rx_slab,
		.block_size = BLOCK_SIZE,
		.timeout = IO_TIMEOUT_MS,
	};
	struct i2s_config tx_cfg = rx_cfg;
	struct audio_codec_cfg codec_cfg = {
		.mclk_freq = MCLK_HZ,
		.dai_type = AUDIO_DAI_TYPE_I2S,
		.dai_cfg.i2s = rx_cfg,
		.dai_route = AUDIO_ROUTE_PLAYBACK_CAPTURE,
	};
	int ret;

	if (!device_is_ready(codec) || !device_is_ready(tx) || !device_is_ready(rx)) {
		printk("ES8388 or SAI1 device unavailable\n");
		return -ENODEV;
	}

	/* Configure the synchronous receiver before enabling the clock source. */
	ret = i2s_configure(rx, I2S_DIR_RX, &rx_cfg);
	if (ret < 0) {
		goto out;
	}
	tx_cfg.options = I2S_OPT_BIT_CLK_CONTROLLER | I2S_OPT_FRAME_CLK_CONTROLLER;
	tx_cfg.mem_slab = &tx_slab;
	ret = i2s_configure(tx, I2S_DIR_TX, &tx_cfg);
	if (ret < 0) {
		goto out;
	}
	ret = audio_codec_configure(codec, &codec_cfg);
	if (ret < 0) {
		goto drop_tx;
	}
	ret = audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME, AUDIO_CHANNEL_ALL,
				       (audio_property_value_t){.vol = -12});
	if (ret < 0) {
		goto drop_tx;
	}
	for (size_t i = 0; i < QUEUED_TX_BLOCKS; ++i) {
		ret = queue_tx_block(false);
		if (ret < 0) {
			goto drop_tx;
		}
	}
	ret = i2s_trigger(rx, I2S_DIR_RX, I2S_TRIGGER_START);
	if (ret < 0) {
		goto drop_rx;
	}
	ret = i2s_trigger(tx, I2S_DIR_TX, I2S_TRIGGER_START);
	if (ret < 0) {
		goto drop_rx;
	}
	ret = audio_codec_start(codec, AUDIO_DAI_DIR_TXRX);
	if (ret == 0) {
		printk("ES8388 48 kHz stereo playback and capture\n");
		ret = stream_audio();
	}
	(void)audio_codec_stop(codec, AUDIO_DAI_DIR_TXRX);
drop_rx:
	(void)i2s_trigger(rx, I2S_DIR_RX, I2S_TRIGGER_DROP);
drop_tx:
	(void)i2s_trigger(tx, I2S_DIR_TX, I2S_TRIGGER_DROP);
out:
	printk("ES8388 test stopped (%d)\n", ret);
	return ret;
}
