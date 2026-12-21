"""Build an isolated direct-voice S3 project from an explicitly reviewed wiring map."""
import hashlib
import json
import re

PINS = ("bclk","ws","mic_data","amp_data","sda","scl","touch")
FOLLOW = ("ir_left","ir_right","pan","tilt")
# Conservative subset from the relay port. Excludes straps, USB, UART0 and memory buses.
POOL = (set(range(1,19)) - {3}) | {21,38,39,40,41,42,47,48}
GPIO = set(range(22)) | set(range(26,49))


def profile_tag(d):
    return hashlib.sha256(json.dumps(d,sort_keys=True).encode()).hexdigest()[:16]


def validate(d):
    fixed = {"target":"esp32s3","flash_mode":"dio","usb":"serial-jtag",
             "mic":"INMP441","mic_channel":"left","amp":"MAX98357A",
             "display":"SSD1306-128x64","touch":"TTP223-active-high"}
    if not isinstance(d,dict) or set(d)!=set(fixed)|{"board","flash_mb","psram_mb","pins","reserved","follow"}:
        raise ValueError("请按 references/s3.md 补齐板型、容量、接线及板载占用。不要提供密钥。")
    if not isinstance(d["board"],str) or d["board"].strip().lower() in ("","s3","esp32-s3","esp32s3","unknown","未知"):
        raise ValueError("需要明确开发板具体型号和版本。")
    for k,v in fixed.items():
        if d[k]!=v:
            raise ValueError("本模板无法处理该配置，请先独立适配 "+k)
    if type(d["flash_mb"])!=int or d["flash_mb"] not in (4,8,16):
        raise ValueError("核实 4/8/16 MB Flash。")
    if type(d["psram_mb"])!=int or d["psram_mb"] not in (0,2,4,8,16,32):
        raise ValueError("核实 PSRAM 容量，无 PSRAM 时填写 0。")
    p=d["pins"]
    if not isinstance(p,dict) or set(p)!=set(PINS):
        raise ValueError("需要音频、屏幕和摸头的七个引脚。")
    f=d["follow"]
    if f is not None and (not isinstance(f,dict) or set(f)!=set(FOLLOW)):
        raise ValueError("跟手需两路红外和两路舵机，未启用请填 null。")
    reserved=d["reserved"]
    if not isinstance(reserved,list) or any(type(v)!=int or v not in GPIO for v in reserved):
        raise ValueError("请提供已核对的板载占用 GPIO 列表。")
    pins={**p,**(f or {})}
    for signal,value in pins.items():
        if type(value)!=int or value not in POOL or value in reserved:
            raise ValueError(signal+" 引脚未确认、保留、板载占用或超出模板范围。")
    if len(set(pins.values()))!=len(pins):
        raise ValueError("音频、屏幕、摸头、红外和舵机的引脚不能重复。")
    return pins


def once(text,old,new):
    if text.count(old)!=1:
        raise ValueError("源文件与适配模板不一致，请核对版本。")
    return text.replace(old,new,1)


