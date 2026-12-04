/* SPDX-License-Identifier: Apache-2.0 */

#define DT_DRV_COMPAT everest_es8388

#include <zephyr/audio/codec.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(es8388, CONFIG_AUDIO_CODEC_LOG_LEVEL);

/* ES8388 datasheet, revision 12.0, sections 4 and 6. */
#define ES8388_CONTROL1      0x00U
#define ES8388_CONTROL2      0x01U
#define ES8388_CHIP_POWER    0x02U
#define ES8388_ADC_POWER     0x03U
#define ES8388_DAC_POWER     0x04U
#define ES8388_CLOCK_ROLE    0x08U
#define ES8388_ADC_PGA       0x09U
#define ES8388_ADC_INPUT     0x0aU
#define ES8388_ADC_MODE      0x0bU
#define ES8388_ADC_FORMAT    0x0cU
#define ES8388_ADC_RATE      0x0dU
#define ES8388_ADC_CONTROL7  0x0fU
#define ES8388_ADC_VOLUME_L  0x10U
#define ES8388_DAC_FORMAT    0x17U
#define ES8388_DAC_RATE      0x18U
#define ES8388_DAC_CONTROL3  0x19U
#define ES8388_DAC_VOLUME_L  0x1aU
#define ES8388_MIXER_L       0x27U
#define ES8388_MIXER_R       0x2aU
#define ES8388_LRCK_CONTROL  0x2bU
#define ES8388_OUT1_VOLUME_L 0x2eU
#define ES8388_OUT1_VOLUME_R 0x2fU
#define ES8388_OUT2_VOLUME_L 0x30U
#define ES8388_OUT2_VOLUME_R 0x31U

#define ES8388_SOFT_RESET        BIT(7)
#define ES8388_ENABLE_REF        BIT(2)
#define ES8388_VMID_50K          0x01U
#define ES8388_VMID_500K         0x02U
#define ES8388_ANALOG_ON         0x50U
#define ES8388_ANALOG_OFF        (ES8388_ANALOG_ON | BIT(3))
#define ES8388_CHIP_POWER_DOWN   0xf3U
#define ES8388_DAC_CLOCK_OFF     (BIT(2) | BIT(0))
#define ES8388_ADC_CLOCK_OFF     (BIT(3) | BIT(1))
#define ES8388_ADC_POWER_DOWN    0xfcU
#define ES8388_ADC_MIC_BIAS_OFF  BIT(3)
#define ES8388_DAC_POWER_DOWN    (BIT(7) | BIT(6))
#define ES8388_DAC_OUT1          (BIT(5) | BIT(4))
#define ES8388_DAC_OUT2          (BIT(3) | BIT(2))
#define ES8388_DAC_BOTH          (ES8388_DAC_OUT1 | ES8388_DAC_OUT2)
#define ES8388_SHARED_LRCK       BIT(7)
#define ES8388_ADC_DIFF_PAIR2    BIT(7)
#define ES8388_ADC_COPY_LEFT     BIT(6)
#define ES8388_ADC_MODE_DEFAULT  BIT(1)
#define ES8388_ADC_DOUBLE_SPEED  BIT(5)
#define ES8388_DAC_DOUBLE_SPEED  BIT(5)
#define ES8388_VOLUME_SOFT_RAMP  BIT(5)
#define ES8388_MUTE              BIT(2)
#define ES8388_DAC_CONTROL3_BASE (ES8388_VOLUME_SOFT_RAMP | BIT(1))
#define ES8388_DAC_TO_MIXER      0xb8U
#define ES8388_OUT_GAIN_0_DB     0x1eU
#define ES8388_MAX_ATTENUATION   96
#define ES8388_SETTLE_MS         100

enum es8388_source {
	ES8388_ADC_LINE1,
	ES8388_ADC_LINE2,
	ES8388_ADC_DIFFERENTIAL1,
	ES8388_ADC_DIFFERENTIAL2,
};

enum es8388_path {
	ES8388_PLAYBACK,
	ES8388_CAPTURE,
	ES8388_PATH_COUNT,
};

struct es8388_reg {
	uint8_t addr;
	uint8_t value;
};

struct es8388_config {
	struct i2c_dt_spec i2c;
	enum es8388_source input;
	uint8_t pga;
	uint8_t outputs;
};

