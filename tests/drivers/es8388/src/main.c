/* SPDX-License-Identifier: Apache-2.0 */

#include <zephyr/audio/codec.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/i2c_emul.h>
#include <zephyr/ztest.h>

#define CODEC_NODE   DT_NODELABEL(es8388)
#define CHIP_POWER   0x02
#define ADC_POWER    0x03
#define DAC_POWER    0x04
#define CLOCK_ROLE   0x08
#define ADC_PGA      0x09
#define ADC_INPUT    0x0a
#define ADC_FORMAT   0x0c
#define ADC_RATE     0x0d
#define ADC_MUTE     0x0f
#define ADC_VOL_L    0x10
#define ADC_VOL_R    0x11
#define DAC_FORMAT   0x17
#define DAC_RATE     0x18
#define DAC_MUTE     0x19
#define DAC_VOL_L    0x1a
#define DAC_VOL_R    0x1b
#define LRCK_CONTROL 0x2b
#define MUTE_BIT     BIT(2)

static const struct device *const codec = DEVICE_DT_GET(CODEC_NODE);

static struct {
	uint8_t registers[0x35];
	unsigned int writes;
	int fail_reg;
	uint8_t fail_value;
} bus = {.fail_reg = -1};

static int emul_init(const struct emul *target, const struct device *parent)
{
	ARG_UNUSED(target);
	ARG_UNUSED(parent);
	return 0;
}

static int emul_transfer(const struct emul *target, struct i2c_msg *msgs, int num_msgs, int addr)
{
	ARG_UNUSED(target);

	if (addr != DT_REG_ADDR(CODEC_NODE) || num_msgs != 1 || msgs[0].len != 2 ||
	    (msgs[0].flags & I2C_MSG_READ) != 0U || msgs[0].buf[0] >= sizeof(bus.registers)) {
		return -EIO;
	}

	uint8_t reg = msgs[0].buf[0];
	uint8_t value = msgs[0].buf[1];

	bus.registers[reg] = value;
	++bus.writes;
	/* I2C can report an error after the codec has latched the write. */
	if (reg == bus.fail_reg && value == bus.fail_value) {
		bus.fail_reg = -1;
		return -EIO;
	}
	return 0;
}

static const struct i2c_emul_api emul_api = {
	.transfer = emul_transfer,
};

EMUL_DT_DEFINE(CODEC_NODE, emul_init, NULL, NULL, &emul_api, NULL);

static struct audio_codec_cfg default_config(void)
{
	return (struct audio_codec_cfg){
		.mclk_freq = 12288000,
		.dai_type = AUDIO_DAI_TYPE_I2S,
		.dai_route = AUDIO_ROUTE_PLAYBACK_CAPTURE,
		.dai_cfg.i2s = {
			.word_size = 32,
			.channels = 2,
			.format = I2S_FMT_DATA_FORMAT_I2S,
			.options = I2S_OPT_BIT_CLK_TARGET | I2S_OPT_FRAME_CLK_TARGET,
			.frame_clk_freq = 48000,
		},
	};
}

static void reset_codec(void *fixture)
{
	struct audio_codec_cfg cfg = default_config();

	ARG_UNUSED(fixture);
	zassert_true(device_is_ready(codec));
	bus.fail_reg = -1;
	(void)audio_codec_stop(codec, AUDIO_DAI_DIR_TX);
	(void)audio_codec_stop(codec, AUDIO_DAI_DIR_RX);
	zassert_ok(audio_codec_configure(codec, &cfg));
	zassert_ok(audio_codec_set_property(codec, AUDIO_PROPERTY_INPUT_MUTE, AUDIO_CHANNEL_ALL,
					    (audio_property_value_t){.mute = false}));
}

ZTEST_SUITE(es8388, NULL, NULL, reset_codec, NULL, NULL);

