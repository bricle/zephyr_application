# ATK-DNH7RX ES8388 录放测试

测试应用使用 48 kHz、双声道、32 位标准 I²S。SAI1 B 块提供 12.288 MHz MCLK 和共享的 BCLK、LRCK，
通过双声道 32 位字传输时 BCLK 为 3.072 MHz。SAI1 A 块接收 ADC 数据。两个方向各用一组非缓存 DMA 缓冲区。

默认双工模式使能 OUT1 耳机和 OUT2 扬声器，交替播放 1 秒 1 kHz 测试音和 1 秒静音。
板载差分 MIC 使用 12 dB PGA，左 ADC 的采样同时送到两个 I²S 声道，因此左右峰值相同。
串口使用 115200 8N1，每秒报告一次上一个周期的峰值和发送状态。

## 分项测试

在应用仓库根目录执行。每次只加载一个镜像，切换测试前将耳机从耳边移开。

```sh
west build -b atk_dnh7rx -d build-h7rx-mic apps/atk_dnh7rx_es8388 -- \
  -DCONFIG_ES8388_TEST_CAPTURE=y
west build -b atk_dnh7rx -d build-h7rx-speaker apps/atk_dnh7rx_es8388 -- \
  -DCONFIG_ES8388_TEST_PLAYBACK=y -DEXTRA_DTC_OVERLAY_FILE=speaker.overlay
west build -b atk_dnh7rx -d build-h7rx-phone apps/atk_dnh7rx_es8388 -- \
  -DCONFIG_ES8388_TEST_PLAYBACK=y -DEXTRA_DTC_OVERLAY_FILE=headphones.overlay
```

| 测试 | 启用的通路 | 验证方法 |
| --- | --- | --- |
| MIC | ADC，DAC 断电 | 静置、说话、拍手，再静置。观察峰值升高后回落。TX 只发送静音帧以维持时钟。 |
| 扬声器 | OUT2，ADC 断电 | 听底板喇叭响 1 秒、停 1 秒，数字音量为 −6 dB。 |
| PHONE | OUT1，ADC 断电 | 左、静音、右、静音，每段 1 秒，数字音量为 −12 dB。 |

录音开始的第一秒可能包含启动瞬态，等峰值稳定后再对比安静和发声时的读数。
如果耳机两边始终同时响，可用同频、等幅的同相和反相信号做对照。若同相音很弱、反相音清晰，
先检查 PHONE 插座和耳机插头的公共地是否导通。仅凭听感无法定位具体断点。

## 默认双工构建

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

开启 `CONFIG_AUDIO=y`、`CONFIG_AUDIO_CODEC=y` 和 `CONFIG_I2S=y`。STM32 SAI 驱动启动时会从堆分配
收发队列，本例使用 `CONFIG_HEAP_MEM_POOL_SIZE=512`。构建时通过
`EXTRA_DTC_OVERLAY_FILE` 引入板级 `overlays/es8388.overlay`。codec 从 `codec0` 取得，
SAI 设备从 `i2s-tx` 和 `i2s-rx` 取得。驱动使用 `audio_codec_configure()` 配置录音、播放或双工，
codec 的 I²S 配置应使用 `I2S_OPT_BIT_CLK_TARGET | I2S_OPT_FRAME_CLK_TARGET`，并给出标称 MCLK。
即使只需要录音，也要让 B 块持续输出时钟与静音数据。

本板实测在配置 SAI1 B 后访问 ES8388 可能发生 I²C 错误，即使设置 BCLK 门控也会出现。
本例在配置 B 块之前完成 `audio_codec_configure()`、音量设置和 `audio_codec_start()`，
然后预填静音帧，按需启动 RX，最后启动 TX。运行时调音和停止时静音仍需确认 I²C 操作成功。
输入和输出的数字音量均为 −96 至 0 dB，可按左右声道设置。每个方向各有一个双声道静音开关。
`audio_codec_set_property()` 保存设置，下一次 `audio_codec_start()` 或对运行通路调用
`audio_codec_apply_properties()` 时生效。

## I²C 仿真

```sh
west twister -p native_sim/native/64 -T tests/drivers/es8388
```
