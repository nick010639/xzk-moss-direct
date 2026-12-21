# 小纸壳机器人 · MOSS 直连版

**xzk-moss-direct v0.2.0** 是小纸壳机器人的本地编译 Skill。安装后机器人通过 Wi-Fi 直连 MOSS，电脑可以关机。摸头开聊，说话时可以插话换题。

[下载 xzk-moss-direct.zip · v0.2.0](./xzk-moss-direct.zip)　·　[校验值](./SHA256SUMS.txt)

请在文件页点击下载，取得 91,320 字节的原始 ZIP。仓库的「下载 ZIP」会包含外层目录。Skill 内含直连固件 v0.1.8 的源码、编译脚本和操作说明，没有预编译固件。

## 安装

在支持本地命令的 Windows AI 编程工具中，把 ZIP 发给助手。

> 请安装这个 Skill。

安装技能后，根据自己的开发板，再单独发送一条消息。

### 同款 ESP32-C3

> 请用 xzk-moss-direct 给我的小纸壳机器人安装 MOSS 直连版实时语音。

适用于原生 USB 的 ESP32-C3 SuperMini 4 MB，小纸壳 AI 语音版接线，TTP223 摸头模块接 GPIO2。助手会准备环境、本地编译并打开安装窗口。写入会替换原程序，默认不备份，不整片擦除。核对接线后，仅用 USB 数据线连接一台机器人，断开电池和外部供电。

### ESP32-S3

请提供具体板型、版本和实际接线图。

> 请用 xzk-moss-direct 根据我的 ESP32-S3 开发板型号和接线，适配并编译小纸壳机器人的 MOSS 直连版，先给我看引脚对照表。

S3 按板型生成独立工程，烧录需另行确认。模板适用于 DIO 80 MHz、4/8/16 MB Flash、原生 USB Serial/JTAG、INMP441 左声道、MAX98357A、SSD1306 128×64 和 TTP223 点动高电平触摸。红外与舵机按接线选配。已用模拟接线完成编译，实际板卡仍需单独验证。

## 配网与使用

首次准备需要 Python 3.11 x64 和 ESP-IDF 6.0.2。配网使用 2.4 GHz Wi-Fi 和有实时语音权限的 [MOSS API Key](https://platform.moss.cn/app/api-keys)。[音色](https://create.moss.cn/voice/library)可以留空。

密码明文显示，输入前暂停录屏。密钥只在本机窗口填写，请勿发到聊天、评论或仓库。板载设置未加密，建议用独立限额密钥。对话会将音频上传到 MOSS，可能产生费用。

联网待机后拔掉电脑 USB，再接独立电源。等笑脸出现，摸一下头，看到横线后说“从一数到二十”。数到一半插话“停一下，给我讲个企鹅的故事”。再摸一次即可结束。

如需电脑中转和语音唤醒，请使用另一个项目 [xiaozhike-moss-live](https://github.com/nick010639/xiaozhike-moss-live)。
