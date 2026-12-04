/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <soc.h>
#include <stm32h7rsxx_hal_xspi.h>
#include <zephyr/device.h>
#include <zephyr/devicetree/mapped-partition.h>
#include <zephyr/drivers/clock_control/stm32_clock_control.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>

#include "spi_nor.h"

LOG_MODULE_REGISTER(atk_dnh7rx_xip, CONFIG_FLASH_LOG_LEVEL);

#define NOR_CLOCK_HZ       200000000U
#define NOR_INPUT_HZ       (NOR_CLOCK_HZ * 2U)
#define NOR_FAST_DUMMY     20U
#define NOR_FAST_DUMMY_CFG 0U
#define NOR_DUMMY_CFG_MASK GENMASK(2, 0)
#define NOR_TIMEOUT_MS     100U
#define NOR_PROBE_BASE     DT_MAPPED_PARTITION_ADDR(DT_NODELABEL(slot0_partition))
#define NOR_PROBE_SIZE     4096U

BUILD_ASSERT(NOR_PROBE_BASE >= DT_REG_ADDR(DT_NODELABEL(ext_flash)) &&
	     NOR_PROBE_BASE + NOR_PROBE_SIZE <= DT_REG_ADDR(DT_NODELABEL(ext_flash)) +
						DT_REG_SIZE(DT_NODELABEL(ext_flash)));

#define OCTAL_DTR_INSTRUCTION(opcode) \
	.Instruction = (opcode), \
	.InstructionMode = HAL_XSPI_INSTRUCTION_8_LINES, \
	.InstructionWidth = HAL_XSPI_INSTRUCTION_16_BITS, \
	.InstructionDTRMode = HAL_XSPI_INSTRUCTION_DTR_ENABLE

#define OCTAL_DTR_DATA \
	.AddressMode = HAL_XSPI_ADDRESS_8_LINES, \
	.AddressWidth = HAL_XSPI_ADDRESS_32_BITS, \
	.AddressDTRMode = HAL_XSPI_ADDRESS_DTR_ENABLE, \
	.DataMode = HAL_XSPI_DATA_8_LINES, \
	.DataDTRMode = HAL_XSPI_DATA_DTR_ENABLE

static bool nor_at_200mhz;

HAL_StatusTypeDef __real_HAL_XSPI_Command(XSPI_HandleTypeDef *xspi,
					 const XSPI_RegularCmdTypeDef *cmd, uint32_t timeout);

HAL_StatusTypeDef __wrap_HAL_XSPI_Command(XSPI_HandleTypeDef *xspi,
					 const XSPI_RegularCmdTypeDef *cmd, uint32_t timeout)
{
	HAL_StatusTypeDef status = __real_HAL_XSPI_Command(xspi, cmd, timeout);

	/* The flash driver rebuilds the read template after programming and erasing. */
	if (status == HAL_OK && nor_at_200mhz && xspi->Instance == XSPI1 &&
	    cmd->OperationType == HAL_XSPI_OPTYPE_READ_CFG &&
	    cmd->Instruction == SPI_NOR_OCMD_DTR_RD) {
		MODIFY_REG(XSPI1->TCR, XSPI_TCR_DCYC, NOR_FAST_DUMMY);
	}
	return status;
}

static int nor_set_dummy_cycles(XSPI_HandleTypeDef *xspi, uint8_t cycles)
{
	static const XSPI_RegularCmdTypeDef read_config = {
		OCTAL_DTR_INSTRUCTION(SPI_NOR_OCMD_RD_CFGREG2),
		OCTAL_DTR_DATA,
		.Address = SPI_NOR_REG2_ADDR3,
		.DataLength = 2,
		.DummyCycles = SPI_NOR_DUMMY_REG_OCTAL_DTR,
		.DQSMode = HAL_XSPI_DQS_ENABLE,
	};
	static const XSPI_RegularCmdTypeDef write_enable = {
		OCTAL_DTR_INSTRUCTION(SPI_NOR_OCMD_WREN),
	};
	static const XSPI_RegularCmdTypeDef write_config = {
		OCTAL_DTR_INSTRUCTION(SPI_NOR_OCMD_WR_CFGREG2),
		OCTAL_DTR_DATA,
		.Address = SPI_NOR_REG2_ADDR3,
		.DataLength = 2,
	};
	uint8_t data[2];

	if (__real_HAL_XSPI_Command(xspi, &read_config, NOR_TIMEOUT_MS) != HAL_OK ||
	    HAL_XSPI_Receive(xspi, data, NOR_TIMEOUT_MS) != HAL_OK || data[0] != data[1] ||
	    (data[0] & ~NOR_DUMMY_CFG_MASK) != 0U) {
		return -EIO;
	}
	if (data[0] == cycles) {
		return 0;
	}

	data[0] = cycles;
	data[1] = cycles;
	if (__real_HAL_XSPI_Command(xspi, &write_enable, NOR_TIMEOUT_MS) != HAL_OK ||
	    __real_HAL_XSPI_Command(xspi, &write_config, NOR_TIMEOUT_MS) != HAL_OK ||
	    HAL_XSPI_Transmit(xspi, data, NOR_TIMEOUT_MS) != HAL_OK) {
		return -EIO;
	}
	/* Wait for the volatile CR2 latency setting to take effect. */
	uint32_t start = DWT->CYCCNT;

	while (DWT->CYCCNT - start < CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC / 100000U) {
	}
	if (__real_HAL_XSPI_Command(xspi, &read_config, NOR_TIMEOUT_MS) != HAL_OK ||
	    HAL_XSPI_Receive(xspi, data, NOR_TIMEOUT_MS) != HAL_OK || data[0] != cycles ||
	    data[1] != cycles) {
		return -EIO;
	}
	return 0;
}

