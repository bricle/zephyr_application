# 正点原子 STM32H7RX 开发板

板级目标 `atk_dnh7rx` 对应 ATK-DNH7RX 底板和高配 `ATK-CNH7R7BBI` 核心板。
MCU 为 `STM32H7R7L8H6H`，使用 24 MHz HSE、32.768 kHz LSE 和内部 SMPS 供电，应用主频为 600 MHz。
硬件配置参照 ATK-CNH7RX V1.0、ATK-DNH7RX V1.0 原理图与 STM32H7R7 开发指南 V1.1。[正点原子资料下载](https://www.openedv.com/docs/boards/stm32/zdyz_stm32h7rx.html)

| 板级目标 | 代码位置 | 用途 |
| --- | --- | --- |
| `atk_dnh7rx` | 片内 Flash `0x08000000`，64 KiB | 首次点灯、串口及小型固件 |
| `atk_dnh7rx/stm32h7r7xx/ext_flash_app` | MCUboot 在片内 Flash，应用在 XSPI1 NOR `0x90000000` | 较大的应用，支持 XIP |

外部 NOR 为 32 MiB MX25UM25645G。前 8 MiB 是 MCUboot 应用槽，后 24 MiB 是 `storage` 分区。
两个目标均以片内 456 KiB AXI SRAM 作为 Zephyr 主 RAM。

| XIP 启动阶段 | CPU | XSPI1 NOR | XSPI2 HyperRAM |
| --- | ---: | ---: | ---: |
| 片内 MCUboot | 300 MHz（VOS1） | 25 MHz | 未初始化 |
| 外部 Flash 应用 | 600 MHz（VOS0） | 200 MHz | 200 MHz |

应用接管时先沿用 MCUboot 的映射时序，NOR 随 HCLK 升到 50 MHz。片内 SRAM 中的初始化代码
随后将 NOR 切到 200 MHz，并用应用镜像开头的数据核对读回结果。校验失败时恢复 50 MHz。
可通过 `CONFIG_ATK_DNH7RX_XIP_NOR_200MHZ=n` 让 XIP 应用一直使用 50 MHz NOR。

## 构建和烧录片内固件

在 `zephyr_application` 中运行以下命令。连接外置 ST-LINK 到 SWD，P6 短接 2–3，使 BOOT0 为低电平。
`USB_UART` 通过 P12 跳线接入 USART1，串口参数为 115200 8N1。Blinky 使用底板绿色 DS1。

```sh
west build -b atk_dnh7rx -d build-h7rx-blinky ../zephyr/samples/basic/blinky
west flash -d build-h7rx-blinky
```

### 在片内运行时用 MSPI 访问外部 NOR

以下配置让片内应用通过 Zephyr 的 STM32 MSPI 控制器和通用 NOR 驱动访问 XSPI1。
MX25UM25645G 使用八线 DTR，时钟为 HCLK / 6（50 MHz）。XSPI2 的 W958D8NBY 使用板级 HyperRAM 驱动。

```sh
west build -b atk_dnh7rx -d build-h7rx-mspi app -- \
  -DEXTRA_DTC_OVERLAY_FILE="$PWD/boards/alientek/atk_dnh7rx/overlays/mspi_nor.overlay" \
  -DCONFIG_FLASH=y -DCONFIG_MSPI_MEMMAP=y
```

应用通过 `DEVICE_DT_GET(DT_NODELABEL(ext_flash_ctrl))` 获取 Flash 设备，确认就绪后再读写。
MSPI 初始化会重配 XSPI1，擦写会暂停映射，因此从这片 NOR 取指的 `ext_flash_app` 使用原有 XSPI 驱动。

在 Zephyr `4af97cb372c` 上，片内 SRAM 测试程序以 600 MHz 运行，连续读 1 MiB，取三轮中位数。
50 MHz 时直接读映射区为 95.36 MiB/s，每次调用 `flash_read()` 读 64 KiB 为 36.70 MiB/s。
测试程序另行确认 20 个等待周期，暂停映射并切到 PLL2_T / 2（200 MHz），重新映射后校验镜像头部。
此时两项结果分别为 261.44 和 48.04 MiB/s。该版本的 [STM32 MSPI 驱动](https://github.com/zephyrproject-rtos/zephyr/blob/4af97cb372c26535b50f866b96dfa23fb897035f/drivers/mspi/mspi_stm32_xspi.c#L1043)
在每次映射读取后休眠 1 ms。

## 构建和烧录外部 Flash 固件

以下命令构建仓库自带的 `app` 和 MCUboot，并通过 SWD 将 MCUboot 烧到片内 Flash。
串口上传使用 MCUboot 单应用槽的开发配置，镜像采用无密钥的 MCUboot 格式。

```sh
west build --sysbuild -b atk_dnh7rx/stm32h7r7xx/ext_flash_app -d build-h7rx-xip app
west flash -d build-h7rx-xip --domain mcuboot
```

按住底板 `KEY0`，按一下 `RESET`，保持 `KEY0` 约 1 秒后松开。关闭占用 `USB_UART` 的串口终端，
将下方的 `/dev/ttyUSB0` 换成实际 CH340 串口，再通过 MCUmgr 上传应用。[MCUboot 串口恢复与工具安装](https://docs.mcuboot.com/serial_recovery.html)

```sh
mcumgr conn add h7rx type=serial connstring='dev=/dev/ttyUSB0,baud=115200'
mcumgr -c h7rx image upload build-h7rx-xip/app/zephyr/zephyr.signed.bin
mcumgr -c h7rx reset
```

重新打开串口终端可以查看 `app` 的启动输出。按 `KEY1` 可以启动或改变绿色 DS1 的闪烁周期。

## 已配置的板载资源

| 资源 | 接线或设备树入口 |
| --- | --- |
| USART1 / CH340C | PB14 TX、PB15 RX，底板 P12 |
| 用户 LED | `led0` 为底板 DS1 / PC0，`led1` 为核心板 DS0 / PD14，均低电平有效。P5 的 VREF 跳帽会关闭核心板 DS0 |
| 按键 | `sw0`–`sw2` 为 PE9、PE8、PE7，低电平有效。`sw3` 为 PC13，高电平有效 |
| RTC、IWDG | 片上外设，RTC 使用 LSE |
| I²C2 | PF1 SCL、PF0 SDA，AT24C02 地址 `0x50` |
| 以太网 | YT8512C，RMII，PHY 地址 0，驱动通过 MDIO 软复位 |
| CAN | FDCAN1，PD0 RX、PD1 TX，将 P10 跳线接到 CAN 收发器 |
| 存储卡 | 底板 microSD 使用 SDMMC1，磁盘名 `SD`。核心板 16 Gbit SD NAND 使用 SPI5，磁盘名 `SDNAND` |
| HyperRAM | 32 MiB W958D8NBY，片内固件启用后为 50 MHz，XIP 应用默认启用且为 200 MHz，映射地址 `0x70000000`，链接区域 `HYPERRAM` |

应用启用 `CONFIG_MEMC=y` 后可通过 `DEVICE_DT_GET(DT_NODELABEL(memc))` 检查 HyperRAM 是否就绪，
再访问映射区域。可以用 Zephyr 的读写测试构建验证镜像。

```sh
west build --sysbuild -b atk_dnh7rx/stm32h7r7xx/ext_flash_app -d build-h7rx-ram \
  ../zephyr/tests/drivers/memc/ram -- \
  -DEXTRA_DTC_OVERLAY_FILE="$PWD/boards/alientek/atk_dnh7rx/overlays/hyperram_test.overlay"
```

## ES8388 音频

音频应用可启用 `overlays/es8388.overlay`。底板 ES8388 通过 I²C2 地址 `0x10` 配置，
SAI1 B 块用 PF7、PF8、PF9 输出 MCLK、BCLK、LRCK，PF6 输出播放数据。
SAI1 A 块用 PE6 接收录音数据，并与 B 块同步。
构建及录放验证方法见 [ES8388 测试应用](../../../apps/atk_dnh7rx_es8388/README.md)。
