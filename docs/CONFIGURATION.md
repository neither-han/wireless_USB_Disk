# MINI 硬件与 Classic Menuconfig Terminal

## 板卡

目标为 ESP32-S3-MINI-1-MCN8，8 MB Flash，CPU 240 MHz，默认不使用 PSRAM。串口用于调试和烧录，USB OTG 用于 MSC，两条连接独立。LED 默认高电平点亮。

| 信号 | GPIO |
|---|---:|
| USB D−、D+ | 19、20 |
| SDMMC CLK、CMD | 36、35 |
| SDMMC DAT0、DAT1、DAT2、DAT3 | 37、38、33、34 |
| 存储、网络 LED | 1、2 |

SD 卡使用 3.3 V，按板卡设计配置 CMD 和数据线的上拉。默认为四线 40 MHz，初始化失败可退回 20 MHz。只访问第一个支持的 FAT16/32 卷，逻辑扇区为 512 字节。更换模组前先核对 Flash、PSRAM、USB 及启动绑带管脚。

## 菜单

从 VS Code 的 Classic Menuconfig Terminal 打开根工程。按 / 搜索下列符号即可定位。用 S 保存后退出，再执行 idf.py build 和 python tools/verify_build.py build。sdkconfig 是当前配置，sdkconfig.defaults 在初始化时提供默认值。旧构建目录下的 sdkconfig 不再使用。

| 菜单或符号 | 用途 |
|---|---|
| NH Wireless USB Disk → MINI hardware | 六根 SDMMC 引脚、四线/单线、40 MHz 优先、两颗 LED 及极性 |
| NH Wireless USB Disk → USB MSC | NH_DOUBLE 切换双缓冲，NH_USB_IDLE_MS 控制空闲判定，默认 3000 ms |
| TINYUSB_MSC_BUFSIZE | TinyUSB 原生 MSC FIFO size，每块 8192 字节，取 512 的整数倍，S3 最大 8192 |
| TINYUSB_TASK_PRIORITY、TINYUSB_TASK_AFFINITY | USB 任务优先级和核心。USB DMA 与同步 SD 回调重叠，无额外 USB 写回任务 |
| NH_CHUNK_KB、NH_PIPELINE | 下载块大小和预取 |
| NH_UPLOAD_KB、NH_UPLOAD_COUNT | 网页上传环形队列每块大小和数量 |
| NH_DMA_KB | 限制 FatFs 单次提交给 SDMMC 的块大小，单位 KiB |
| NH_TIMEOUT、NH_READBACK | 接收及会话无进展的超时秒数、可选落盘回读复核 |
| NH_STATS | 串口耗时和 GET /api/stats 统计，32 位累计值可能回绕 |
| NH_USE_PSRAM、NH_RAM_RESERVE、NH_FALLBACK | 文件缓冲池的内存来源、预留内部堆空间、允许尝试同容量内部内存 |

## 后续换用 2 MB Quad PSRAM

1. 在 Component config 下搜索 SPIRAM，按实际器件启用 PSRAM、Quad 模式、合适频率以及分配器支持。原 MINI 请不要启用。
2. 在 File transfers 中启用 NH_USE_PSRAM，建议先试下载 64 KiB、上传 64 KiB × 8、SDMMC 16 KiB。USB 始终使用内部 DMA RAM。勾选 NH_FALLBACK 只能尝试同容量回退，空间不足时关闭网页服务并保留 USB。
3. 确认引脚未被新模组占用。编译验证脚本会检查重复和部分保留引脚。编译后需重新烧录，观察 PSRAM、SDMMC 宽度、时钟和 STA 日志。PSRAM 版本尚需实物验证。

上传和下载在网页端串行执行，文件池取上传总容量与下载所需容量的较大值。默认无 PSRAM 时两者共享 32 KiB。设备在确认 USB 存储命令结束后逻辑断开，重新挂载 FatFs 并检查卷状态。串口记录最大 SD 写入延迟。诊断接口 write_us 和 read_us 统计 MSC 回调中块访问的累计时间，包含锁等待，不能直接当成裸卡速度。
