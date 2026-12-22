"""Load one new light, one careful step at a time. Run it with ESP-IDF's python.

  python load_light.py check               only looks: is this a new, unlocked board that fits?
  python load_light.py trial               loads the plain, UNLOCKED version, to test the screen and buttons
  python load_light.py lock NAME --forever loads NAME's signed version. The board locks itself on its next
                                           start and that can NEVER be undone. Only works on the board that
                                           was just trialled.
Use NAME "plain" for the version without a person. Board IDs are never printed.
"""
import hashlib, re, subprocess, sys, time
from pathlib import Path
import serial
from serial.tools import list_ports

ROOT = Path(__file__).resolve().parent.parent
FW = ROOT / "firmware"
TRIAL_NOTE = FW / "build-open" / "last-trial.txt"      # fingerprint of the board that passed the trial
BOOT = FW / "build-secure" / "bootloader" / "bootloader-2key.bin"
APP_MAX = 0x100000


class Stop(Exception):
    pass


def hide(text):
    return re.sub(r"(?i)\b([0-9a-f]{2}[:-]){5,7}[0-9a-f]{2}\b", "[hidden]", text)


def tool(module, *args, ok=True):
    r = subprocess.run([sys.executable, "-m", module, *map(str, args)], capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=120)
    out = r.stdout + r.stderr
    if ok and r.returncode:
        raise Stop(f"{module} failed:\n" + "\n".join(hide(out).strip().splitlines()[-4:]))
    return out


def find_port():
    ports = [p.device for p in list_ports.comports() if (p.vid, p.pid) == (0x303A, 0x1001)]
    if len(ports) != 1:
        raise Stop(f"I see {len(ports)} boards plugged in. I need exactly one.")
    return ports[0]


def esptool(port, *args, fast=False, after="hard-reset"):
    speed = ["-b", "460800"] if fast else ["--no-stub"]
    return tool("esptool", "--chip", "esp32c6", "-p", port, *speed, "--after", after, *args)


def security(port):
    s = esptool(port, "get-security-info")
    return {"locked": "Secure Boot: Enabled" in s, "open": "Secure Boot: Disabled" in s,
            "purposes": re.findall(r"BLOCK_KEY\d - (\S+)", s), "jtag_off": "JTAG: Permanently Disabled" in s,
            "download_locked": "Secure Download Mode" in s, "slot2_off": "Secure Boot Key2 is Revoked" in s,
            "no_flash_enc": "Flash Encryption: Disabled" in s}


def check(port):
    s = security(port)
    if s["locked"] or s["download_locked"]:
        raise Stop("This board is already locked. Nothing was changed.")
    if not s["open"] or len(s["purposes"]) != 6 or any(p != "USER/EMPTY" for p in s["purposes"]):
        raise Stop("This board's security settings aren't factory fresh. Nothing was changed.")
    f = esptool(port, "flash-id")
    size = re.search(r"flash size:\s*(\S+)", f, re.I)
    mac = re.search(r"(?i)MAC:\s*((?:[0-9a-f]{2}:){5,7}[0-9a-f]{2})", f)
    if not size or not mac:
        raise Stop("I couldn't read the board's memory size. Nothing was changed.")
    if size.group(1) != "8MB":     # the firmware is built for 8 MB; a smaller board might not start once locked
        raise Stop(f"This board has {size.group(1)} of memory, not 8MB. It needs its own build. Nothing was changed.")
    print("OK: new board, unlocked, 8MB, all key slots empty.")
    return hashlib.sha256(mac.group(1).lower().encode()).hexdigest()


def ask(port, cmd, wait=2.0):
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.dtr, s.rts = port, 115200, 0.2, False, False
    s.open()
    try:
        time.sleep(0.5); s.reset_input_buffer(); s.write((cmd + "\n").encode()); s.flush()
        end = time.time() + wait
        while time.time() < end:
            line = s.readline().decode(errors="replace").strip()
            if line:
                return line
        return ""
    finally:
        s.close()


def wait_for_light(seconds):
    end = time.time() + seconds
    while time.time() < end:
        try:
            port = find_port()
            a = ask(port, "PING")
            if a.startswith("PONG BusyESP"):
                return port, a
        except (Stop, serial.SerialException):
            pass
        time.sleep(1)
    raise Stop("The light didn't answer after loading. Don't load anything else on it yet.")


