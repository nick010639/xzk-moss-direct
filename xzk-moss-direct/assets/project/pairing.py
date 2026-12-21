"""C3 direct USB protocol. Do not store credentials or print raw device responses."""
from contextlib import contextmanager, ExitStack
import struct
import re
import time
import zlib

import serial
import board


def encode(value, label, low, high, token=False):
    data = value.encode("utf8")
    if not low <= len(data) <= high or any(c < 32 or c == 127 for c in data):
        raise ValueError(f"{label} 需要 {low} 到 {high} 个 UTF-8 字节，不能含控制字符。")
    if token and any(c < 33 or c > 126 or c in (34,92) for c in data):
        raise ValueError(label + " 含不支持的字符。")
    return data


def packet(ssid,password,key,voice="",volume=35):
    if type(volume) is not int or not 5 <= volume <= 65:
        raise ValueError("音量范围为 5 至 65。")
    data = struct.pack("<33s65s257s97sB",encode(ssid,"网络名称",1,32),
                       encode(password,"密码",8,63),encode(key.strip(),"密钥",1,256,True),
                       encode(voice.strip(),"音色 ID",0,96,True),volume)
    body = data + struct.pack("<I",zlib.crc32(data))
    return b"SET1 " + body.hex().encode("ascii") + b"\n"


def response(wire,pattern,seconds):
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        raw=wire.read_until(b"\n",256)
        if raw.endswith(b"\n"):
            line=raw.rstrip(b"\r\n")
            if re.fullmatch(pattern,line):
                return line
    return None


def probe(wire):
    wire.reset_input_buffer()
    for _ in range(3):
        wire.write(b"\nDIRECT?\n")
        result=response(wire,rb"PAPERBOT-[A-Z-]+/[0-9]+",.65)
        if result is not None:
            if result != b"PAPERBOT-DIRECT/1":
                raise ValueError("不是兼容的直连固件，未发送配置。")
            return True
    return False


@contextmanager
def verified_usb(previous,after_reset):
    if after_reset:
        time.sleep(2)
    for i in range(10 if after_reset else 4):
        if i:
            time.sleep(.5)
        with ExitStack() as stack:
            try:
                current=board.device(previous)
                wire=stack.enter_context(serial.Serial(current.port,115200,timeout=.25,write_timeout=3,
                                                       dsrdtr=False))
                if not probe(wire):
                    continue
                if board.device(current).port != current.port:
                    continue
            except (board.Stop,serial.SerialException):
                continue
            # No retry after this point, including a lost SAVED acknowledgement.
            yield wire
            return
    raise ValueError("未确认原设备上的直连固件。检查数据线和串口占用，按 RST 等 5 秒再试。已烧录成功时只需重新配网。")


def provision(target,body,after_reset=False):
    try:
        with verified_usb(target,after_reset) as wire:
            if wire.write(body)!=len(body):
                raise ValueError("未完整发送配置。请先读状态，只重试配网。")
            result=response(wire,rb"SAVED|BUSY|INVALID|STORAGE",5)
            if result!=b"SAVED":
                raise ValueError({b"BUSY":"请结束对话并检查设置区状态。",b"INVALID":"请检查配网输入。",
                                  b"STORAGE":"板载设置区写入失败。"}
                                 .get(result,"没有收到保存回执，请先读状态。")+" 无需重刷。")
    except OSError:
        raise ValueError("USB 连接中断。请先读状态，必要时只重试配网。") from None


LABELS={"boot":"启动中","storage":"设置区异常","setup":"等待配网","wifi":"等待 Wi-Fi，请核对网络",
        "clock":"等待网络校时","ready":"待机","connect":"连接平台","live":"对话中","closing":"挂断中",
        "auth":"密钥或实时权限异常","limit":"HTTP 429，暂停摸头，检查并发和额度","voice":"音色不可用",
        "service":"检查平台权限和额度","overrun":"音频积压","memory":"内存不足","stream":"连接中断",
        "timeout":"连接超时","startup":"启动失败","none":"无"}


def status(target,after_reset=False):
    with verified_usb(target,after_reset) as wire:
        for attempt in range(8 if after_reset else 1):
            wire.write(b"STATE?\n")
            line=response(wire,rb"STATE [a-z]+ [01] [0-9]+ [01] [0-9]+ [a-z]+",3)
            if not line:
                raise ValueError("没有收到状态，请稍后重新读取。")
            _,st,net,touch,screen,heap,error=line.decode("ascii").split()
            if st not in ("boot","clock","wifi") or attempt==7 or not after_reset:
                break
            time.sleep(1)
        print("状态",LABELS.get(st,st),"· Wi-Fi", "已连接" if net=="1" else "未连接",
              "· 屏幕", "已响应" if screen=="1" else "未响应","· 摸头次数",touch,
              "· 上次异常",LABELS.get(error,error))
        return st
