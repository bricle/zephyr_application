# ATK-DNH7RX ES8388 录放测试

测试应用使用 48 kHz、双声道、32 位标准 I²S。SAI1 B 块提供 12.288 MHz MCLK 和共享的 BCLK、LRCK，
通过双声道 32 位字传输时 BCLK 为 3.072 MHz。SAI1 A 块接收 ADC 数据。两个方向各用一组非缓存 DMA 缓冲区。

板级 overlay 将板载差分 MIC 接到 ADC，设置 12 dB PGA，并使能 OUT1 耳机和 OUT2 扬声器通路。
串口以 115200 8N1 每秒打印左右录音峰值。应用交替输出 1 kHz 测试音和静音帧，静音期间也保持录音时钟。

## 构建

```sh
west build -b atk_dnh7rx -d build-h7rx-audio apps/atk_dnh7rx_es8388
west build --sysbuild -b atk_dnh7rx/stm32h7r7xx/ext_flash_app -d build-h7rx-audio-xip \
  apps/atk_dnh7rx_es8388
```

片内固件和外部 Flash 固件的烧录流程见 [板卡说明](../../boards/alientek/atk_dnh7rx/README.md)。
外部 Flash 应用镜像位于 `build-h7rx-audio-xip/atk_dnh7rx_es8388/zephyr/zephyr.signed.bin`。
上板后，先听耳机和扬声器是否按周期输出测试音，再在静音段对 MIC 发声，观察串口峰值是否随声音变化。
要验证立体声 LINE_IN，可给构建附加一个应用 overlay，切换输入并将模拟增益设为 0 dB。

```dts
&es8388 {
	everest,adc-input = "line2";
	everest,adc-pga-gain-db = <0>;
};
```

## 在其他应用中复用

开启 `CONFIG_AUDIO=y`、`CONFIG_AUDIO_CODEC=y` 和 `CONFIG_I2S=y`，并在构建时通过
`EXTRA_DTC_OVERLAY_FILE` 引入板级 `overlays/es8388.overlay`。codec 从 `codec0` 取得，
SAI 设备从 `i2s-tx` 和 `i2s-rx` 取得。驱动使用 `audio_codec_configure()` 配置录音、播放或双工，
codec 的 I²S 配置应使用 `I2S_OPT_BIT_CLK_TARGET | I2S_OPT_FRAME_CLK_TARGET`，并给出标称 MCLK。
即使只需要录音，也要让 B 块持续输出时钟与静音数据。

配置成功后，待 I²S 传输启动再调用 `audio_codec_start()`，停止 I²S 前调用 `audio_codec_stop()`。
输入和输出的数字音量均为 −96 至 0 dB，可按左右声道设置。每个方向各有一个双声道静音开关。
`audio_codec_set_property()` 保存设置，下一次 `audio_codec_start()` 或对运行通路调用
`audio_codec_apply_properties()` 时生效。

## I²C 仿真

```sh
west twister -p native_sim/native/64 -T tests/drivers/es8388
```