def digests(path):
    out = tool("espsecure", "signature-info-v2", path)
    return [d.replace(" ", "") for d in re.findall(r"Public key digest for block \d: ([0-9a-f ]+)", out)]


def signed_files(name):
    d = FW / ("build-secure" if name == "plain" else f"build-secure-{name}")
    app, table = d / "busyesp.bin", d / "partition_table" / "partition-table.bin"
    for f in (BOOT, app, table):
        if not f.exists():
            raise Stop(f"{f} is missing.")
    if app.stat().st_size > APP_MAX:
        raise Stop("That version is too big for the board.")
    conf = (d / "sdkconfig").read_text(encoding="utf-8")
    for need in ("CONFIG_SECURE_BOOT_V2_ENABLED=y", "CONFIG_SECURE_ENABLE_SECURE_ROM_DL_MODE=y", 'CONFIG_ESPTOOLPY_FLASHSIZE="8MB"'):
        if need not in conf:
            raise Stop(f"The build is missing {need}.")
    if re.search(r"LIGHT_USBTEST|LIGHT_BENCH", (d / "compile_commands.json").read_text(encoding="utf-8")):
        raise Stop("That build has test code in it.")
    boot, sig = digests(BOOT), digests(app)
    if len(set(boot)) != 2 or sig != boot[:1]:
        raise Stop("The signatures don't match up: the boot file needs both keys and the app needs the main one.")
    return app, table


def main(a):
    step = a[0] if a else ""
    if step == "check":
        check(find_port())
    elif step == "files":            # checks the signed files only, no board needed
        for name in a[1:]:
            signed_files(name); print(f"OK: {name}'s files are signed and ready.")
    elif step == "trial":
        d = FW / "build-open"
        for f in ("sdkconfig", "busyesp.bin", "bootloader/bootloader.bin", "partition_table/partition-table.bin"):
            if not (d / f).exists():
                raise Stop("The trial version hasn't been built yet (firmware/build-open).")
        if re.search(r"^CONFIG_SECURE_(BOOT|BOOT_V2_ENABLED|FLASH_ENC_ENABLED|ENABLE_SECURE_ROM_DL_MODE|DISABLE_ROM_DL_MODE)=y",
                     (d / "sdkconfig").read_text(encoding="utf-8"), re.M):
            raise Stop("The trial build has locking turned on. Not loading it.")
        port = find_port(); board = check(port)
        esptool(port, "write-flash", "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "keep",
                "0x0", d / "bootloader" / "bootloader.bin", "0x8000", d / "partition_table" / "partition-table.bin",
                "0x10000", d / "busyesp.bin", fast=True)
        port, answer = wait_for_light(25)
        if security(port)["locked"]:
            raise Stop("The board says it's locked after a trial. That shouldn't happen.")
        port, _ = wait_for_light(25); ask(port, "DEMO")
        TRIAL_NOTE.write_text(board)
        print(f"OK: the light answered ({answer}), it's still unlocked, and the demo is running.")
    elif step == "lock" and len(a) == 3 and a[2] == "--forever":
        app, table = signed_files(a[1])
        port = find_port(); board = check(port)
        if not TRIAL_NOTE.exists() or TRIAL_NOTE.read_text().strip() != board:
            raise Stop("This isn't the board that just passed the trial. Nothing was changed.")
        esptool(port, "write-flash", "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "keep",
                "0x0", BOOT, "0x8000", table, "0x10000", app, fast=True)
        TRIAL_NOTE.unlink()
        time.sleep(8)                # the first start does the locking; leave it alone
        port, answer = wait_for_light(40)
        s = security(port)
        good = (s["locked"] and s["download_locked"] and s["jtag_off"] and s["slot2_off"] and s["no_flash_enc"]
                and s["purposes"][:2] == ["SECURE_BOOT_DIGEST0", "SECURE_BOOT_DIGEST1"])
        port, _ = wait_for_light(25); ask(port, "DEMO")
        if not good:
            raise Stop(f"It runs, but the lock isn't what I expected: {s}")
        print(f"OK: {a[1]}'s light answered ({answer}), and it's locked: only your key can update it. Demo running.")
    else:
        print(__doc__); return 2
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except Stop as e:
        print("STOPPED:", e); sys.exit(1)
