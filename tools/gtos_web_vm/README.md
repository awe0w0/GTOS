# GTOS Chromium 临时网页虚拟机

本目录保存 Windows 显示端、WSL 启动逻辑和浏览器自检。cm337-08 是 Windows x64 + WSL2 下独立解压的临时测试环境，使用正式 `//chrome:chrome`。来宾配置为 8 GiB、8 核、PAE、NVMe 资源快照、PCnet、800×600、软件渲染和 jitless。关闭窗口会丢弃本次客体设置、登录状态和下载。虚拟机不连接宿主磁盘。

## 使用

- 解压后运行 `Verify.cmd` 校验出厂文件。默认用 `Start-GTOS-Web.cmd`。只有宿主 DNS 把公网地址映射到 198.18.0.0/15 时才用 `Start-Host-DNS.cmd`。两个入口都验证文件，WSL 需可用的 Python 3.8+、unshare 和 Landlock。
- 浏览器显示空白页后按 Ctrl+L，输入完整 HTTPS 网址。用 Ctrl+T、Ctrl+数字、Ctrl+W 开关和切换标签。GTOS 当前的 PS/2 路径接收三字节鼠标包，Windows 窗口可以把滚轮映射为当前焦点的 Page Up 或 Page Down。外层「网页」菜单可以关掉映射。
- 中继只处理允许域名和子域名的 443 端口请求，TLS 在 Chromium 内完成。固定列表由 `sites.txt` 提供，支持在包根目录添加 UTF-8 的 `my-sites.txt`，每行一个公网域名。文件中的条目在下次启动时生效。在「网页 → 临时放行站点」输入并确认的站点对当前窗口的新连接生效，刷新网页即可。两个列表各最多 64 条、8 KiB，均不接受 URL、通配符或 IP。图片、脚本和视频可能来自其他域名。仅添加信任的域名，勿在测试包输入密码或处理重要资料。
- 窗口会在 8 小时上限前 10 分钟显示提醒。窗口失去焦点时释放按键和鼠标按钮。检测到窗口心跳失联约 90 秒后结束客体，中继在启动进程管道关闭时断开连接。自检另用 600 秒上限。
- `Self-Test.cmd` 或 `Self-Test-Host-DNS.cmd` 先通过 QMP 在真实标签中创建 40,000 个 JavaScript 函数并逐个核对结果，再保留 9 块 32 MiB 的数组，对每个 4 KiB 页写入并读回一个字节。两项通过后打开 Hacker News，确认内容可见，关闭浏览器。自检会检查 V8 内存耗尽、渲染进程故障、任务与句柄回收、低位和 PAE 高位内存页是否各自恢复到启动前的数值。每个会话在 `sessions` 下有独立目录，日志包含域名和资源统计，自检另存屏幕图像。临时授权文件也留在对应目录，后续窗口不会复用。

## 发布结构

本目录下的 Python 文件和 sites.txt 在压缩包中放到 `tools/`，一同发布上一级的 `gtos_content_https_proxy.py`。还需合格的 guard.py、content-proxy-loopback-20261116.py 和 content-proxy-forward-20261116.py，放到同一层。包根目录保留启动脚本、说明和 licenses，下设 runtime/windows（Python、Tk、Pillow）、runtime/qemu（模拟器、加载器、库、模块与固件）和 vm（GTOS-chromium-browser.iso 与 assets.img）。只把出厂文件写入 checksums.json，每个相对路径使用正斜杠，记录 bytes 和 sha256。校验清单不包含清单本身、用户授权文件和运行记录。解压副本必须和待测副本的启动盘及资源盘一致。

在隔离 Linux 环境运行 `tests/gtos_content_https_proxy_test.py` 和 `tests/gtos_web_vm_test.py`。中继使用真实的本地 Unix 套接字与受控目标，时限测试使用模拟时钟。验收窗口输入和真实网页另外运行解压副本。
