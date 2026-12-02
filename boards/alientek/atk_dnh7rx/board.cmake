# SPDX-License-Identifier: Apache-2.0

# The core board's SWD header has no NRST pin.
board_runner_args(stm32cubeprogrammer "--port=swd" "--reset-mode=sw")
include(${ZEPHYR_BASE}/boards/common/stm32cubeprogrammer.board.cmake)

board_runner_args(jlink "--device=STM32H7R7L8" "--speed=4000")
include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
