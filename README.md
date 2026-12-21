# wireless_USB · NH 无线 U 盘 R02

独立 ESP-IDF 工程，目标为 ESP32-S3。当前已完成构建、桌面镜像和浏览器测试。实物接线、卡布局、USB 枚举与仪器保存行为仍需确认。详见 [验证记录](reports/RESULTS.md)。

## 首次使用

1. 确认硬件。使用 S3 原生 USB OTG 的 D− GPIO19、D+ GPIO20，串口日志用 UART0，115200。默认 SDMMC 1 位、20 MHz，CLK GPIO39、CMD GPIO38、DAT0 GPIO40。核对板级开关、供电、外部上拉和卡座接线。按实际 PCB 用 menuconfig 的 NH wireless disk 修改。未配置热插拔、写保护引脚或特殊板级供电切换。
2. 先检查空白专用测试卡的已有布局。禁止在有数据的卡上尝试分区、格式化或调整大小。下面的布局要求仅描述兼容条件。部署前单独备份用户数据。
3. 公开卷根目录创建 `NHCFG`，使用 [WIFI.TXT 模板](examples/WIFI.TXT) 填入测试凭据。模板的 AP 密码故意留空，原样放入会被拒绝。电脑经 USB 可以查看明文。设置和备份必须保存在 `NHCFG` 内，不要把副本放到共享目录。
4. 如已有确认可供本项目独占的第二卷，将 [NHSTAGE.ID](examples/NHSTAGE.ID) 复制到该卷根目录。文件严格为 14 个 ASCII 字节 `NH-R02-STAGE-1`，没有 BOM 或换行。这是允许固件使用整块暂存卷的标记。不要在已有用户文件的分区放置标记。
5. 冷启动后，连 AP 访问配置的 IPv4 地址，默认 `http://192.168.4.1/`。STA 获取 IP 后，局域网访问 `http://实际地址:8080/`。AP 设置页可查看实际 STA 地址。两侧共享普通文件，局域网文件服务没有登录。请只在隔离、可信测试网中使用。
6. 仪器保存完成后，浏览器点“刷新”。首次看到新写入代时会显示检查中，手动刷新最多补查一次。仍在写入时稍后重试。下载流程不要求弹出、拔盘、复位或重枚举。浏览器下载中如果 USB 写入，可能出现网络错误，丢弃未完成的下载，保存完成后重新刷新。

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

三套均为 ESP32-S3、DIO、80 MHz、单应用大分区。每个构建目录包含独立的 `flasher_args.json`、`wireless_USB.bin`、bootloader、分区表和 ELF。首次部署需要匹配的完整镜像组。不要只把应用镜像写到地址 0。当前未授权烧录。

本地依赖来自乐鑫组件缓存。`components/tinyusb` 为 espressif/tinyusb 0.21.0~6 的 src 与 lib/networking，`components/esp_tinyusb` 为 espressif/esp_tinyusb 1.7.6~2。保留两份 LICENSE。两者在本项目用本地 CMake 依赖关联。移除了旧版自动挂载模块的构建项，其旧 VFS API 不兼容 IDF 6.1.1，且会与自定义 MSC 回调冲突。不要启用该存储模块。USB 默认 VID/PID 仅供开发验证，量产前需复核。

## 配网和恢复