struct es8388_levels {
	uint8_t attenuation[2];
	bool muted;
};

struct es8388_data {
	struct k_mutex lock;
	struct es8388_levels levels[ES8388_PATH_COUNT];
	audio_dai_dir_t configured;
	audio_dai_dir_t running;
};

static const struct {
	audio_dai_dir_t dir;
	uint8_t mute_reg;
	uint8_t mute_base;
	uint8_t volume_l;
} paths[] = {
	[ES8388_PLAYBACK] = {AUDIO_DAI_DIR_TX, ES8388_DAC_CONTROL3, ES8388_DAC_CONTROL3_BASE,
			     ES8388_DAC_VOLUME_L},
	[ES8388_CAPTURE] = {AUDIO_DAI_DIR_RX, ES8388_ADC_CONTROL7, ES8388_VOLUME_SOFT_RAMP,
			    ES8388_ADC_VOLUME_L},
};

static int es8388_write(const struct device *dev, uint8_t reg, uint8_t value)
{
	const struct es8388_config *cfg = dev->config;
	int ret = i2c_reg_write_byte_dt(&cfg->i2c, reg, value);

	if (ret < 0) {
		LOG_ERR("Register 0x%02x write failed (%d)", reg, ret);
	}
	return ret;
}

static int es8388_write_regs(const struct device *dev, const struct es8388_reg *regs, size_t count,
			     bool best_effort)
{
	int first_error = 0;

	for (size_t i = 0; i < count; ++i) {
		int ret = es8388_write(dev, regs[i].addr, regs[i].value);

		if (ret < 0 && first_error == 0) {
			first_error = ret;
			if (!best_effort) {
				break;
			}
		}
	}
	return first_error;
}

static int es8388_quiesce(const struct device *dev)
{
	static const struct es8388_reg standby[] = {
		{ES8388_DAC_CONTROL3, ES8388_DAC_CONTROL3_BASE | ES8388_MUTE},
		{ES8388_ADC_CONTROL7, ES8388_VOLUME_SOFT_RAMP | ES8388_MUTE},
		{ES8388_DAC_POWER, ES8388_DAC_POWER_DOWN},
		{ES8388_ADC_POWER, ES8388_ADC_POWER_DOWN},
		{ES8388_CHIP_POWER, ES8388_CHIP_POWER_DOWN},
		{ES8388_CONTROL2, ES8388_ANALOG_OFF},
	};

	return es8388_write_regs(dev, standby, ARRAY_SIZE(standby), true);
}

static int es8388_word_code(uint8_t bits)
{
	switch (bits) {
	case 16:
		return 3;
	case 18:
		return 2;
	case 20:
		return 1;
	case 24:
		return 0;
	case 32:
		return 4;
	default:
		return -ENOTSUP;
	}
}

static int es8388_rate_code(uint32_t rate, uint32_t mclk)
{
	/* Indices are the ADCFsRatio/DACFsRatio codes. Table 1 lists target-mode ratios. */
	static const uint16_t ratios[] = {128, 192, 256, 384, 512, 0, 768, 1024};
	bool double_speed = rate > 50000U;
	size_t first = double_speed ? 0 : 2;
	size_t end = double_speed ? 5 : ARRAY_SIZE(ratios);

	if (rate < 8000U || rate > 100000U || mclk == 0U || mclk % rate != 0U) {
		return -EINVAL;
	}
	for (size_t i = first; i < end; ++i) {
		if (mclk / rate == ratios[i]) {
			return i;
		}
	}
	return -EINVAL;
}

static audio_dai_dir_t es8388_route_dirs(audio_route_t route)
{
	switch (route) {
	case AUDIO_ROUTE_PLAYBACK:
		return AUDIO_DAI_DIR_TX;
	case AUDIO_ROUTE_CAPTURE:
		return AUDIO_DAI_DIR_RX;
	case AUDIO_ROUTE_PLAYBACK_CAPTURE:
		return AUDIO_DAI_DIR_TXRX;
	default:
		return 0;
	}
}

