/* SPDX-License-Identifier: Apache-2.0 */

#define DT_DRV_COMPAT winbond_w958d8nby

#include <zephyr/device.h>
#include <zephyr/drivers/clock_control/stm32_clock_control.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/pinctrl.h>
#include <zephyr/kernel.h>
#include <stm32h7rsxx_hal_xspi.h>

#define W958D8NBY_ID0       0x0e86U
#define W958D8NBY_ID1       0x0001U
#define HYPERRAM_TIMEOUT_MS 100U

struct hyperram_config {
	XSPI_TypeDef *regs;
	struct stm32_pclken bus_clock;
	struct stm32_pclken kernel_clock;
	const struct pinctrl_dev_config *pins;
	struct gpio_dt_spec reset;
	uint32_t max_frequency;
};

static bool hyperram_read_id(XSPI_HandleTypeDef *xspi, unsigned int reg, uint16_t *id)
{
	const XSPI_HyperbusCmdTypeDef cmd = {
		.AddressSpace = HAL_XSPI_REGISTER_ADDRESS_SPACE,
		/* The device's register addresses are in 16-bit words. */
		.Address = reg * sizeof(*id),
		.AddressWidth = HAL_XSPI_ADDRESS_32_BITS,
		.DataLength = sizeof(*id),
		.DQSMode = HAL_XSPI_DQS_ENABLE,
		.DataMode = HAL_XSPI_DATA_8_LINES,
	};

	return HAL_XSPI_HyperbusCmd(xspi, &cmd, HYPERRAM_TIMEOUT_MS) == HAL_OK &&
	       HAL_XSPI_Receive(xspi, (uint8_t *)id, HYPERRAM_TIMEOUT_MS) == HAL_OK;
}

static int hyperram_init(const struct device *dev)
{
	const struct device *const clock = DEVICE_DT_GET(STM32_CLOCK_CONTROL_NODE);
	const struct hyperram_config *const cfg = dev->config;
	XSPI_HandleTypeDef xspi = {
		.Instance = cfg->regs,
		.Init = {
			.FifoThresholdByte = 4,
			.MemoryType = HAL_XSPI_MEMTYPE_HYPERBUS,
			.MemorySize = HAL_XSPI_SIZE_256MB,
			.MemorySelect = HAL_XSPI_CSSEL_NCS1,
			.ChipSelectHighTimeCycle = 2,
		},
	};
	const XSPI_HyperbusCfgTypeDef timing = {
		.RWRecoveryTimeCycle = 7,
		.AccessTimeCycle = 7,
		.WriteZeroLatency = HAL_XSPI_LATENCY_ON_WRITE,
		.LatencyMode = HAL_XSPI_FIXED_LATENCY,
	};
	const XSPI_HyperbusCmdTypeDef map_cmd = {
		.AddressSpace = HAL_XSPI_MEMORY_ADDRESS_SPACE,
		.AddressWidth = HAL_XSPI_ADDRESS_32_BITS,
		.DataLength = 1,
		.DQSMode = HAL_XSPI_DQS_ENABLE,
		.DataMode = HAL_XSPI_DATA_8_LINES,
	};
	const XSPI_MemoryMappedTypeDef mapped = {
		.TimeOutActivation = HAL_XSPI_TIMEOUT_COUNTER_DISABLE,
	};
	uint32_t rate;
	uint32_t divisor;
	uint16_t id0, id1;
	int ret;

	ret = pinctrl_apply_state(cfg->pins, PINCTRL_STATE_DEFAULT);
	if (ret < 0) {
		return ret;
	}

	if (clock_control_on(clock, (clock_control_subsys_t)&cfg->bus_clock) < 0 ||
	    clock_control_configure(clock, (clock_control_subsys_t)&cfg->kernel_clock, NULL) < 0 ||
	    clock_control_get_rate(clock, (clock_control_subsys_t)&cfg->kernel_clock, &rate) < 0) {
		return -EIO;
	}

	if (cfg->max_frequency == 0) {
		return -EINVAL;
	}
	divisor = DIV_ROUND_UP(rate, cfg->max_frequency);
	if (divisor == 0 || divisor > 256) {
		return -EINVAL;
	}
	xspi.Init.ClockPrescaler = divisor - 1;
	/* End long bursts after about 2 us to let the device refresh. */
	xspi.Init.Refresh = MAX(2U, rate / divisor / 500000U) - 1U;

	if (!gpio_is_ready_dt(&cfg->reset)) {
		return -ENODEV;
	}
	ret = gpio_pin_configure_dt(&cfg->reset, GPIO_OUTPUT_ACTIVE);
	if (ret < 0) {
		return ret;
	}
	k_busy_wait(1000);
	ret = gpio_pin_set_dt(&cfg->reset, 0);
	if (ret < 0) {
		return ret;
	}
	k_busy_wait(1000);

	if (HAL_XSPI_Init(&xspi) != HAL_OK ||
	    HAL_XSPI_HyperbusCfg(&xspi, &timing, HYPERRAM_TIMEOUT_MS) != HAL_OK) {
		return -EIO;
	}

	if (!hyperram_read_id(&xspi, 0, &id0) || !hyperram_read_id(&xspi, 1, &id1)) {
		return -EIO;
	}
	if (id0 != W958D8NBY_ID0 || id1 != W958D8NBY_ID1) {
		return -ENODEV;
	}

	if (HAL_XSPI_HyperbusCmd(&xspi, &map_cmd, HYPERRAM_TIMEOUT_MS) != HAL_OK ||
	    HAL_XSPI_MemoryMapped(&xspi, &mapped) != HAL_OK) {
		return -EIO;
	}

	return 0;
}

#define HYPERRAM_DEFINE(n)                                                                         \
	PINCTRL_DT_DEFINE(DT_INST_PARENT(n));                                                      \
	static const struct hyperram_config hyperram_config_##n = {                                \
		.regs = (XSPI_TypeDef *)DT_REG_ADDR(DT_INST_PARENT(n)),                            \
		.bus_clock = STM32_CLOCK_INFO(0, DT_INST_PARENT(n)),                               \
		.kernel_clock = STM32_CLOCK_INFO(1, DT_INST_PARENT(n)),                            \
		.pins = PINCTRL_DT_DEV_CONFIG_GET(DT_INST_PARENT(n)),                              \
		.reset = GPIO_DT_SPEC_INST_GET(n, reset_gpios),                                    \
		.max_frequency = DT_INST_PROP(n, max_frequency),                                   \
	};                                                                                         \
	DEVICE_DT_INST_DEFINE(n, hyperram_init, NULL, NULL, &hyperram_config_##n, POST_KERNEL,     \
			      CONFIG_MEMC_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(HYPERRAM_DEFINE)
