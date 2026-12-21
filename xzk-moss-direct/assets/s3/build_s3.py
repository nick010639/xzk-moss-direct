"""Offline, out-of-tree ESP-IDF build. Never opens a device."""
from pathlib import Path
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parent
FW = ROOT / "firmware"
from port_s3 import validate, profile_tag

PROFILE = json.loads((ROOT / "board.json").read_text(encoding="utf8"))
validate(PROFILE)
MB = PROFILE["flash_mb"]
CAPACITY = MB * 1024 * 1024
NVS = CAPACITY - 0x20000
APP_SIZE = NVS - 0x10000
MARK = ("PAPERBOT-S3/" + profile_tag(PROFILE)).encode("ascii")
LAYOUT = {0: "bootloader/bootloader.bin", 0x8000: "partition_table/partition-table.bin",
          0x10000: "paperbot_direct_s3.bin"}


def sources():
    return {p.relative_to(FW).as_posix(): p.read_bytes() for p in sorted(FW.rglob("*"))
            if p.is_file() and "build" not in p.relative_to(FW).parts and
            (p.suffix in (".c", ".cpp", ".h", ".csv") or
             p.name in ("CMakeLists.txt", "sdkconfig.defaults", "LICENSE"))}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def identity(parts):
    return digest(json.dumps({n: digest(b) for n, b in parts.items()}, sort_keys=True).encode())


def required(ok, what):
    if not ok:
        raise ValueError(what)


def expected_args():
    return ["--flash-mode","dio","--flash-freq","80m","--flash-size",f"{MB}MB"] + [
        v for k,n in LAYOUT.items() for v in (hex(k),n)]


def verify(base):
    info = json.loads((base / "manifest.json").read_text())
    required(info["source"] == identity(sources()), "Source changed, rebuild")
    required(info["target"] == "esp32s3" and info["flashBytes"] == CAPACITY, "Target")
    required((base / "flash_args").read_text(encoding="ascii").split() == expected_args(), "S3 layout changed")
    for addr, name in LAYOUT.items():
        data = (base / name).read_bytes()
        required(32 < len(data) <= {0:32768, 32768:4096, 65536:APP_SIZE}[addr], name)
        required(digest(data) == info["images"][name]["sha256"] and
                 addr == info["images"][name]["offset"], "Digest or address")
        if addr == 0x8000:
            import struct
            for pos, typ, sub, off, size in [(0,0,0,65536,APP_SIZE),(32,1,2,NVS,0x20000)]:
                required(struct.unpack_from("<HBBII", data, pos)==(0x50aa,typ,sub,off,size), "Partition")
        else:
            required(data[0] == 233 and data[12:14] == b"\x09\x00", "S3")
            if addr == 0:
                required(data[2:4] == bytes([2,{4:0x2f,8:0x3f,16:0x4f}[MB]]), "DIO/capacity")
            else:
                for s in (MARK, b"S3?", b"api.mosi.cn", b"/v1/realtime?model=moss-live-1.1",
                          b"played_audio_ms", b"paperbot_direct_s3", b"AUDIO 018 ", b"NET 018 "):
                    required(s in data, "Missing S3 firmware marker: "+s.decode("ascii"))
    required(info["version"].split()[:2] == ["ESP-IDF", "v6.0.2"] or info["version"].startswith("ESP-IDF v6.0.2-"), "Version")
    return info


def load_images(base):
    meta = verify(base)
    result = []
    for addr, name in LAYOUT.items():
        raw = (base / name).read_bytes()
        required(digest(raw) == meta["images"][name]["sha256"], "Image changed")
        result.append((addr, name, raw))
    return result


def build():
    required(os.environ.get("IDF_PATH"),"Activate ESP-IDF 6.0.2 before building")
    idf = [sys.executable, str(Path(os.environ["IDF_PATH"]) / "tools/idf.py")]
    version = subprocess.check_output(idf+["--version"], text=True).strip()
    required(version.split()[:2] == ["ESP-IDF", "v6.0.2"] or version.startswith("ESP-IDF v6.0.2-"), version)
    required((ROOT/"target.txt").read_text().strip()=="s3", "Wrong target")
    parts = sources()
    required(MARK in parts.get("main/main.c",b""), "Profile differs from generated source")
    required({"CMakeLists.txt","main/CMakeLists.txt","sdkconfig.defaults","partitions.csv","main/main.c"} <= parts.keys(), "Incomplete firmware tree. Export with scripts/setup.py")
    with tempfile.TemporaryDirectory(prefix="xzk-idf-") as temp:
        stage = Path(temp)
        required(str(stage).isascii() and " " not in str(stage), "Set TMP/TEMP to an ASCII path without spaces")
        for n, data in parts.items():
            f = stage / n
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_bytes(data)
        subprocess.run(idf+["-DIDF_TARGET=esp32s3", "build"], cwd=stage, check=True)
        collect(stage, parts, version)


def collect(stage, parts, version):
    config = stage / "sdkconfig"
    out = stage / "build"
    args = (out / "flash_args").read_text().split()
    required(args == ["--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", f"{MB}MB"]
             + [v for k,n in LAYOUT.items() for v in (hex(k),n)], "Unexpected layout")
    cfg = config.read_text().splitlines()
    for key in ['CONFIG_IDF_TARGET="esp32s3"',"CONFIG_FREERTOS_UNICORE=y","CONFIG_MBEDTLS_CERTIFICATE_BUNDLE=y","CONFIG_MBEDTLS_HAVE_TIME_DATE=y",
                "CONFIG_WS_TRANSPORT=y","CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y","CONFIG_FREERTOS_HZ=1000",
                "CONFIG_FREERTOS_ISR_STACKSIZE=4096","CONFIG_LWIP_SNTP_MAX_SERVERS=2"]:
        required(key in cfg, key)
    dist = ROOT / "dist"
    dist.mkdir(exist_ok=True)
    tag = identity(parts)
    info = dict(source=tag, version=version, target="esp32s3", flashBytes=CAPACITY, images={})
    with tempfile.TemporaryDirectory(dir=dist) as td:
        tmp = Path(td)
        for addr,name in LAYOUT.items():
            (tmp/name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(out/name, tmp/name)
            info["images"][name] = dict(offset=addr, sha256=digest((tmp/name).read_bytes()))
        (tmp/"manifest.json").write_text(json.dumps(info,indent=2))
        (tmp/"flash_args").write_text(" ".join(args)+"\n",encoding="ascii")
        verify(tmp)
        for n in [*LAYOUT.values(), "flash_args", "manifest.json"]:
            (dist/n).parent.mkdir(exist_ok=True, parents=True)
            os.replace(tmp/n, dist/n)
    verify(dist)
    print("Checked bootloader, partition table and app for ESP32-S3", tag[:12])


if __name__ == "__main__":
    build()
