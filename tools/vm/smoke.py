#!/usr/bin/env python3
"""Boot Kestrel headless in QEMU, drive it through the QEMU monitor and take
screenshots. Used by the team to check an image before the PO review.

usage: smoke.py OUTDIR [STEP ...]
  STEP: wait:SECONDS | shot:NAME | key:QEMU_KEY (e.g. key:ret, key:shift-a) | move:X,Y | drag:X0,Y0,X1,Y1...
        | type:TEXT (letters, digits, space . , / : - _ = on the German layout) | click:X,Y | dblclick:X,Y | rclick:X,Y | quit
KESTREL_IMG=FILE boots a private copy of the disk and keeps its changes
(default: build/vm/kestrel.img, changes discarded). KESTREL_GPU=1: the
virtio-gpu card with virgl (3D through the host's GPU). KESTREL_APPEND adds
kernel command line words (e.g. KESTREL_LOG=debug).
The VM runs at 1280x720 with a USB tablet, so click coordinates are pixels.
"""
import json, os, socket, tempfile, struct, subprocess, sys, time, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VM = os.path.join(ROOT, "build", "vm")


def read_ppm(data):
    """P6 header: magic, width, height, maxval, then ONE whitespace byte; the
    pixels may start with whitespace-valued bytes, so no split() on them."""
    fields, i = [], 0
    while len(fields) < 4:
        while data[i:i + 1].isspace():
            i += 1
        j = i
        while not data[j:j + 1].isspace():
            j += 1
        fields.append(data[i:j])
        i = j
    return int(fields[1]), int(fields[2]), data[i + 1:]