static int es8388_configure(const struct device *dev, struct audio_codec_cfg *cfg)
{
	static const uint8_t inputs[] = {
		[ES8388_ADC_LINE1] = 0x00,
		[ES8388_ADC_LINE2] = 0x50,
		[ES8388_ADC_DIFFERENTIAL1] = 0xf0,
		[ES8388_ADC_DIFFERENTIAL2] = 0xf0,
	};
	const struct es8388_config *hw = dev->config;
	struct es8388_data *data = dev->data;
	const struct i2s_config *i2s = &cfg->dai_cfg.i2s;
	const uint8_t clock_options = I2S_OPT_BIT_CLK_TARGET | I2S_OPT_FRAME_CLK_TARGET;
	audio_dai_dir_t dirs = es8388_route_dirs(cfg->dai_route);
	bool differential =
		hw->input == ES8388_ADC_DIFFERENTIAL1 || hw->input == ES8388_ADC_DIFFERENTIAL2;
	bool double_speed = i2s->frame_clk_freq > 50000U;
	int word_code;
	int rate_code;
	int ret;

	if (cfg->dai_type != AUDIO_DAI_TYPE_I2S || dirs == 0U || i2s->channels != 2U ||
	    i2s->format != (I2S_FMT_DATA_FORMAT_I2S | I2S_FMT_CLK_NF_NB | I2S_FMT_DATA_ORDER_MSB) ||
	    i2s->options != clock_options) {
		return -ENOTSUP;
	}
	word_code = es8388_word_code(i2s->word_size);
	if (word_code < 0) {
		return word_code;
	}
	rate_code = es8388_rate_code(i2s->frame_clk_freq, cfg->mclk_freq);
	if (rate_code < 0) {
		return rate_code;
	}

	const struct es8388_reg setup[] = {
		{ES8388_CONTROL1, ES8388_ENABLE_REF | ES8388_VMID_50K},
		{ES8388_CONTROL2, ES8388_ANALOG_ON},
		{ES8388_CLOCK_ROLE, 0},
		{ES8388_LRCK_CONTROL, ES8388_SHARED_LRCK},
		{ES8388_ADC_PGA, (hw->pga << 4) | hw->pga},
		{ES8388_ADC_INPUT, inputs[hw->input]},
		{ES8388_ADC_MODE,
		 ES8388_ADC_MODE_DEFAULT |
			 (hw->input == ES8388_ADC_DIFFERENTIAL2 ? ES8388_ADC_DIFF_PAIR2 : 0)},
		{ES8388_ADC_FORMAT, (word_code << 2) | (differential ? ES8388_ADC_COPY_LEFT : 0)},
		{ES8388_ADC_RATE, rate_code | (double_speed ? ES8388_ADC_DOUBLE_SPEED : 0)},
		{ES8388_DAC_FORMAT, word_code << 3},
		{ES8388_DAC_RATE, rate_code | (double_speed ? ES8388_DAC_DOUBLE_SPEED : 0)},
		{ES8388_MIXER_L, ES8388_DAC_TO_MIXER},
		{ES8388_MIXER_R, ES8388_DAC_TO_MIXER},
		{ES8388_OUT1_VOLUME_L, ES8388_OUT_GAIN_0_DB},
		{ES8388_OUT1_VOLUME_R, ES8388_OUT_GAIN_0_DB},
		{ES8388_OUT2_VOLUME_L, ES8388_OUT_GAIN_0_DB},
		{ES8388_OUT2_VOLUME_R, ES8388_OUT_GAIN_0_DB},
	};
	const struct es8388_reg power_up[] = {
		{ES8388_CONTROL1, ES8388_ENABLE_REF | ES8388_VMID_500K},
		{ES8388_CHIP_POWER, ((dirs & AUDIO_DAI_DIR_TX) ? 0 : ES8388_DAC_CLOCK_OFF) |
					    ((dirs & AUDIO_DAI_DIR_RX) ? 0 : ES8388_ADC_CLOCK_OFF)},
		{ES8388_ADC_POWER,
		 (dirs & AUDIO_DAI_DIR_RX) ? ES8388_ADC_MIC_BIAS_OFF : ES8388_ADC_POWER_DOWN},
		{ES8388_DAC_POWER, (dirs & AUDIO_DAI_DIR_TX) ? hw->outputs : ES8388_DAC_POWER_DOWN},
	};

	k_mutex_lock(&data->lock, K_FOREVER);
	if (data->running != 0U) {
		k_mutex_unlock(&data->lock);
		return -EBUSY;
	}

	data->configured = 0;
	ret = es8388_quiesce(dev);
	if (ret == 0) {
		ret = es8388_write_regs(dev, setup, ARRAY_SIZE(setup), false);
	}
	if (ret == 0) {
		k_msleep(ES8388_SETTLE_MS);
		ret = es8388_write_regs(dev, power_up, ARRAY_SIZE(power_up), false);
	}
	if (ret < 0) {
		(void)es8388_quiesce(dev);
	} else {
		data->configured = dirs;
	}
	k_mutex_unlock(&data->lock);
	return ret;
}

