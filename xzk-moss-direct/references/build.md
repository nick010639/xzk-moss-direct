# 编译环境与接线

这里是 C3 流程。S3 请转到 [按实际接线适配](s3.md)。

## 同款硬件

| 配件 | 连接 |
| --- | --- |
| ESP32-C3 SuperMini 4 MB | 原生 USB Serial/JTAG，未启用安全启动、闪存加密 |
| INMP441 左声道 | 数据 GPIO20，共用 BCLK 7、WS 10 |
| MAX98357A | 数据 GPIO21，共用 BCLK 7、WS 10 |
| SSD1306 128×64 | SDA 0、SCL 1 |
| TTP223 | OUT 2，点动、高电平。基础版 GPIO10 已用于音频 |
| 红外和舵机 | 红外左 4、右 3，低电平有效。水平 5、俯仰 6 |

断电后核对。检测芯片不能判断外设接线。不同板型可以导出源码供适配，未核实引脚和分区前不要尝试写入。

## 本机准备

- 先核对 Windows x64 和 Python 3.11 x64。可用 py -3.11 或解释器完整路径。缺失时用 [Python 官方 Windows 安装包](https://www.python.org/downloads/windows/) 或本机的 winget 安装 Python.Python.3.11，安装后实际检查版本。
- Windows 原生编译使用[乐鑫 ESP-IDF 6.0.2](https://docs.espressif.com/projects/esp-idf/en/v6.0.2/esp32c3/get-started/index.html)，选择 esp32c3，安装到无空格的英文路径。先在对应环境中激活 export.ps1 或使用 IDF 终端，验证 idf.py --version。若 IDF 自带的 Python 版本不同，用 Python 3.11 绝对路径运行 setup.py，编译阶段会使用 IDF_PYTHON_ENV_PATH 的解释器。TEMP、TMP 指向可写的无空格英文临时目录，仅在当前进程调整。
- 已有 WSL 时可复用 ~/esp/esp-idf/export.sh 和已安装的 C3 工具链，选 --build wsl。编译在 WSL 临时目录完成，配网和烧录都回到 Windows。无须把 USB 转交 WSL。不要为了安装此技能强制启用 WSL。
- 缺少开发环境时由助手按系统权限准备官方组件。不要关闭证书验证、改全局执行策略或从第三方下载机器人镜像。编译时不需要 MOSS 密钥。驱动或安装器要求用户交互时，只说明当前需完成的一步。

## 复现与恢复

1. setup.py --check 只验证项目清单。--out 只生成新目录。--prepare 在工程内建 .venv 并安装 esptool 4.11.0 和 pyserial 3.5。只有指定 --build idf 或 wsl 才编译。导出时自动恢复 sdkconfig.defaults、partitions.csv 和 cJSON 的 LICENSE。
2. 原命令加 --resume 可续跑未改动的同版工程。保留用户改过的工程，另选新目录。需要开发时在导出的工程里编辑 firmware/main，将工程与 Skill 分开。
3. 手动分步时，在已激活的 ESP-IDF 6.0.2 环境运行 `python -B build_c3.py`，WSL 用 python3。在 Windows 工程目录运行 `.\.venv\Scripts\python.exe -B -X utf8 -m unittest discover -s tests -v`。模拟写入仅使用内存。不能跳过失败测试。源码改动后须重新编译，再测试并复核改动涉及的硬件。
4. 生成的 dist 包含本次编译的引导程序、分区表和应用，地址分别为 0、0x8000、0x10000。以本次编译输出的 flash_args 和源码摘要校验。工程与镜像不匹配时停止。只有用户明确要求安装且测试通过，才可在 Windows 工程目录执行 `.\.venv\Scripts\python.exe -B -X utf8 window.py install`。旧工程、临时目录、编译产物和用户配置不要放回发布包。