static int nor_memory_map(XSPI_HandleTypeDef *xspi, uint32_t dummy)
{
	static const XSPI_RegularCmdTypeDef read = {
		OCTAL_DTR_INSTRUCTION(SPI_NOR_OCMD_DTR_RD),
		OCTAL_DTR_DATA,
		.OperationType = HAL_XSPI_OPTYPE_READ_CFG,
		.DQSMode = HAL_XSPI_DQS_ENABLE,
	};
	static const XSPI_RegularCmdTypeDef program = {
		OCTAL_DTR_INSTRUCTION(SPI_NOR_OCMD_PAGE_PRG),
		OCTAL_DTR_DATA,
		.OperationType = HAL_XSPI_OPTYPE_WRITE_CFG,
	};
	static const XSPI_MemoryMappedTypeDef mapped = {
		.TimeOutActivation = HAL_XSPI_TIMEOUT_COUNTER_DISABLE,
	};

	if (__real_HAL_XSPI_Command(xspi, &read, NOR_TIMEOUT_MS) != HAL_OK ||
	    __real_HAL_XSPI_Command(xspi, &program, NOR_TIMEOUT_MS) != HAL_OK) {
		return -EIO;
	}
	MODIFY_REG(XSPI1->TCR, XSPI_TCR_DCYC, dummy);
	return HAL_XSPI_MemoryMapped(xspi, &mapped) == HAL_OK ? 0 : -EIO;
}

static uint32_t nor_probe(void)
{
	const volatile uint32_t *data = (const volatile uint32_t *)NOR_PROBE_BASE;
	uint32_t hash = 2166136261U;

	if (IS_ENABLED(CONFIG_DCACHE)) {
		SCB_InvalidateDCache_by_Addr((void *)NOR_PROBE_BASE, NOR_PROBE_SIZE);
	}
	for (size_t i = 0; i < NOR_PROBE_SIZE / sizeof(*data); ++i) {
		hash = (hash ^ data[i]) * 16777619U;
	}
	return hash;
}

static int nor_retime(void)
{
	const uint32_t original_prescaler = XSPI1->DCR2 & XSPI_DCR2_PRESCALER_Msk;
	const uint32_t original_source = RCC->CCIPR1 & RCC_CCIPR1_XSPI1SEL;
	XSPI_HandleTypeDef xspi = {
		.Instance = XSPI1,
		.State = HAL_XSPI_STATE_BUSY_MEM_MAPPED,
		.Timeout = NOR_TIMEOUT_MS,
	};
	const uint32_t key = __get_PRIMASK();

	__disable_irq();
	const uint32_t expected = nor_probe();

	if (HAL_XSPI_Abort(&xspi) == HAL_OK &&
	    nor_set_dummy_cycles(&xspi, NOR_FAST_DUMMY_CFG) == 0 &&
	    HAL_XSPI_SetClockPrescaler(&xspi, 1) == HAL_OK) {
		MODIFY_REG(RCC->CCIPR1, RCC_CCIPR1_XSPI1SEL, RCC_CCIPR1_XSPI1SEL_1);
		__DSB();
		if (nor_memory_map(&xspi, NOR_FAST_DUMMY) == 0 && nor_probe() == expected) {
			nor_at_200mhz = true;
			__set_PRIMASK(key);
			return 0;
		}
	}

	/* Restore the verified boot mapping before returning to XIP code. */
	if (HAL_XSPI_Abort(&xspi) != HAL_OK ||
	    HAL_XSPI_SetClockPrescaler(&xspi, original_prescaler) != HAL_OK) {
		NVIC_SystemReset();
	}
	MODIFY_REG(RCC->CCIPR1, RCC_CCIPR1_XSPI1SEL, original_source);
	__DSB();
	if (nor_set_dummy_cycles(&xspi, SPI_NOR_CR2_DUMMY_CYCLES_66MHZ) != 0 ||
	    nor_memory_map(&xspi, SPI_NOR_DUMMY_RD_OCTAL_DTR) != 0 || nor_probe() != expected) {
		NVIC_SystemReset();
	}
	__set_PRIMASK(key);
	return -EIO;
}

static int atk_dnh7rx_xip_nor_init(void)
{
	static const struct stm32_pclken pll2_t = {.bus = STM32_SRC_PLL2_T};
	const struct device *const clock = DEVICE_DT_GET(STM32_CLOCK_CONTROL_NODE);
	uint32_t rate;

	if (clock_control_get_rate(clock, (clock_control_subsys_t)&pll2_t, &rate) != 0 ||
	    rate != NOR_INPUT_HZ || (DWT->CTRL & DWT_CTRL_CYCCNTENA_Msk) == 0U ||
	    (XSPI1->CR & XSPI_CR_FMODE) != XSPI_CR_FMODE ||
	    (XSPI1->TCR & XSPI_TCR_DCYC) != SPI_NOR_DUMMY_RD_OCTAL_DTR) {
		LOG_WRN("Keeping the bootloader NOR timing");
		return 0;
	}

	if (nor_retime() == 0) {
		LOG_INF("NOR XIP clock at 200 MHz");
	} else {
		LOG_WRN("NOR read check failed at 200 MHz. Restored bootloader timing.");
	}
	return 0;
}

SYS_INIT(atk_dnh7rx_xip_nor_init, PRE_KERNEL_2, 0);
