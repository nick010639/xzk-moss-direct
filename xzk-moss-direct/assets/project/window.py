"""Open the project in an independent, interactive Windows console."""
from pathlib import Path
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent
MODES = {"install": "安装直连版", "wifi": "配网与音色", "status": "读取状态"}


def open_window(mode):
    if sys.platform != "win32" or mode not in MODES:
        raise ValueError("请在本机 Windows 桌面打开小纸壳窗口。")
    if mode == "install" and (ROOT / "target.txt").read_text(encoding="ascii").strip() != "c3":
        raise ValueError("只有同款 C3 工程能打开安装窗口。")
    # A fresh, empty flag is the only data exchanged with the console. In
    # particular, do not pipe, record or inherit the user's key or Wi-Fi input.
    with tempfile.TemporaryDirectory(prefix=".window-", dir=ROOT) as tmp:
        ready = Path(tmp) / "ready"
        info = subprocess.STARTUPINFO()
        info.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        info.wShowWindow = 1  # SW_SHOWNORMAL
        proc = subprocess.Popen(
            [sys.executable, "-B", "-X", "utf8", str(ROOT / "start.py"),
             "--window", mode, ready.parent.name],
            cwd=ROOT, close_fds=True, creationflags=subprocess.CREATE_NEW_CONSOLE, startupinfo=info)
        deadline = time.monotonic() + 30
        while not ready.exists():
            if proc.poll() is not None or time.monotonic() >= deadline:
                raise ValueError("未收到独立窗口的就绪信号，请检查桌面权限。")
            time.sleep(.1)
    print(f"小纸壳机器人 · {MODES[mode]} 窗口已打开。请在本机窗口操作，不要在聊天里发送密码或密钥。")


if __name__ == "__main__":
    try:
        if len(sys.argv) != 2 or sys.argv[1] not in MODES:
            raise ValueError("请指定 install、wifi 或 status。")
        open_window(sys.argv[1])
    except ValueError as exc:
        sys.exit(str(exc))
    except (OSError, subprocess.SubprocessError) as exc:
        sys.exit(f"未能打开小纸壳窗口（{type(exc).__name__}），请检查本机桌面和运行权限。")
