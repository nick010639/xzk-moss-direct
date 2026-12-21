"""Export a source project. Only explicit --install-robot launches the local wizard."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import subprocess
import sys
import venv

SKILL = Path(__file__).resolve().parents[1]
SOURCE = SKILL / "assets/project"
RENAME = {"ignore.txt": ".gitignore", "firmware/sdkconfig.cfg": "firmware/sdkconfig.defaults",
          "firmware/partitions.txt": "firmware/partitions.csv",
          "firmware/main/cjson/LICENSE.txt": "firmware/main/cjson/LICENSE"}


def check_files():
    record = json.loads((SKILL / "assets/manifest.json").read_text(encoding="utf8"))
    if set(record) != {p.relative_to(SOURCE).as_posix() for p in SOURCE.rglob("*") if p.is_file()
                       and "__pycache__" not in p.parts}:
        raise ValueError("源码文件清单不匹配。请重新解压完整技能。")
    verified = {}
    for name, digest in record.items():
        src = (SOURCE / name).resolve()
        if not src.is_relative_to(SOURCE) or src.is_symlink():
            raise ValueError("非法文件路径。")
        data = src.read_bytes()
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError("文件校验失败 " + name)
        verified[RENAME.get(name,name)] = data
    tools = SKILL / "assets/s3"
    hashes = json.loads((SKILL / "assets/s3.json").read_text(encoding="utf8"))
    if set(hashes)!={"build_s3.py","port_s3.py"}:
        raise ValueError("S3 适配文件清单异常。")
    for name,digest in hashes.items():
        if hashlib.sha256((tools/name).read_bytes()).hexdigest()!=digest:
            raise ValueError("S3 适配工具校验失败。")
    print("已校验", len(verified), "个项目文件。", flush=True)
    return verified


def export(folder, files, resume):
    if folder.is_relative_to(SKILL) or SKILL.is_relative_to(folder):
        raise ValueError("请使用独立工程目录。")
    if resume:
        for name, data in files.items():
            dest = folder / name
            if not dest.resolve().is_relative_to(folder) or not dest.is_file() or dest.read_bytes() != data:
                raise ValueError("工程已修改或不完整。请保留现有文件，另选新目录。")
        return
    if folder.exists():
        raise ValueError("工程已存在，请使用新目录或用 --resume 续跑相同版本。")
    folder.mkdir(parents=True)
    for name, data in files.items():
        dest = folder / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)
    print("已导出直连源码到", folder, flush=True)


def main():
    ap = argparse.ArgumentParser(allow_abbrev=False)
    ap.add_argument("--out",type=Path)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--resume",action="store_true")
    ap.add_argument("--prepare",action="store_true")
    ap.add_argument("--build",choices=["idf","wsl"])
    ap.add_argument("--install-robot",action="store_true")
    ap.add_argument("--no-launch",action="store_true")
    ap.add_argument("--board",choices=["c3","s3"],default="c3")
    ap.add_argument("--profile",type=Path,help="S3 已核实接线的 JSON 文件")
    args = ap.parse_args()
    s3 = args.board=="s3"
    if s3 and args.install_robot:
        ap.error("S3 只生成和编译适配工程，不能调用 C3 一键安装。")
    if not s3 and args.profile:
        ap.error("传入接线文件时必须明确选择 --board s3。")
    files = check_files()
    if s3:
        if args.profile is None:
            ap.error("S3 需要 --profile 指定按 references/s3.md 核对的接线资料。")
        import importlib.util
        sys.dont_write_bytecode = True
        folder = SKILL / "assets/s3"
        spec = importlib.util.spec_from_file_location("adapter",folder/"port_s3.py")
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        profile = json.loads(args.profile.read_text(encoding="utf-8-sig"))
        files = module.generate(files,profile)
        for name in ("port_s3.py","build_s3.py"):
            files[name] = (folder/name).read_bytes()
        print("S3 接线模板通过静态检查。仍需核对实际接线，不自动烧录。")
    if args.check:
        return
    if not args.out or (args.build and not args.prepare):
        ap.error("需要指定 --out。编译时还需 --prepare。")
    if args.install_robot and (args.no_launch or not args.build):
        ap.error("安装必须显式选择 --prepare --build idf 或 wsl，不能与 --no-launch 同用。")
    root = args.out.resolve()
    export(root,files,args.resume)
    if not args.prepare:
        return
    if sys.platform != "win32" or sys.version_info[:2] != (3,11) or sys.maxsize <= 2**32:
        raise ValueError("请在 Windows 端用 Python 3.11 x64 执行 --prepare。")
    env = root / ".venv"
    py = env / "Scripts/python.exe"
    if not py.is_file():
        venv.EnvBuilder(with_pip=True).create(env)
    local = [str(py),"-B","-X","utf8"]
    def run(cmd):
        subprocess.run(cmd,cwd=root,check=True)
    print("准备项目内的烧录和串口依赖…",flush=True)
    done = subprocess.run([*local,"-m","pip","install","--no-input","--disable-pip-version-check",
                           "-r","requirements.txt"],cwd=root,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    if done.returncode:
        raise ValueError("安装依赖未完成。请检查 Python、网络和 pip 源，修复后加 --resume 继续。")
    run([*local,"-c","import esptool, serial, start; assert esptool.__version__ == '4.11.0'"])
    if not args.build:
        print("依赖已就绪，尚未编译。")
        return
    builder = "build_s3.py" if s3 else "build_c3.py"
    if args.build == "wsl":
        run(["wsl.exe","--exec","bash","-c",
             'set -e; source "$HOME/esp/esp-idf/export.sh" >/dev/null; python3 -B '+builder])
    else:
        idf = os.getenv("IDF_PYTHON_ENV_PATH")
        compiler = str(Path(idf)/"Scripts/python.exe") if idf else sys.executable
        run([compiler,"-B","-X","utf8",builder])
    if s3:
        run([*local,"-c","import build_s3 as b; b.verify(b.ROOT / 'dist')"])
        print("S3 编译和三段镜像校验通过。未连接设备，未烧录。")
        return
    run([*local,"-c","import board; board.checked_images()"])
    run([*local,"-m","unittest","discover","-s","tests","-v","-b"])
    print("本机编译和模拟验证通过，尚未访问设备。",flush=True)
    if args.install_robot:
        run([*local,"window.py","install"])


if __name__=="__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.SubprocessError) as exc:
        sys.exit("已停止，请按 references/build.md 排查。" + str(exc))