def ppm_to_png(src, dst):
    w, h, px = read_ppm(open(src, "rb").read())
    raw = b"".join(b"\0" + px[y * w * 3:(y + 1) * w * 3] for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    open(dst, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                          + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


def main():
    out = os.path.abspath(sys.argv[1])
    os.makedirs(out, exist_ok=True)
    # unix socket paths must be short (< 108 bytes)
    mon = os.path.join(tempfile.mkdtemp(prefix="kvm"), "mon")
    accel = ["-accel", "kvm", "-cpu", "host"] if os.access("/dev/kvm", os.W_OK) else ["-accel", "tcg"]
    global QEMU
    q = QEMU = subprocess.Popen(["qemu-system-x86_64", *accel, "-machine", "q35,i8042=off", "-m", "1G", "-smp", "2",
                          "-kernel", os.path.join(VM, "bzImage"),
                          "-append", "root=/dev/vda rw rootfstype=ext4 init=/system/kestrel console=ttyS0 loglevel=4 " + os.environ.get("KESTREL_APPEND", ""),
                          "-drive", ("file=%s,format=raw,if=virtio" % os.environ["KESTREL_IMG"]) if "KESTREL_IMG" in os.environ
                          else "file=%s,format=raw,if=virtio,snapshot=on" % os.path.join(VM, "kestrel.img"),
                          *(["-device", "virtio-vga-gl,edid=on,xres=1280,yres=720"] if os.environ.get("KESTREL_GPU")
                            else ["-device", "VGA,edid=on,xres=1280,yres=720"]),
                          "-nic", "user,model=virtio-net-pci", "-device", "qemu-xhci", "-device", "usb-tablet", "-device", "usb-kbd",
                          "-serial", "file:" + os.path.join(out, "serial.log"),
                          "-display", "egl-headless" if os.environ.get("KESTREL_GPU") else "none", "-no-reboot",
                          "-monitor", "unix:%s,server=on,wait=off" % mon,
                          "-qmp", "unix:%s,server=on,wait=off" % (mon + ".qmp")])
    for _ in range(100):
        if os.path.exists(mon):
            break
        time.sleep(0.05)
    s = socket.socket(socket.AF_UNIX)
    for _ in range(100):
        try:
            s.connect(mon)
            break
        except OSError:
            time.sleep(0.05)
    s.settimeout(0.3)

    def cmd(c):
        s.sendall((c + "\n").encode())
        time.sleep(0.15)
        got = b""
        try:
            while True:
                b = s.recv(65536)
                if not b:
                    break
                got += b
        except socket.timeout:
            pass
        return got.decode(errors="replace")

    cmd("")
    qs = socket.socket(socket.AF_UNIX)
    for _ in range(100):
        try:
            qs.connect(mon + ".qmp")
            break
        except OSError:
            time.sleep(0.05)
    qf = qs.makefile("rw")
    qf.readline()  # greeting

    def qmp(execute, **args):
        qf.write(json.dumps({"execute": execute, "arguments": args} if args else {"execute": execute}) + "\n")
        qf.flush()
        while True:  # skip asynchronous events
            r = json.loads(qf.readline())
            if "return" in r or "error" in r:
                return r

    qmp("qmp_capabilities")

    def pointer(x, y, btn=None):
        ev = [{"type": "abs", "data": {"axis": "x", "value": x * 0x7FFF // 1279}},
              {"type": "abs", "data": {"axis": "y", "value": y * 0x7FFF // 719}}]
        qmp("input-send-event", events=ev)
        time.sleep(0.05)
        if btn is not None:
            for down in (True, False):
                qmp("input-send-event", events=[{"type": "btn", "data": {"down": down, "button": btn}}])
                time.sleep(0.05)
    for step in sys.argv[2:]:
        op, _, arg = step.partition(":")
        if op == "wait":
            time.sleep(float(arg))
        elif op == "shot":
            ppm = os.path.join(out, arg + ".ppm")
            said = cmd("screendump " + ppm)
            for _ in range(100):  # until QEMU has written all of it
                time.sleep(0.1)
                try:
                    w, h, px = read_ppm(open(ppm, "rb").read())
                    if len(px) >= w * h * 3:
                        break
                except (OSError, ValueError, IndexError):
                    pass
            if not os.path.exists(ppm):
                sys.exit("smoke: no screenshot: " + said.strip())
            ppm_to_png(ppm, os.path.join(out, arg + ".png"))
            os.unlink(ppm)
        elif op == "key":
            cmd("sendkey " + arg)
        elif op == "type":
            # QEMU key names are physical (US) keys; Kestrel applies the German layout
            de = {" ": "spc", ".": "dot", ",": "comma", "/": "shift-7", ":": "shift-dot",
                  "-": "slash", "_": "shift-slash", "=": "shift-0", "y": "z", "z": "y",
                  "@": "ctrl-alt-q", "<": "less", ">": "shift-less", "|": "ctrl-alt-less",
                  "$": "shift-4", "?": "shift-minus", "'": "shift-backslash", '"': "shift-2",
                  ";": "shift-comma", "~": "ctrl-alt-bracket_right", "*": "shift-bracket_right",
                  "&": "shift-6", "!": "shift-1", "(": "shift-8", ")": "shift-9",
                  "ü": "bracket_left", "ö": "semicolon", "ä": "apostrophe", "ß": "minus"}
            for ch in arg:
                if ch.isupper():
                    k = "shift-" + de.get(ch.lower(), ch.lower())
                else:
                    k = de.get(ch, ch)
                cmd("sendkey " + k)
        elif op in ("click", "dblclick", "rclick"):
            x, y = (int(v) for v in arg.split(","))
            pointer(x, y, "right" if op == "rclick" else "left")
            if op == "dblclick":
                time.sleep(0.1)
                pointer(x, y, "left")
        elif op == "move":
            x, y = (int(v) for v in arg.split(","))
            pointer(x, y)
        elif op == "drag":  # drag:X0,Y0,X1,Y1[,X2,Y2...] with the left button held
            pts = [int(v) for v in arg.split(",")]
            pointer(pts[0], pts[1])
            qmp("input-send-event", events=[{"type": "btn", "data": {"down": True, "button": "left"}}])
            for i in range(2, len(pts), 2):
                x0, y0, x1, y1 = pts[i - 2], pts[i - 1], pts[i], pts[i + 1]
                for t in range(1, 9):
                    pointer(x0 + (x1 - x0) * t // 8, y0 + (y1 - y0) * t // 8)
            qmp("input-send-event", events=[{"type": "btn", "data": {"down": False, "button": "left"}}])
            time.sleep(0.05)
        elif op == "raw":
            cmd(arg)
        elif op == "quit":
            break
        else:
            print("unknown step: " + step, file=sys.stderr)
            break
    try:
        cmd("quit")
    except OSError:
        pass  # the VM already powered off
    q.wait(timeout=10)
    print(open(os.path.join(out, "serial.log"), errors="replace").read()[-3000:])


QEMU = None

if __name__ == "__main__":
    try:
        main()
    finally:  # a step that failed must not leave the VM running (it holds the disk)
        if QEMU and QEMU.poll() is None:
            QEMU.kill()
            QEMU.wait()
