# SPDX-License-Identifier: Apache-2.0

if(CONFIG_ATK_DNH7RX_XIP_NOR_200MHZ)
  zephyr_library()
  zephyr_library_include_directories(${ZEPHYR_BASE}/drivers/flash)
  zephyr_library_sources(xip_nor.c)
  zephyr_code_relocate(FILES xip_nor.c LOCATION RAM_TEXT_RODATA NOKEEP)
  zephyr_link_libraries(-Wl,--wrap=HAL_XSPI_Command)
endif()