ZTEST(es8388, test_full_duplex_controls)
{
	struct audio_codec_cfg cfg = default_config();

	zassert_equal(bus.registers[CLOCK_ROLE], 0);
	zassert_equal(bus.registers[ADC_PGA], 0x44);
	zassert_equal(bus.registers[ADC_INPUT], 0xf0);
	zassert_equal(bus.registers[ADC_FORMAT], 0x50);
	zassert_equal(bus.registers[DAC_FORMAT], 0x20);
	zassert_equal(bus.registers[ADC_RATE], 2);
	zassert_equal(bus.registers[DAC_RATE], 2);
	zassert_equal(bus.registers[LRCK_CONTROL], BIT(7));
	zassert_equal(bus.registers[DAC_POWER], 0x3c);
	zassert_true(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_true(bus.registers[DAC_MUTE] & MUTE_BIT);

	zassert_ok(audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME,
					    AUDIO_CHANNEL_FRONT_LEFT,
					    (audio_property_value_t){.vol = -6}));
	zassert_ok(audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME,
					    AUDIO_CHANNEL_FRONT_RIGHT,
					    (audio_property_value_t){.vol = -96}));
	zassert_ok(audio_codec_set_property(codec, AUDIO_PROPERTY_INPUT_VOLUME, AUDIO_CHANNEL_ALL,
					    (audio_property_value_t){.vol = -3}));
	zassert_ok(audio_codec_start(codec, AUDIO_DAI_DIR_TX));
	zassert_equal(bus.registers[DAC_VOL_L], 12);
	zassert_equal(bus.registers[DAC_VOL_R], 192);
	zassert_false(bus.registers[DAC_MUTE] & MUTE_BIT);
	zassert_true(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_ok(audio_codec_start(codec, AUDIO_DAI_DIR_RX));
	zassert_equal(bus.registers[ADC_VOL_L], 6);
	zassert_equal(bus.registers[ADC_VOL_R], 6);
	zassert_false(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_equal(audio_codec_configure(codec, &cfg), -EBUSY);

	zassert_ok(audio_codec_set_property(codec, AUDIO_PROPERTY_INPUT_MUTE, AUDIO_CHANNEL_ALL,
					    (audio_property_value_t){.mute = true}));
	zassert_false(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_ok(audio_codec_apply_properties(codec));
	zassert_true(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_false(bus.registers[DAC_MUTE] & MUTE_BIT);
	zassert_ok(audio_codec_stop(codec, AUDIO_DAI_DIR_TX));
	zassert_ok(audio_codec_apply_properties(codec));
	zassert_true(bus.registers[DAC_MUTE] & MUTE_BIT);
}

ZTEST(es8388, test_route_and_clock_validation)
{
	struct audio_codec_cfg cfg = default_config();
	unsigned int previous_writes = bus.writes;

	cfg.mclk_freq = 11289600;
	zassert_equal(audio_codec_configure(codec, &cfg), -EINVAL);
	cfg = default_config();
	cfg.dai_cfg.i2s.options |= I2S_OPT_BIT_CLK_GATED;
	zassert_equal(audio_codec_configure(codec, &cfg), -ENOTSUP);
	zassert_equal(bus.writes, previous_writes);
	zassert_equal(audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME,
					       AUDIO_CHANNEL_ALL,
					       (audio_property_value_t){.vol = 1}),
		      -ERANGE);

	cfg = default_config();
	cfg.dai_route = AUDIO_ROUTE_CAPTURE;
	cfg.dai_cfg.i2s.frame_clk_freq = 96000;
	zassert_ok(audio_codec_configure(codec, &cfg));
	zassert_equal(bus.registers[ADC_RATE], BIT(5));
	zassert_equal(bus.registers[DAC_RATE], BIT(5));
	zassert_equal(bus.registers[CHIP_POWER], 0x05);
	zassert_equal(bus.registers[ADC_POWER], 0x08);
	zassert_equal(bus.registers[DAC_POWER], 0xc0);
	zassert_equal(audio_codec_start(codec, AUDIO_DAI_DIR_TX), -EINVAL);

	cfg = default_config();
	cfg.dai_route = AUDIO_ROUTE_PLAYBACK;
	zassert_ok(audio_codec_configure(codec, &cfg));
	zassert_equal(bus.registers[CHIP_POWER], 0x0a);
	zassert_equal(bus.registers[ADC_POWER], 0xfc);
	zassert_equal(bus.registers[DAC_POWER], 0x3c);
	zassert_equal(audio_codec_start(codec, AUDIO_DAI_DIR_RX), -EINVAL);
}

ZTEST(es8388, test_start_and_apply_recover_from_i2c_error)
{
	bus.fail_reg = ADC_MUTE;
	bus.fail_value = 0x20;
	zassert_equal(audio_codec_start(codec, AUDIO_DAI_DIR_TXRX), -EIO);
	zassert_true(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_true(bus.registers[DAC_MUTE] & MUTE_BIT);

	zassert_ok(audio_codec_start(codec, AUDIO_DAI_DIR_TX));
	bus.fail_reg = ADC_MUTE;
	zassert_equal(audio_codec_start(codec, AUDIO_DAI_DIR_TXRX), -EIO);
	zassert_true(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_false(bus.registers[DAC_MUTE] & MUTE_BIT);
	zassert_ok(audio_codec_start(codec, AUDIO_DAI_DIR_RX));

	zassert_ok(audio_codec_set_property(codec, AUDIO_PROPERTY_OUTPUT_VOLUME, AUDIO_CHANNEL_ALL,
					    (audio_property_value_t){.vol = -12}));
	bus.fail_reg = DAC_VOL_R;
	bus.fail_value = 24;
	zassert_equal(audio_codec_apply_properties(codec), -EIO);
	zassert_true(bus.registers[DAC_MUTE] & MUTE_BIT);
	zassert_false(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_ok(audio_codec_apply_properties(codec));
	zassert_true(bus.registers[DAC_MUTE] & MUTE_BIT);
	zassert_ok(audio_codec_start(codec, AUDIO_DAI_DIR_TX));
	zassert_equal(bus.registers[DAC_VOL_R], 24);
	zassert_false(bus.registers[DAC_MUTE] & MUTE_BIT);
}

ZTEST(es8388, test_configure_recovers_from_i2c_error)
{
	struct audio_codec_cfg cfg = default_config();

	bus.fail_reg = DAC_POWER;
	bus.fail_value = 0x3c;
	zassert_equal(audio_codec_configure(codec, &cfg), -EIO);
	zassert_equal(bus.registers[CHIP_POWER], 0xf3);
	zassert_equal(bus.registers[ADC_POWER], 0xfc);
	zassert_equal(bus.registers[DAC_POWER], 0xc0);
	zassert_true(bus.registers[ADC_MUTE] & MUTE_BIT);
	zassert_true(bus.registers[DAC_MUTE] & MUTE_BIT);
	zassert_equal(audio_codec_start(codec, AUDIO_DAI_DIR_TXRX), -EINVAL);
	zassert_ok(audio_codec_configure(codec, &cfg));
	zassert_ok(audio_codec_start(codec, AUDIO_DAI_DIR_TXRX));
}
