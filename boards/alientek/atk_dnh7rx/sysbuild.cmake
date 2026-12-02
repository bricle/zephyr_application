# SPDX-License-Identifier: Apache-2.0

if(SB_CONFIG_BOARD_ATK_DNH7RX_STM32H7R7XX_EXT_FLASH_APP AND SB_CONFIG_BOOTLOADER_MCUBOOT)
  list(PREPEND mcuboot_EXTRA_DTC_OVERLAY_FILE "${CMAKE_CURRENT_LIST_DIR}/mcuboot.overlay")
  list(REMOVE_DUPLICATES mcuboot_EXTRA_DTC_OVERLAY_FILE)
  set(mcuboot_EXTRA_DTC_OVERLAY_FILE "${mcuboot_EXTRA_DTC_OVERLAY_FILE}" CACHE STRING
      "Additional MCUboot devicetree overlays" FORCE)

  list(PREPEND mcuboot_EXTRA_CONF_FILE "${CMAKE_CURRENT_LIST_DIR}/mcuboot.conf")
  list(REMOVE_DUPLICATES mcuboot_EXTRA_CONF_FILE)
  set(mcuboot_EXTRA_CONF_FILE "${mcuboot_EXTRA_CONF_FILE}" CACHE STRING
      "Additional MCUboot Kconfig fragments" FORCE)

  if(SB_CONFIG_MCUBOOT_MODE_SINGLE_APP)
    # The single-slot image uses zero bytes of update footer.
    set_property(TARGET mcuboot PROPERTY MCUBOOT_FOOTER_UPDATE_IMAGES "")
  endif()
endif()