def generate(base,d):
    p=validate(d)
    tag=profile_tag(d)
    files={k:v for k,v in base.items() if k.startswith("firmware/") or k in
           ("requirements.txt",".gitignore","window.py","start.py","pairing.py")}
    def read(name):
        return base[name].decode("utf8").replace("\r\n","\n")
    def put(name,s):
        files[name]=s.encode("utf8")
    put("target.txt","s3\n")
    put("board.json",json.dumps(d,ensure_ascii=False,indent=2)+"\n")
    cm="firmware/CMakeLists.txt"
    body=once(read(cm),'set(IDF_TARGET "esp32c3")','set(IDF_TARGET "esp32s3")')
    body=once(body,"0.1.8-c3","0.1.8-s3")
    put(cm,once(body,"project(paperbot_direct)","project(paperbot_direct_s3)"))
    mb=d["flash_mb"]
    defaults="firmware/sdkconfig.defaults"
    body=once(read(defaults),"FLASHSIZE_4MB=y",f"FLASHSIZE_{mb}MB=y")
    # Preserve the C3 scheduling model. Do not guess external RAM type/mode.
    put(defaults,body+"\nCONFIG_FREERTOS_UNICORE=y\nCONFIG_ESPTOOLPY_FLASHMODE_DIO=y\nCONFIG_ESPTOOLPY_FLASHFREQ_80M=y\n")
    nvs=mb*1024*1024-0x20000
    layout="firmware/partitions.csv"
    csv=once(read(layout),"0x3d0000",hex(nvs-0x10000))
    put(layout,once(csv,"0x3e0000",hex(nvs)))
    for name,mapping in {"audio.c":{"bclk":"bclk","ws":"ws","din":"mic_data","dout":"amp_data"},
                         "oled.cpp":{"sda_io_num":"sda","scl_io_num":"scl"}}.items():
        rel="firmware/main/"+name
        body=read(rel)
        for field,signal in mapping.items():
            body,n=re.subn(r"(\."+field+r"\s*=\s*GPIO_NUM_)\d+",lambda m:m[1]+str(p[signal]),body)
            if n!=1:
                raise ValueError("外设模板版本不匹配。")
        put(rel,body)
    main="firmware/main/main.c"
    body,count=re.subn(r"\bGPIO_NUM_2\b","GPIO_NUM_"+str(p["touch"]),read(main))
    if count!=2:
        raise ValueError("摸头引脚读取与初始化需要同时适配。")
    put(main,once(body,r'if (!strcmp(line,"DIRECT?")) say("PAPERBOT-DIRECT/1\n");',
        'if (!strcmp(line,"S3?")) say("PAPERBOT-S3/'+tag+'\\n");'))
    follow="firmware/main/follow.cpp"
    if d["follow"] is None:
        put(follow,'extern "C" void follow_quiet(void) {}\nextern "C" void follow_start(void) {}\n')
    else:
        body=once(read(follow),"CONFIG_IDF_TARGET_ESP32C3","CONFIG_IDF_TARGET_ESP32S3")
        for field,signal in zip(("left","right","pan","tilt"),FOLLOW):
            body,n=re.subn(r"(\b"+field+r"\s*=\s*GPIO_NUM_)\d+",lambda m:m[1]+str(p[signal]),body)
            if n!=1:
                raise ValueError("跟手模板版本不匹配。")
        put(follow,body)
    # Provisioning and status only. Do not export the C3 flasher or build command.
    usb=read("board.py")
    put("board.py","from dataclasses import dataclass, field\nimport time\n\n"+
        usb[usb.index("class Stop"):usb.index("def checked_images")]+
        usb[usb.index("@dataclass"):usb.index("def private_call")])
    start=read("start.py")
    start=start[:start.index('    if mode=="install":')]+start[start.index("    target=board.wait_for_usb()"):]
    start=start[:start.index('    if mode=="install":')]+start[start.index("    body=collect()"):]
    put("start.py",once(start,'pairing.provision(target,body,mode=="install")','pairing.provision(target,body)'))
    window=read("window.py")
    window=window[:window.index('    if mode == "install"')]+window[window.index("    # A fresh"):]
    put("window.py",once(window,'"install": "安装直连版", ',"").replace("install、wifi 或 status","wifi 或 status"))
    pair=read("pairing.py").replace("C3 direct USB","S3 direct USB")
    pair=once(pair,r'wire.write(b"\nDIRECT?\n")',r'wire.write(b"\nS3?\n")')
    pair=once(pair,'rb"PAPERBOT-[A-Z-]+/[0-9]+"','rb"PAPERBOT-[A-Z0-9-]+/[0-9a-f]+"')
    put("pairing.py",once(pair,'b"PAPERBOT-DIRECT/1"','b"PAPERBOT-S3/'+tag+'"'))
    return files
