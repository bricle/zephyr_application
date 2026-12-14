# SPDX-License-Identifier: Apache-2.0

if(CONFIG_XIP AND CONFIG_STM32_APP_IN_EXT_FLASH AND CONFIG_MSPI_STM32_XSPI)
  dt_chosen(flash_ctrl PROPERTY "zephyr,flash-controller")
  dt_prop(flash_compat PATH ${flash_ctrl} PROPERTY compatible)
  if("st,nor" IN_LIST flash_compat)
    message(FATAL_ERROR "MSPI reinitializes the boot NOR. Use mspi_nor.overlay with the "
                        "internal flash target or an SRAM application.")
  endif()
endif()

if(CONFIG_ATK_DNH7RX_XIP_NOR_200MHZ)
  zephyr_library()
  zephyr_library_include_directories(${ZEPHYR_BASE}/drivers/flash)
  zephyr_library_sources(xip_nor.c)
  zephyr_code_relocate(FILES xip_nor.c LOCATION RAM_TEXT_RODATA NOKEEP)
  zephyr_link_libraries(-Wl,--wrap=HAL_XSPI_Command)
endif()
