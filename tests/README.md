# R05 测试方法

在已激活 ESP-IDF 6.1.1 的工程根目录执行。任何实机写入前应核对设备、备份原件并停止仪器文件操作。不要在有未保存数据的 USB 主机上进行断开实验。

## 快速检查

- 执行 `idf.py build` 和 `python tools/verify_build.py build`，验证引脚、分区、MSC 双缓冲实际链接大小、页面和关键函数。
- Windows 主机安装 MinGW-w64 GCC 和 OpenSSL 开发包后运行 `tests/build_host.ps1`。它只在私有临时镜像上运行 FatFs，检查写保护、3 秒边界、受保护路径、上传中断、冲突及读取校验。
- 安装 Playwright 并指定 CHROME 环境变量或使用默认 Windows Chrome 后运行 `node tests/browser.cjs`。离线模拟 320、375、1366 三种视口，覆盖只读权限、删除提示、重名跳过、繁忙手动重试和多文件共用一次会话。

## 局域网实测

把示例地址替换成串口显示的实际地址。

```powershell
python tools/check_device.py http://192.168.1.80
node tests/live_browser.cjs http://192.168.1.80
```

以上仅访问网页，不改文件。浏览器回归需要一个包含可预览图片的正常目录。

以下测试会多次短暂断开 USB。需要在 WIFI.TXT 启用两个写权限，只使用可共享的测试文件。每个文件用随机名字写入，校验后只删除对应的测试副本。发生错误时会终止，按输出的测试名称核对残留文件。

```powershell
python tests/device_matrix.py http://192.168.1.80 --write-test-only sample.jpg sample.png sample.csv sample.bin sample.mat
```

默认跳过超过 20 MiB 的文件。发布验收时增加 `--large` 仅处理第一个超限样本。大文件单轮验收应核对源文件、上传回执和网页回读的长度与 SHA-256，并核对 USB 恢复后可见。不要将源文件、真实配置或设备备份提交到 Git。

## USB 测速

在同一电脑、线缆和 SD 卡上比较单、双缓冲模式。新建唯一测试副本，计时包含写入、flush 和 fsync。保持 USB 挂载，经 HTTP 下载并核对 SHA-256。重新挂载后读取 USB 文件复核哈希。分别记录两次 GET /api/stats 的差值。读回可能受操作系统缓存及主机调度影响。