static int es8388_mute(const struct device *dev, enum es8388_path path, bool mute)
{
	return es8388_write(dev, paths[path].mute_reg,
			    paths[path].mute_base | (mute ? ES8388_MUTE : 0));
}

static int es8388_apply_path(const struct device *dev, enum es8388_path path)
{
	const struct es8388_data *data = dev->data;
	const struct es8388_levels *levels = &data->levels[path];
	const struct es8388_reg volume[] = {
		{paths[path].volume_l, levels->attenuation[0]},
		{paths[path].volume_l + 1U, levels->attenuation[1]},
	};
	int ret = 0;

	if (levels->muted) {
		ret = es8388_mute(dev, path, true);
	}
	if (ret == 0) {
		ret = es8388_write_regs(dev, volume, ARRAY_SIZE(volume), false);
	}
	if (ret == 0 && !levels->muted) {
		ret = es8388_mute(dev, path, false);
	}
	return ret;
}

/* Called with the device locked. Retry the mute even for an already stopped path. */
static int es8388_stop_paths(const struct device *dev, audio_dai_dir_t dirs)
{
	struct es8388_data *data = dev->data;
	int first_error = 0;

	data->running &= ~dirs;
	for (size_t i = 0; i < ARRAY_SIZE(paths); ++i) {
		if (dirs & paths[i].dir) {
			int ret = es8388_mute(dev, i, true);

			if (ret < 0 && first_error == 0) {
				first_error = ret;
			}
		}
	}
	return first_error;
}

static int es8388_start(const struct device *dev, audio_dai_dir_t dirs)
{
	struct es8388_data *data = dev->data;
	int ret = 0;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (dirs == 0 || (dirs & ~data->configured) != 0U) {
		ret = -EINVAL;
		goto out;
	}

	dirs &= ~data->running;
	for (size_t i = 0; i < ARRAY_SIZE(paths); ++i) {
		if (dirs & paths[i].dir) {
			ret = es8388_apply_path(dev, i);
			if (ret < 0) {
				(void)es8388_stop_paths(dev, dirs);
				goto out;
			}
		}
	}
	data->running |= dirs;
out:
	k_mutex_unlock(&data->lock);
	return ret;
}

static int es8388_stop(const struct device *dev, audio_dai_dir_t dirs)
{
	struct es8388_data *data = dev->data;
	int ret = -EINVAL;

	k_mutex_lock(&data->lock, K_FOREVER);
	if (dirs != 0U && (dirs & ~data->configured) == 0U) {
		ret = es8388_stop_paths(dev, dirs);
	}
	k_mutex_unlock(&data->lock);
	return ret;
}

static void es8388_start_output(const struct device *dev)
{
	int ret = es8388_start(dev, AUDIO_DAI_DIR_TX);

	if (ret < 0) {
		LOG_ERR("Playback start failed (%d)", ret);
	}
}

static void es8388_stop_output(const struct device *dev)
{
	int ret = es8388_stop(dev, AUDIO_DAI_DIR_TX);

	if (ret < 0) {
		LOG_ERR("Playback stop failed (%d)", ret);
	}
}

