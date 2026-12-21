"""Installer for one standard 4 MB C3 on native USB. No generic flash CLI."""
from contextlib import redirect_stderr, redirect_stdout, suppress
from dataclasses import dataclass, field
import io
import sys
import time
from types import SimpleNamespace

from build_c3 import ROOT, LAYOUT as FILES, load_images

SIZE = 4194304


class Stop(RuntimeError):
    pass


class WaitForUSB(Stop):
    """Only an initial search may retry. Never silently retarget a pending install."""


def checked_images(base=ROOT / "dist"):
    try:
        return load_images(base)
    except (ValueError, OSError, TypeError, KeyError):
        raise Stop("未找到校验通过的直连固件。请先让助手编译本工程的 C3 固件。") from None


@dataclass(frozen=True)
class Target:
    port: str
    identity: tuple = field(repr=False)


def device(previous=None):
    from serial.tools import list_ports
    candidates = [p for p in list_ports.comports() if (p.vid, p.pid) == (0x303A, 0x1001)]
    if not candidates:
        if previous:
            raise Stop("设备已断开，请重新连接原来的小纸壳。")
        raise WaitForUSB("等待连接。请用 USB 数据线连接同款小纸壳，并关闭串口监视器。")
    if len(candidates) != 1:
        if previous:
            raise Stop("设备列表发生变化，已停止。请只连接原来的小纸壳。")
        raise WaitForUSB("检测到多块开发板。请只留下要操作的小纸壳。")
    p = candidates[0]
    # Never persist or display the USB identity. A COM number alone can be recycled.
    identity = ("serial", p.serial_number) if p.serial_number else ("location", p.location)
    if not identity[1] or (previous and previous.identity != identity):
        raise Stop("无法确认是同一块板，请重新连接一台同款小纸壳后重试。")
    return Target(p.device.upper(), identity)


def wait_for_usb():
    last = None
    while True:
        try:
            return device()
        except WaitForUSB as exc:
            if str(exc) != last:
                last = str(exc)
                print(last, "接好后会自动继续，按 Ctrl+C 可退出。", flush=True)
            time.sleep(1)


def private_call(fn, *args, **kwargs):
    # Do not log chip identifiers.
    output = io.StringIO()
    with redirect_stdout(output), redirect_stderr(output):
        value = fn(*args, **kwargs)
    return value, output.getvalue().count("Hash of data verified.")


def identify(rom):
    from esptool import cmds
    if rom.CHIP_NAME != "ESP32-C3":
        raise Stop("本版不支持 S3，未擦写。" if rom.CHIP_NAME == "ESP32-S3" else "不是 C3，未擦写。")
    if rom.secure_download_mode or rom.get_secure_boot_enabled() or rom.get_flash_encryption_enabled():
        raise Stop("设备启用了安全保护，未擦写。")
    private_call(cmds.chip_id, rom, None)
    stub, _ = private_call(rom.run_stub)
    private_call(cmds.flash_id, stub, None)
    if private_call(cmds.detect_flash_size, stub)[0] != "4MB":
        raise Stop("不是同款 4 MB Flash，未擦写。")
    stub.flash_set_parameters(SIZE)
    return stub


def program(stub, images):
    from esptool import cmds
    handles = []
    for offset, name, data in images:
        reader = io.BytesIO(data)
        reader.name = name
        handles.append((offset, reader))
    stub.WRITE_FLASH_ATTEMPTS = 1
    # Only the sectors belonging to the three verified images may be replaced.
    options = SimpleNamespace(chip="esp32c3", addr_filename=handles, compress=True, no_compress=False,
                              flash_freq="80m", flash_mode="dio", flash_size="4MB",
                              force=False, encrypt=False, encrypt_files=None, no_stub=False, erase_all=False)
    _, count = private_call(cmds.write_flash, stub, options)
    if count != 3:
        raise Stop("没有收到全部写入校验回执，请检查数据线、供电及下载模式。")
    for offset, name, data in images:
        if private_call(stub.read_flash, offset, len(data))[0] != data:
            raise Stop("固件读回校验失败，已停止，未发送配网信息。")


def preflight():
    import esptool
    if not sys.stdin.isatty() or esptool.__version__ != "4.11.0":
        raise Stop("请使用本机交互窗口和项目安装的 esptool 4.11.0。")
    if (ROOT / "target.txt").read_text(encoding="ascii").strip() != "c3":
        raise Stop("本工程不是同款 C3，不允许写入。")
    return checked_images()


def install(previous):
    import esptool
    images = preflight()
    target = device(previous)
    phase = "识别开发板"
    rom = None
    try:
        rom, _ = private_call(esptool.detect_chip, port=target.port, connect_attempts=3)
        stub = identify(rom)
        if device(target).port != target.port:
            raise Stop("识别期间设备连接发生变化，未擦写。请只接一台小纸壳。")
        print("已核对 C3 和 4 MB 容量。正在安装 MOSS 直连版，请勿拔线。", flush=True)
        phase = "写入或校验"
        program(stub, images)
        print("三段固件写入和读回校验通过，正在等待重启。", flush=True)
    except Stop:
        raise
    except Exception as exc:
        raise Stop(f"{phase}失败（{type(exc).__name__}），请检查数据线、供电、串口占用和下载模式。") from None
    finally:
        if rom is not None:
            with suppress(Exception):
                private_call(rom.hard_reset)
            rom._port.close()
    # The provisioning step owns the first application connection after reset.
    # Do not open, probe and close the port here before sending SET1.
    return target
