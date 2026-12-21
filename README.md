# wireless_USB · NH 无线 U 盘 R03

独立 ESP-IDF 工程，目标为 ESP32-S3。已在 ESP32-S3-N16R8 上通过 COM5 升级并验证 AP 和 STA。实测范围和离线结果见 [R03 验证记录](reports/R03/RESULTS.md)。

## 首次使用

1. 确认硬件。使用 S3 原生 USB OTG 的 D− GPIO19、D+ GPIO20，串口日志用 UART0，115200。默认 SDMMC 1 位、20 MHz，CLK GPIO39、CMD GPIO38、DAT0 GPIO40。核对板级开关、供电、外部上拉和卡座接线。按实际 PCB 用 menuconfig 的 NH wireless disk 修改。未配置热插拔、写保护引脚或特殊板级供电切换。
2. 先检查空白专用测试卡的已有布局。禁止在有数据的卡上尝试分区、格式化或调整大小。下面的布局要求仅描述兼容条件。部署前单独备份用户数据。
3. 将 [WIFI.TXT 模板](examples/WIFI.TXT) 放在公开卷根目录。模板默认开放热点，附近的人可直接连接并下载共享文件。建议在可信环境下设置密码。电脑经 USB 能读取明文，两个网页均不列出配置文件。请勿将配置另存为普通共享文件。
4. 如已有确认可供本项目独占的第二卷，将 [NHSTAGE.ID](examples/NHSTAGE.ID) 复制到该卷根目录。文件严格为 14 个 ASCII 字节 `NH-R02-STAGE-1`，没有 BOM 或换行。这是允许固件使用整块暂存卷的标记。不要在已有用户文件的分区放置标记。
5. 冷启动后，连 AP 访问配置的 IPv4 地址，默认 `http://192.168.4.1/`。STA 获取 IP 后，局域网访问 `http://实际地址:8080/`。AP 设置页可查看实际 STA 地址。两侧共享普通文件，局域网文件服务没有登录。请只在隔离、可信测试网中使用。
6. 仪器保存完成后，浏览器点“刷新”。检测到 USB 写入后会先显示“检查写入中”，打开页面或手动刷新时最多自动复查一次。仍在写入时稍后重试。下载流程不要求弹出、拔盘、复位或重枚举。浏览器下载中如果 USB 写入，可能出现网络错误，丢弃未完成的下载，保存完成后重新刷新。

## 构建

目标文件夹现有 VS Code 选择为 ESP-IDF v6.1.1，普通 PowerShell 默认 IDF_PATH 可能指向 5.5.3。先用 VS Code 打开本目录并启动 6.1.1 的 ESP-IDF 终端。保留本目录的 .vscode。工程离线包含 USB 组件，没有指向旧工程的构建依赖。

```powershell
Set-Location 'E:\VScode_project\ESP_Project\wireless_USB'
python "$env:IDF_PATH/tools/idf.py" --version
.\tools\build.ps1 default
.\tools\build.ps1 n16
.\tools\build.ps1 mini
python tools/verify_build.py
```

受 PowerShell 脚本策略限制时可直接用以下等效命令。以下操作只构建和检查，不会烧录。

```powershell
python "$env:IDF_PATH/tools/idf.py" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.base.defaults" build
python "$env:IDF_PATH/tools/idf.py" -B build-n16 -D "SDKCONFIG=$PWD/build-n16/sdkconfig" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.n16.defaults" build
python "$env:IDF_PATH/tools/idf.py" -B build-mini -D "SDKCONFIG=$PWD/build-mini/sdkconfig" -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.mini.defaults" build
python tools/verify_build.py
```

| 目录 | Flash | 用途 |
|---|---:|---|
| build | 4 MB | 初始兼容构建 |
| build-n16 | 16 MB | ESP32-S3-N16R8 验证板，关闭 PSRAM |
| build-mini | 8 MB | 无 PSRAM 的 MINI 暂定配置，完整料号待确认 |

三套均为 ESP32-S3、DIO、80 MHz、单应用大分区。每个构建目录包含独立的 `flasher_args.json`、`wireless_USB.bin`、bootloader、分区表和 ELF。首次部署需要匹配的完整镜像组。不要只把应用镜像写到地址 0。本次对已核对分区表的 N16R8 仅升级了应用分区。

本地依赖来自乐鑫组件缓存。`components/tinyusb` 为 espressif/tinyusb 0.21.0~6 的 src 与 lib/networking，`components/esp_tinyusb` 为 espressif/esp_tinyusb 1.7.6~2。保留两份 LICENSE。两者在本项目用本地 CMake 依赖关联。移除了旧版自动挂载模块的构建项，其旧 VFS API 不兼容 IDF 6.1.1，且会与自定义 MSC 回调冲突。不要启用该存储模块。USB 默认 VID/PID 仅供开发验证，量产前需复核。