- 启动优先级为公开卷 `/NHCFG/WIFI.TXT`、有效的 `WIFI.BAK`、最近一次通过语法校验并提交的 NVS 配置、设备初配热点。NVS 不自动擦除。路由器掉线不触发改写 TXT。APSTA 同时启动，无 STA 凭据时不关联。STA 失败重试间隔上限 32 秒，DHCP 发生网段冲突时中止 STA，保留 AP。
- 首次构建自动用安全随机数生成 `.local/seed`，本地忽略文件。初配 SSID 为 `NH-` 加 12 位设备 ID，ID 也显示在 UART 日志和 USB 序列号中。在构建该固件的本机交互终端运行 `python tools/provision.py --id 设备ID`，本地显示初配热点密码和独立管理密钥。不要转发输出。SD 或 NVS 已有有效 AP 密码时初配密码不生效。备份并保护 seed。固件内包含派生材料，开发板未启用安全启动或 Flash 加密，禁止分发构建缓存或将本方案直接作为量产密钥管理。
- UTF-8 文本兼容 BOM、CRLF 和 LF，最大 1024 字节。首个等号之后原样保留。SSID 按 UTF-8 最多 32 字节。加密热点使用 8～63 位可打印 ASCII 密码，未开放无密码 STA。STA 名称与密码都为空、模式 dhcp 表示不连接。静态模式使用 `mode=static`，填写 ip、netmask、gateway，网关要与 STA 同网段。两个接口不能重叠。DHCP 模式下三个地址值留空。AP 地址必须是有效主机地址，子网至少有 16 个地址。
- AP 设置页密码留空沿用现有值。改 STA 名称时若不填密码会继续使用原密码，请核对。仅 AP 可访问管理接口，提交需独立管理密钥、同源 Origin、当前 Host 与 5 分钟的一次性令牌。GET 不回显密码。HTTP 不加密。两侧文件 API 均禁止访问保留目录，包括临时对象和备份。网页没有删除、覆盖、改名或断开 MSC 的接口。
- 设置经私有卷排队，下一次正常上电、USB 接管前写入。电脑也改过主文件时优先电脑版本，保留待处理请求。若配置损坏，先保留原件，再在停机且无写入的情况下用读卡器恢复有效主文件。配置提交中断时检查 `WIFI.NEW`、`WIFI.BAK` 和私有 `NETWORK.REQ`。同一请求可以从主文件已经发布或旧文件已转移的状态继续。冲突或无效的请求不会被覆盖，需在离线备份后由维护人员移出暂存卷，再提交新设置。

## 存储边界

- 支持 512 字节逻辑扇区的 FAT16/FAT32 单卷，或 MBR 顺序排列的一至两个 FAT 主分区。暂不支持 GPT、exFAT、扩展分区或 FAT12。只用 SDMMC 原始扇区驱动。新工程不格式化、不创建分区、不使用未分配尾部、不发送 TRIM。未知布局或无卡时保留 AP 状态页。单卷或未经标记的第二卷不能上传或网页暂存设置，可经 USB 修改公开卷 TXT。
- USB 只看到公开 FAT 的逻辑扇区范围，虚拟 LBA 0 映射到公开卷引导扇区，对分区式卡转换主引导扇区 BPB_HiddSec。私有卷和物理 MBR 均不通过 MSC 暴露。USB 接管后底层拒绝 FatFs 写公开卷。每次网页读取从新挂载的只读视图开始，所有请求串行进入存储层，跨入口竞争返回 503。SD 路径按最多 4 KiB 让出总线，USB 优先。
- USB 每次写入前后改变全卷版本。下载检查目录项、簇链边界、长度、起始簇和版本，拒绝循环、截断或过长链。JPG、PNG 检查首尾，MAT 检查小端 MATLAB 5 数据元素，BIN 对样本所示 4096 字节头检查数据长度。其他 BIN、普通文本和 CSV 无通用结束标志。两次观测间隔至少 1.2 秒，最近 USB 写入距今至少 1.8 秒。这些参数仅为试验初值。任何扇区写入都可能打断公开文件下载，HTTP 不发送成功结束块。已发出的字节不能撤回。
- MSC 看不到主机文件关闭事件。长停顿、主机缓存、按最终大小预分配或同大小分批改写，可能在外观稳定时仍未完成。必须等仪器显示保存完成。实机写入轨迹、FAT 镜像一致性、格式边界和时序尚待验证。不能承诺任意仪器和文件都能识别半成品。
- 上传到根目录，浏览和下载支持子目录。单文件 1 字节～256 MiB，单段最多 255 个 UTF-8 字节，解码路径最多 379 字节。拒绝非法 UTF-8、父目录、重复编码、短名替代长名、保留前缀和尾随空格或点。普通 TXT 可传。私有 `.DAT` 按块接收、同步关闭、整文件 SHA-256 回读，校验任务记录后发布 `.JOB`。成功返回 201 和任务号，暂存文件可立即回读。已有同名拒绝或标记冲突，冲突副本可下载后更名重新上传。
- 只有正常上电、公开卷标志正常、USB 尚未接管时合入。常规启动成功合入预算共 1 MiB。大文件在 AP 设置页输入管理密钥，选择“安排完整同步”，下一次用独立电源冷启动，等待热点出现后检查结果。完整同步会在 USB 服务启动前复制并复核大文件，可能明显延迟仪器识别。这个操作只用于反向上传的延迟合入。设备无法物理检测独立供电，请勿在仪器需要快速枚举时安排完整同步。挂起、空闲或弹出均不触发合入。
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