static int es8388_set_property(const struct device *dev, audio_property_t property,
			       audio_channel_t channel, audio_property_value_t value)
{
	struct es8388_data *data = dev->data;
	enum es8388_path path;
	bool mute_property;

	switch (property) {
	case AUDIO_PROPERTY_OUTPUT_VOLUME:
	case AUDIO_PROPERTY_OUTPUT_MUTE:
		path = ES8388_PLAYBACK;
		mute_property = property == AUDIO_PROPERTY_OUTPUT_MUTE;
		break;
	case AUDIO_PROPERTY_INPUT_VOLUME:
	case AUDIO_PROPERTY_INPUT_MUTE:
		path = ES8388_CAPTURE;
		mute_property = property == AUDIO_PROPERTY_INPUT_MUTE;
		break;
	default:
		return -ENOTSUP;
	}

	if (path == ES8388_PLAYBACK && channel == AUDIO_CHANNEL_HEADPHONE_LEFT) {
		channel = AUDIO_CHANNEL_FRONT_LEFT;
	} else if (path == ES8388_PLAYBACK && channel == AUDIO_CHANNEL_HEADPHONE_RIGHT) {
		channel = AUDIO_CHANNEL_FRONT_RIGHT;
	}
	if (channel != AUDIO_CHANNEL_ALL &&
	    (mute_property ||
	     (channel != AUDIO_CHANNEL_FRONT_LEFT && channel != AUDIO_CHANNEL_FRONT_RIGHT))) {
		return -ENOTSUP;
	}
	if (!mute_property && (value.vol < -ES8388_MAX_ATTENUATION || value.vol > 0)) {
		return -ERANGE;
	}

	k_mutex_lock(&data->lock, K_FOREVER);
	if (mute_property) {
		data->levels[path].muted = value.mute;
	} else {
		uint8_t attenuation = -value.vol * 2;

		if (channel != AUDIO_CHANNEL_FRONT_RIGHT) {
			data->levels[path].attenuation[0] = attenuation;
		}
		if (channel != AUDIO_CHANNEL_FRONT_LEFT) {
			data->levels[path].attenuation[1] = attenuation;
		}
	}
	k_mutex_unlock(&data->lock);
	return 0;
}

static int es8388_apply_properties(const struct device *dev)
{
	struct es8388_data *data = dev->data;
	int first_error = 0;

	k_mutex_lock(&data->lock, K_FOREVER);
	for (size_t i = 0; i < ARRAY_SIZE(paths); ++i) {
		if (data->running & paths[i].dir) {
			int ret = es8388_apply_path(dev, i);

			if (ret < 0) {
				(void)es8388_stop_paths(dev, paths[i].dir);
				if (first_error == 0) {
					first_error = ret;
				}
			}
		}
	}
	k_mutex_unlock(&data->lock);
	return first_error;
}

static int es8388_init(const struct device *dev)
{
	const struct es8388_config *cfg = dev->config;
	struct es8388_data *data = dev->data;
	int ret;
	int standby_ret;

	if (!i2c_is_ready_dt(&cfg->i2c)) {
		return -ENODEV;
	}
	k_mutex_init(&data->lock);
	ret = es8388_write(dev, ES8388_CONTROL1, ES8388_SOFT_RESET);
	if (ret == 0) {
		ret = es8388_write(dev, ES8388_CONTROL1, 0);
	}
	if (ret == 0) {
		k_msleep(ES8388_SETTLE_MS);
	}
	standby_ret = es8388_quiesce(dev);

	return ret < 0 ? ret : standby_ret;
}

static DEVICE_API(audio_codec, es8388_api) = {
	.configure = es8388_configure,
	.start_output = es8388_start_output,
	.stop_output = es8388_stop_output,
	.set_property = es8388_set_property,
	.apply_properties = es8388_apply_properties,
	.start = es8388_start,
	.stop = es8388_stop,
};

#define ES8388_DEFINE(n)                                                                           \
	static const struct es8388_config es8388_config_##n = {                                    \
		.i2c = I2C_DT_SPEC_INST_GET(n),                                                    \
		.input = UTIL_CAT(ES8388_ADC_, DT_INST_STRING_UPPER_TOKEN(n, everest_adc_input)),  \
		.pga = DT_INST_PROP(n, everest_adc_pga_gain_db) / 3,                               \
		.outputs =                                                                         \
			UTIL_CAT(ES8388_DAC_, DT_INST_STRING_UPPER_TOKEN(n, everest_dac_output)),  \
	};                                                                                         \
	static struct es8388_data es8388_data_##n;                                                 \
	DEVICE_DT_INST_DEFINE(n, es8388_init, NULL, &es8388_data_##n, &es8388_config_##n,          \
			      POST_KERNEL, CONFIG_AUDIO_CODEC_INIT_PRIORITY, &es8388_api);

DT_INST_FOREACH_STATUS_OKAY(ES8388_DEFINE)