## 配网和恢复

- GPIO1 高电平表示 AP 已启动，GPIO2 高电平表示 STA 已获取可用 IPv4。STA 断线或网段冲突时 GPIO2 熄灭。GPIO1、GPIO2 不可复用为 SD 引脚。
- 正常启动优先读取根目录 `/WIFI.TXT`，兼容 `/NHCFG/WIFI.TXT`。已选主文件损坏时尝试同目录 `WIFI.BAK`，根目录无有效副本时还会检查旧目录主文件。缺卡或无可用配置时回到固件默认值，已有 NVS 网络参数不会替代卡内配置。原始错误文件保留。
- 缺卡默认 SSID 为 `NH-` 加 12 位大写十六进制设备 ID，密码就是去掉 `NH-` 的这 12 位，无需计算。知道 SSID 的人也能推知该密码。使用有效 TXT 时，`[ap]` 的 `password=` 为空或省略即开放热点。
- 固件使用 APSTA 模式。未填写 STA 时不关联。路由器掉线不改写 TXT，重试间隔上限 32 秒。网段冲突时中止 STA，保留 AP。仅使用 IPv4，禁用路由转发和 NAPT。
- 管理密钥用于授权网络设置，独立于热点密码。首次构建生成的 `.local/seed` 必须留在构建机并妥善备份。在构建当前固件的电脑上连接 USB，打开本工程根目录下的本地 PowerShell 交互窗口，执行下列命令显示本机管理密钥。不要转发、截图或记录输出。若多台设备并存，可在命令末尾加 `-DeviceId` 和 12 位 USB 序列号。重新解压源码且没有原 seed 时生成的密钥与现有固件不同。

```powershell
& ([scriptblock]::Create((Get-Content .\tools\admin_key.ps1 -Raw)))
```

- 开发板未启用安全启动或 Flash 加密。构建缓存、程序镜像、卡内配置、备份及 NVS 均可能包含敏感信息，不可公开分发。
- UTF-8 文本兼容 BOM、CRLF 和 LF，最大 1024 字节。首个等号之后原样保留。SSID 按 UTF-8 最多 32 字节。加密热点使用 8～63 位可打印 ASCII 密码，未开放无密码 STA。STA 名称与密码都为空、模式 dhcp 表示不连接。静态模式使用 `mode=static`，填写 ip、netmask、gateway，网关要与 STA 同网段。两个接口不能重叠。DHCP 模式下三个地址值留空。AP 地址必须是有效主机地址，子网至少有 16 个地址。
- AP 的“网络设置”显示当前生效的 SSID、连接状态和地址。密码输入框始终为空，已保存的密码留空沿用。取消“开放热点”时，原热点无密码则必须输入新密码。更换路由器时也应填新密码，清空 STA 名称会停用连接并清空其密码。
- 输入管理密钥并点击唯一的“同步设置”。仅 AP 允许提交，校验同源 Origin、Host 与 5 分钟的一次性令牌。再次加载设置页会更换令牌。HTTP 明文传输，仅在可信环境使用。网页没有删除、覆盖、改名或断开 MSC 的接口。
- 单卷卡将设置变更按卡 CID 和配置路径排入 NVS，双卷卡使用私有卷的 `NETWORK.REQ`。单卷提交未变化的有效配置会立即提示已一致。排队不影响当前连接，等待下次正常断电再上电，在公开卷状态正常、USB 尚未接管时落盘。请在主机写入结束后再断电。软重启或脏卷会保留待处理状态。下载仪器文件无须重启。
- 如果电脑也改过配置，优先保留电脑版本，冲突请求保留并阻止重复提交。维护时先备份原卡和请求。核对主文件、`WIFI.NEW`、`WIFI.BAK`，旧备份会存入 `NHCFG`。单卷冲突需维护对应 NVS 记录，双卷冲突需检查私有卷。不要擦除整个 NVS 或格式化卡。

## 存储边界

