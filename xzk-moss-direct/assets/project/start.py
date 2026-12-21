"""Visible local wizard. No credential files, network services or CLI secret arguments."""
from pathlib import Path
from getpass import getpass, GetPassWarning
import ctypes
import os
import sys
import warnings

import board
import pairing
from window import MODES

ROOT = Path(__file__).resolve().parent


def collect():
    print("使用 2.4 GHz WPA2 或 WPA2/WPA3 混合网络。Wi-Fi 密码明文显示，请暂停录屏。")
    print("板载设置未加密。请用个人限额密钥。摸头开聊后音频会发给 MOSS，可能计费。")
    while True:
        ssid=input("Wi-Fi 名称：")
        password=input("Wi-Fi 密码（明文）：")
        os.system("cls")
        with warnings.catch_warnings():
            warnings.simplefilter("error",GetPassWarning)
            key=getpass("粘贴 MOSS API Key 后回车（不显示）：")
        voice=input("音色 ID（回车使用平台默认音色）：")
        level=input("音量 5 至 65（回车用 35）：").strip()
        if level and (not level.isascii() or not level.isdigit() or len(level)>2):
            print("请填写 5 至 65 的整数。")
            continue
        try:
            return pairing.packet(ssid,password,key,voice,int(level or "35"))
        except ValueError as exc:
            print(exc,"请重新填写。")


def run(mode):
    print("请仅用 USB 数据线接这一台同款小纸壳，断开电池和外部电源。")
    if mode=="install":
        board.preflight()
        print("仅限 AI 语音版接线的 C3 SuperMini 4 MB。摸头模块应接 GPIO2。")
        print("安装会替换原引导程序、分区表和应用，不备份，不整片擦除。旧数据可能保留。")
    target=board.wait_for_usb()
    if mode=="status":
        pairing.status(target)
        return
    if mode=="install":
        if input("确认这台机器人接线相同，同意覆盖原固件请按回车，输入其他内容退出：").strip():
            print("已取消，未写入。")
            return
        target=board.install(target)
    body=collect()
    pairing.provision(target,body,mode=="install")
    print("板上配置已保存，等待重启和联网。")
    try:
        state=pairing.status(target,True)
    except (ValueError,OSError,board.Stop):
        print("暂时读不到重启后的状态。请看屏幕，稍后可再读状态，无需重刷。")
        return
    if state=="ready":
        print("拔下电脑 USB，再接独立电源。等笑脸出现后轻摸头顶，看到横线就可以讲话。")
        print("试试让它数到二十，中途插话「停一下，讲个企鹅的故事」。再摸一次结束。")
    else:
        print("尚未确认待机。请稍后再读状态，必要时只重配网络，无需重刷。")


def main():
    if os.name!="nt" or not (sys.stdin.isatty() and sys.stdout.isatty()):
        raise ValueError("请使用 Windows 本地交互窗口。")
    if len(sys.argv)!=4 or sys.argv[1]!="--window" or sys.argv[2] not in MODES:
        raise ValueError("请通过 window.py 启动。")
    mode,token=sys.argv[2:]
    flag=(ROOT/token).resolve()
    if flag.parent!=ROOT or not flag.name.startswith(".window-") or not flag.is_dir():
        raise ValueError("请重新启动独立窗口。")
    title="小纸壳机器人 · "+MODES[mode]
    ctypes.windll.kernel32.SetConsoleTitleW(title)
    print(title,flush=True)
    (flag/"ready").touch(exist_ok=False)
    try:
        run(mode)
    except (ValueError,board.Stop) as exc:
        print(exc)
    except (EOFError, KeyboardInterrupt):
        print("已退出。如已开始写入，请先检查设备状态。")
    except Exception as exc:
        print("操作未完成，请先检查设备状态。",type(exc).__name__)
    input("按回车关闭窗口。")


if __name__=="__main__":
    main()