- 支持 512 字节逻辑扇区的 FAT16/FAT32 单卷，或 MBR 顺序排列的一至两个 FAT 主分区。暂不支持 GPT、exFAT、扩展分区或 FAT12。只用 SDMMC 原始扇区驱动。新工程不格式化、不创建分区、不使用未分配尾部、不发送 TRIM。未知布局或无卡时保留 AP 状态页。单卷或第二卷未经标记时禁用普通文件上传，网络设置仍可通过 NVS 暂存。
- USB 只看到公开 FAT 的逻辑扇区范围，虚拟 LBA 0 映射到公开卷引导扇区，对分区式卡转换主引导扇区 BPB_HiddSec。私有卷和物理 MBR 均不通过 MSC 暴露。USB 接管后底层拒绝 FatFs 写公开卷。每次网页读取从新挂载的只读视图开始，所有请求串行进入存储层，跨入口竞争返回 503。SD 路径按最多 4 KiB 让出总线，USB 优先。
- USB 每次写入前后改变全卷版本。下载检查目录项、簇链边界、长度、起始簇和版本，拒绝循环、截断或过长链。JPG、PNG 检查首尾，MAT 检查小端 MATLAB 5 数据元素，BIN 对样本所示 4096 字节头检查数据长度。其他 BIN、普通文本和 CSV 无通用结束标志。两次观测间隔至少 1.2 秒，最近 USB 写入距今至少 1.8 秒。这些参数仅为试验初值。任何扇区写入都可能打断公开文件下载，HTTP 不发送成功结束块。已发出的字节不能撤回。
- MSC 看不到主机文件关闭事件。长停顿、主机缓存、按最终大小预分配或同大小分批改写，可能在外观稳定时仍未完成。必须等仪器显示保存完成。实机写入轨迹、FAT 镜像一致性、格式边界和时序尚待验证。不能承诺任意仪器和文件都能识别半成品。
- 上传到根目录，浏览和下载支持子目录。单文件 1 字节～256 MiB，单段最多 255 个 UTF-8 字节，解码路径最多 379 字节。拒绝非法 UTF-8、父目录、重复编码、短名替代长名、保留前缀和尾随空格或点。普通 TXT 可传。私有 `.DAT` 按块接收、同步关闭、整文件 SHA-256 回读，校验任务记录后发布 `.JOB`。成功返回 201 和任务号，暂存文件可立即回读。已有同名拒绝或标记冲突，冲突副本可下载后更名重新上传。
- 只有正常上电、公开卷标志正常、USB 尚未接管时合入。常规启动成功合入预算共 1 MiB。大文件在 AP 设置页输入管理密钥，点击“同步设置”，下一次用独立电源冷启动，等待热点出现后检查结果。完整同步会在 USB 服务启动前复制并复核大文件，可能明显延迟仪器识别。双卷时该按钮会同时安排设置写入和暂存文件合入。设备无法物理检测独立供电，请勿在仪器需要快速枚举时安排完整同步。挂起、空闲或弹出均不触发合入。
- 合入在 `NHCFG` 内创建临时对象，复核哈希，记录发布意图，执行无覆盖改名，校验公开目标，记录 `.OK` 再清理私有数据。已有冲突文件始终保留。中断的临时文件、未发布对象和历史备份可能占用空间，不会被当成已完成的上传。FAT 不提供多文件掉电事务。断电损坏、脏卷或空间不足时先保留全卡镜像并检查，禁止自动修复原卡。暂存和公开卷需分别有足够空间，完整测试矩阵建议各留 4 GiB 以上空闲空间。

## 模块

| 路径 | 内容 |
|---|---|
| main/volume.c、media.c | 布局、写权限、版本、SDMMC 和 TinyUSB |
| main/files.c | 文件列表、格式检查、传输、队列和冷启动同步 |
| main/policy.c、config.c | 路径、编码、地址校验、配置备份和冲突 |
| main/network.c、server.c | 双网口、套接字绑定、接口授权和 HTTP 流 |
| web、tools/pages.py | R02 样式与三个独立嵌入页面，构建时生成 |
| tools、tests、reports | 构建脚本、测试、浏览器截图、SHA-256 报告 |


## 测试与交付

- 只读设备检查用 `python tools/check_device.py http://192.168.4.1 --role ap` 和 `python tools/check_device.py http://实际地址:8080 --role sta`。可附加 `--remote` 和 `--original` 核对设备文件与独立本地原件的字节数、SHA-256。请在没有人编辑设置页时执行 AP 检查。
- 在本机 MSYS2 UCRT64 GCC 和 OpenSSL 环境下，设置 ESP-IDF 6.1.1 的 `IDF_PATH` 后运行 `tests/build_host.ps1`。再用 Python 3.11+ 执行 `python tests/offline.py --check` 测试私有 FAT 镜像。去掉 `--check` 运行完整样本矩阵。默认样本路径见 `tools/matrix.py`，可用 `--source`、`--handoff` 更改。仅在已授权、有独立暂存区的测试卡上运行硬件上传矩阵。
- 在默认构建后用 Node.js、Playwright 和 Chrome 执行 `node tests/browser.cjs`。测试使用模拟接口和绘制的波形图，截图位于 `reports/R03`。
- 需要对已连接设备进行真实网页只读复测时，运行 `node tests/live_browser.cjs ap http://192.168.4.1 目录名` 或 `node tests/live_browser.cjs sta http://实际地址:8080 目录名`。指定的测试目录应直接位于根目录且同时含有 JPG 和 PNG。省略目录名可检查根目录现有图片。测试不提交配置，不保存实机截图。
