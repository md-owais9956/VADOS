#!/usr/bin/env python3
"""
VADOS integration tests: boot real images in QEMU and drive them.

  * selftest  - boots vados-selftest.iso; the in-kernel diagnostics run and
                exit QEMU through isa-debug-exit (33 = pass).
  * console   - boots vados-console.iso and drives the shell over the serial
                port: commands, filesystem, processes, user programs,
                isolation, networking, FAT32 persistence, shutdown, reboot.
  * gui       - boots vados-gui.iso, injects keyboard and mouse input through
                the QEMU monitor (sendkey / mouse_move / mouse_button) and
                verifies the effect through the window list and the shell.

Every test either PASSes, FAILs or is reported as SKIP with the reason
(e.g. no Internet access for DNS). Nothing is counted as passed unless it
was executed and its output checked.

usage: python3 tests/integration/run_tests.py [selftest] [console] [gui] [--screens DIR]
"""
import os
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
BUILD = os.path.join(ROOT, "build")
ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
PROMPT = "IMPERIAL@VADOS] >"

results = []


def record(name, ok, detail="", skip=False):
    """ok is any truthy/falsy value; only skip=True marks a test as skipped."""
    status = "SKIP" if skip else ("PASS" if ok else "FAIL")
    results.append((status, name, detail))
    colour = {"PASS": "\x1b[32m", "FAIL": "\x1b[91m", "SKIP": "\x1b[33m"}[status]
    print(f"  {colour}[{status}]\x1b[0m {name}" + (f"  -- {detail}" if detail and status != "PASS" else ""), flush=True)
    return ok


def kvm_args():
    return ["-enable-kvm"] if os.access("/dev/kvm", os.R_OK | os.W_OK) else []


class VM:
    def __init__(self, iso, disk, tag, net=True):
        self.dir = tempfile.mkdtemp(prefix=f"vados-{tag}-")
        self.ser_path = os.path.join(self.dir, "serial.sock")
        self.mon_path = os.path.join(self.dir, "monitor.sock")
        self.log = open(os.path.join(BUILD, f"itest-{tag}.serial.log"), "wb")
        args = ["qemu-system-x86_64", "-machine", "pc", "-m", "512M", "-cpu", "max", *kvm_args(),
                "-cdrom", iso, "-boot", "d",
                "-drive", f"file={disk},format=raw,if=ide,index=0",
                "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
                "-display", "none",
                "-chardev", f"socket,id=ser0,path={self.ser_path},server=on,wait=on",
                "-serial", "chardev:ser0",
                "-monitor", f"unix:{self.mon_path},server=on,wait=off"]
        if net:
            args += ["-netdev", "user,id=net0", "-device", "rtl8139,netdev=net0"]
        self.proc = subprocess.Popen(args, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        self.ser = self._connect(self.ser_path)
        self.mon = self._connect(self.mon_path)
        self.mon.settimeout(2)
        time.sleep(0.3)
        self._mon_drain()
        self.buf = ""
        self.pending = ""

    def _connect(self, path):
        deadline = time.time() + 15
        while time.time() < deadline:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(path)
                return s
            except OSError:
                time.sleep(0.1)
        raise RuntimeError(f"cannot connect to {path}")

    # ---- serial ----
    def _pump(self, timeout):
        self.ser.settimeout(timeout)
        try:
            data = self.ser.recv(65536)
        except socket.timeout:
            return False
        except OSError:
            return False
        if not data:
            return False
        self.log.write(data)
        self.log.flush()
        # Strip ANSI codes only from complete sequences: an escape split
        # across two reads is held back until its terminator arrives.
        text = self.pending + data.decode("utf-8", "replace")
        cut = text.rfind("\x1b")
        if cut >= 0 and not re.match(r"\x1b\[[0-9;?]*[A-Za-z]", text[cut:]) and len(text) - cut < 16:
            self.pending = text[cut:]
            text = text[:cut]
        else:
            self.pending = ""
        self.buf += ANSI.sub("", text).replace("\r", "")
        return True

    def read_until(self, pattern, timeout=30):
        """Consume serial output until `pattern` (regex) appears; return text up to and including it."""
        rx = re.compile(pattern)
        deadline = time.time() + timeout
        while True:
            m = rx.search(self.buf)
            if m:
                out = self.buf[:m.end()]
                self.buf = self.buf[m.end():]
                return out
            left = deadline - time.time()
            if left <= 0:
                return None
            self._pump(min(left, 0.5))

    def send(self, text):
        for ch in text:
            self.ser.sendall(ch.encode())
            time.sleep(0.004)

    def cmd(self, line, timeout=20):
        """Run a shell command over serial; returns its output (without echo/prompt) or None on timeout."""
        self.buf = ""
        self.send(line + "\r")
        out = self.read_until(re.escape(PROMPT), timeout)
        if out is None:
            return None
        out = out[: -len(PROMPT)]
        # drop the echoed command line and the prompt prefix
        lines = out.split("\n")
        if lines and line.strip() and line.strip() in lines[0]:
            lines = lines[1:]
        if lines and lines[-1].strip().startswith("["):
            lines = lines[:-1]
        return "\n".join(lines)

    # ---- monitor ----
    def _mon_drain(self):
        try:
            while self.mon.recv(65536):
                pass
        except OSError:
            pass

    def monitor(self, command):
        self.mon.sendall((command + "\n").encode())
        time.sleep(0.15)
        self._mon_drain()

    KEYMAP = {" ": "spc", "\n": "ret", "/": "slash", "-": "minus", ".": "dot", ">": "shift-dot",
              "_": "shift-minus", "=": "equal", ",": "comma", ":": "shift-semicolon", ";": "semicolon",
              "'": "apostrophe", '"': "shift-apostrophe", "*": "shift-8", "&": "shift-7"}

    def type_keys(self, text):
        for ch in text:
            if ch in self.KEYMAP:
                key = self.KEYMAP[ch]
            elif ch.isupper():
                key = "shift-" + ch.lower()
            else:
                key = ch
            self.monitor(f"sendkey {key}")

    def key(self, combo):
        self.monitor(f"sendkey {combo}")

    def screendump(self, path_png):
        ppm = path_png[:-4] + ".ppm"
        self.monitor(f"screendump {ppm}")
        time.sleep(1.0)
        if os.path.exists(ppm):
            subprocess.run([sys.executable, os.path.join(ROOT, "tools", "ppm2png.py"), ppm, path_png], check=False)
            os.remove(ppm)
            return True
        return False

    def wait_exit(self, timeout):
        try:
            return self.proc.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            return None

    def close(self):
        if self.proc.poll() is None:
            try:
                self.mon.sendall(b"quit\n")
            except OSError:
                pass
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        for s in (self.ser, self.mon):
            try:
                s.close()
            except OSError:
                pass
        self.log.close()
        shutil.rmtree(self.dir, ignore_errors=True)


def new_test_disk(name):
    path = os.path.join(BUILD, name)
    if os.path.exists(path):
        os.remove(path)
    subprocess.run(["bash", os.path.join(ROOT, "scripts", "make-disk.sh"), path], check=True,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return path


# ---------------------------------------------------------------------------
def test_selftest():
    print("\n== selftest image ==", flush=True)
    disk = new_test_disk("itest-selftest-disk.img")
    log = os.path.join(BUILD, "itest-selftest.serial.log")
    args = ["qemu-system-x86_64", "-machine", "pc", "-m", "512M", "-cpu", "max", *kvm_args(),
            "-cdrom", os.path.join(BUILD, "vados-selftest.iso"), "-boot", "d",
            "-drive", f"file={disk},format=raw,if=ide,index=0",
            "-device", "isa-debug-exit,iobase=0xf4,iosize=0x04",
            "-netdev", "user,id=net0", "-device", "rtl8139,netdev=net0",
            "-display", "none", "-serial", f"file:{log}", "-no-reboot"]
    try:
        code = subprocess.run(args, timeout=300, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode
    except subprocess.TimeoutExpired:
        record("in-kernel self-test completes", False, "timed out after 300 s")
        return
    text = ANSI.sub("", open(log, encoding="utf-8", errors="replace").read())
    passes = len(re.findall(r"\[PASS\]", text))
    fails = re.findall(r"\[FAIL\]\s+(.*)", text)
    skips = re.findall(r"\[SKIP\]\s+(.*)", text)
    m = re.search(r"SELFTEST SUMMARY: (\d+) passed, (\d+) failed", text)
    record("in-kernel self-test completes and reports a summary", m is not None, f"qemu exit {code}")
    record(f"in-kernel self-test: {passes} checks passed, {len(fails)} failed (QEMU exit {code})",
           code == 33 and not fails and m is not None, "; ".join(fails))
    for s in skips:
        record(f"self-test: {s.strip()}", False, "skipped by the kernel", skip=True)


# ---------------------------------------------------------------------------
def test_console():
    print("\n== console image (serial shell) ==", flush=True)
    disk = new_test_disk("itest-console-disk.img")
    vm = VM(os.path.join(BUILD, "vados-console.iso"), disk, "console")
    try:
        boot = vm.read_until(re.escape(PROMPT), 120)
        record("boots to the Imperial shell prompt", boot is not None)
        if boot is None:
            return
        record("boot log reports successful initialisation", "WELCOME TO THE DARK SIDE" in boot)
        record("no kernel panic during boot", "PANIC" not in boot and "IMPERIAL ALERT" not in boot)
        time.sleep(2)  # let DHCP finish

        out = vm.cmd("help")
        record("help lists command categories", out and all(k in out for k in ("SYSTEM", "FILESYSTEM", "PROCESS", "NETWORK")))
        out = vm.cmd("about")
        record("about", out and "VADOS" in out)
        out = vm.cmd("version")
        record("version", out and re.search(r"\d+\.\d+\.\d+", out) is not None)
        out = vm.cmd("meminfo")
        record("meminfo reports memory", out and "MiB" in out)
        out = vm.cmd("cpuinfo")
        record("cpuinfo reports the CPU", out and ("vendor" in out.lower() or "cpu" in out.lower()))
        out = vm.cmd("uptime")
        record("uptime", out and re.search(r"\d", out) is not None)
        out = vm.cmd("echo Glory to the Empire")
        record("echo", out and "Glory to the Empire" in out)

        # filesystem
        vm.cmd("mkdir /tmp/itest")
        vm.cmd("cd /tmp/itest")
        out = vm.cmd("pwd")
        record("mkdir + cd + pwd", out and "/tmp/itest" in out)
        vm.cmd("touch empty.txt")
        vm.cmd("echo imperial data > data.txt")
        out = vm.cmd("cat data.txt")
        record("write with > and cat", out and "imperial data" in out)
        out = vm.cmd("ls")
        record("ls shows created files", out and "empty.txt" in out and "data.txt" in out)
        vm.cmd("rm empty.txt")
        out = vm.cmd("ls")
        record("rm deletes a file", out is not None and "empty.txt" not in out and "data.txt" in out)
        out = vm.cmd("cat /nonexistent")
        record("cat of a missing file reports an error", out and ("no such" in out.lower() or "not found" in out.lower()))
        out = vm.cmd("history")
        record("history records commands", out and "echo imperial data" in out)

        # processes
        out = vm.cmd("ps")
        record("ps lists tasks", out and "imperial-shell" in out and "droid-reaper" in out, repr(out)[:300])
        m = re.search(r"^\s*(\d+)\s+\d+\s+\S+\s+\S+\s+\d+\s+\S+\s+droid-reaper", out or "", re.M)
        if m:
            out = vm.cmd(f"kill {m.group(1)}")
            record("kill refuses to terminate a protected core task", out and "ACCESS DENIED" in out)
        else:
            record("kill refuses to terminate a protected core task", False, "could not find droid-reaper pid in ps")
        vm.cmd("counter 1000 &")
        time.sleep(1.5)
        out = vm.cmd("ps")
        m = re.search(r"^\s*(\d+)\s+\d+\s+\S+\s+user\s+.*counter", out or "", re.M)
        if m:
            pid = m.group(1)
            vm.cmd(f"kill {pid}")
            time.sleep(1.0)
            out = vm.cmd("ps")
            record("background user process can be killed", out is not None and not re.search(rf"^\s*{pid}\s.*counter", out, re.M))
        else:
            record("background user process can be killed", False, "counter not found in ps")

        # user mode
        out = vm.cmd("hello rebel scum")
        record("ring-3 program runs from /bin with arguments", out and "Greetings from user space" in out and "[rebel]" in out, repr(out)[:200])
        out = vm.cmd("faultkern")
        record("kernel-memory access from ring 3 kills only the offender", out and "IMPERIAL SECURITY" in out)
        out = vm.cmd("echo still alive")
        record("shell survives a crashing user program", out and "still alive" in out)
        out = vm.cmd("sysinfo")
        record("sysinfo (syscalls from user space)", out and "VADOS" in out)

        # network
        out = vm.cmd("ifconfig")
        record("ifconfig shows the DHCP address", out and "10.0.2.15" in out)
        out = vm.cmd("ping 10.0.2.2 3", timeout=20)
        record("ping the gateway (ICMP)", out and re.search(r"3 transmitted, [1-3] received", out) is not None, (out or "")[-200:])
        out = vm.cmd("dns example.com", timeout=20)
        if out and "has address" in out:
            record("DNS lookup over UDP", True)
            out = vm.cmd("http example.com", timeout=40)
            record("HTTP GET over the TCP client", out and "HTTP/1." in out, (out or "")[-200:])
        else:
            record("DNS lookup over UDP", False, skip=True, detail="host has no Internet/DNS access: " + (out or "").strip()[-120:])
            record("HTTP GET over the TCP client", False, "skipped: DNS unavailable", skip=True)

        # persistence
        token = f"persist-{int(time.time())}"
        vm.cmd(f"echo {token} > /disk/PERSIST.TXT")
        out = vm.cmd("sync")
        out = vm.cmd("cat /disk/PERSIST.TXT")
        record("write a file to the FAT32 disk", out and token in out)

        vm.buf = ""
        vm.send("shutdown\r")
        code = vm.wait_exit(30)
        # ACPI S5 makes QEMU exit with status 0; the isa-debug-exit fallback would give 1
        record("shutdown powers off the machine (ACPI S5)", code == 0,
               "qemu still running" if code is None else f"qemu exit status {code}")
    finally:
        vm.close()

    # host-side verification of the FAT32 image
    mt = subprocess.run(["mtype", "-i", disk, "::/PERSIST.TXT"], capture_output=True, text=True)
    record("file written by VADOS is readable by host mtools", token in mt.stdout, mt.stderr.strip())
    fsck = subprocess.run(["fsck.fat", "-n", disk], capture_output=True, text=True)
    record("fsck.fat finds no filesystem errors", fsck.returncode == 0, (fsck.stdout + fsck.stderr).strip()[-300:])

    # second boot: data survives, reboot works
    vm = VM(os.path.join(BUILD, "vados-console.iso"), disk, "console2")
    try:
        boot = vm.read_until(re.escape(PROMPT), 120)
        out = vm.cmd("cat /disk/PERSIST.TXT") if boot else None
        record("file persists across power cycles", out and token in out)
        vm.buf = ""
        vm.send("reboot\r")
        again = vm.read_until("WELCOME TO THE DARK SIDE", 120)
        record("reboot restarts the system", again is not None)
    finally:
        vm.close()


# ---------------------------------------------------------------------------
def gui_windows(vm):
    return vm.cmd("gui windows") or ""


def pointer(vm):
    m = re.search(r"pointer (\d+),(\d+)", gui_windows(vm))
    return (int(m.group(1)), int(m.group(2))) if m else None


def move_pointer(vm, x, y):
    for _ in range(6):
        p = pointer(vm)
        if p is None:
            return False
        dx, dy = x - p[0], y - p[1]
        if abs(dx) <= 2 and abs(dy) <= 2:
            return True
        # QEMU's PS/2 y axis points up
        vm.monitor(f"mouse_move {dx} {dy}")
        time.sleep(0.3)
    return False


def double_click(vm):
    """Two press/release pairs sent in one burst (well inside the 500 ms window)."""
    vm.mon.sendall(b"mouse_button 1\nmouse_button 0\nmouse_button 1\nmouse_button 0\n")
    time.sleep(0.3)
    vm._mon_drain()


def test_gui(screens):
    print("\n== desktop image (keyboard + mouse injection) ==", flush=True)
    disk = new_test_disk("itest-gui-disk.img")
    vm = VM(os.path.join(BUILD, "vados-gui.iso"), disk, "gui")
    try:
        boot = vm.read_until(re.escape(PROMPT), 120)
        record("desktop image boots", boot is not None and "IMPERIAL COMMAND CENTER ONLINE" in boot)
        if boot is None:
            return
        time.sleep(3)
        out = gui_windows(vm)
        record("desktop starts with Terminal and Core Monitor", "IMPERIAL TERMINAL" in out and "IMPERIAL CORE MONITOR" in out
               and re.search(r"IMPERIAL TERMINAL.*\[focused\]", out) is not None, out)
        if screens:
            vm.screendump(os.path.join(screens, "desktop.png"))

        # keyboard into the focused GUI terminal
        vm.type_keys("mkdir /tmp/fromgui\n")
        time.sleep(1.5)
        out = vm.cmd("ls /tmp")
        record("keyboard input reaches the GUI terminal's shell", out and "fromgui" in out, out)
        vm.type_keys("ps\n")
        time.sleep(1.5)
        if screens:
            vm.screendump(os.path.join(screens, "terminal.png"))

        # launcher via keyboard: Ctrl+Esc, Down, Enter -> Fleet Operations
        vm.key("ctrl-esc")
        time.sleep(0.8)
        out = gui_windows(vm)
        record("Ctrl+Esc opens the launcher", "launcher open" in out, out)
        if screens:
            vm.screendump(os.path.join(screens, "launcher.png"))
        vm.key("down")
        vm.key("ret")
        time.sleep(1.5)
        out = gui_windows(vm)
        record("launcher keyboard navigation opens Fleet Operations", re.search(r"FLEET OPERATIONS.*\[focused\]", out) is not None, out)
        if screens:
            vm.screendump(os.path.join(screens, "fleet.png"))

        # Alt+F4 closes the focused window
        vm.key("alt-f4")
        time.sleep(0.8)
        out = gui_windows(vm)
        record("Alt+F4 closes the focused window", "FLEET OPERATIONS" not in out, out)

        # mouse: double-click the Archives desktop icon (index 2: x 16..104, y 172..244)
        ok = move_pointer(vm, 60, 16 + 2 * 78 + 30)
        record("PS/2 mouse moves the pointer", ok, gui_windows(vm))
        double_click(vm)
        time.sleep(1.5)
        out = gui_windows(vm)
        record("double-click on a desktop icon opens Imperial Archives", "IMPERIAL ARCHIVES" in out, out)
        if screens:
            vm.screendump(os.path.join(screens, "archives.png"))

        # mouse: drag the Archives window by its title bar
        m = re.search(r"IMPERIAL ARCHIVES\s+\d+x\d+\s+at\s+(-?\d+),\s*(-?\d+)", out)
        if m:
            wx, wy = int(m.group(1)), int(m.group(2))
            move_pointer(vm, wx + 120, wy - 14)
            vm.monitor("mouse_button 1")
            time.sleep(0.3)
            vm.monitor("mouse_move -100 60")
            time.sleep(0.5)
            vm.monitor("mouse_button 0")
            time.sleep(0.8)
            out = gui_windows(vm)
            m2 = re.search(r"IMPERIAL ARCHIVES\s+\d+x\d+\s+at\s+(-?\d+),\s*(-?\d+)", out)
            record("dragging the title bar moves a window", m2 is not None and (int(m2.group(1)), int(m2.group(2))) != (wx, wy), out)
        else:
            record("dragging the title bar moves a window", False, "Archives window not found")

        # Settings -> Vader Mode toggle via keyboard
        vm.key("ctrl-esc")
        time.sleep(0.5)
        for _ in range(7):
            vm.key("down")
        vm.key("ret")
        time.sleep(1.2)
        out = gui_windows(vm)
        record("launcher opens System Configuration", re.search(r"SYSTEM CONFIGURATION.*\[focused\]", out) is not None, out)
        vm.key("spc")
        time.sleep(1.5)
        out = gui_windows(vm)
        record("Vader Mode toggles the theme", "VADER MODE" in out, out)
        if screens:
            vm.screendump(os.path.join(screens, "vader-mode.png"))
        vm.key("s")
        time.sleep(1.0)
        out = vm.cmd("cat /disk/VADOS.CFG")
        record("settings are saved to /disk/VADOS.CFG", out and "vader=1" in out, out)
        vm.key("spc")   # back to the Imperial theme for the remaining screenshots
        time.sleep(1.0)

        # remaining apps for documentation screenshots
        for idx, name in ((3, "monitor"), (5, "network"), (6, "alerts"), (4, "droids"), (8, "editor")):
            vm.key("ctrl-esc")
            time.sleep(0.4)
            for _ in range(idx):
                vm.key("down")
            vm.key("ret")
            time.sleep(1.5)
            if screens:
                vm.screendump(os.path.join(screens, f"{name}.png"))
        out = gui_windows(vm)
        record("all application windows open from the launcher",
               all(t in out for t in ("IMPERIAL CORE MONITOR", "GALACTIC NETWORK", "IMPERIAL ALERTS", "DROID CONTROL", "TEXT EDITOR")), out)
        out = vm.cmd("dmesg", timeout=30)
        errors = [l for l in (out or "").split("\n") if "[ERR" in l or "PANIC" in l]
        record("no kernel errors logged while using the desktop", out is not None and not errors,
               "dmesg timed out" if out is None else "; ".join(errors)[:300])
    finally:
        vm.close()


def main():
    wanted = [a for a in sys.argv[1:] if not a.startswith("--")]
    screens = None
    if "--screens" in sys.argv:
        screens = os.path.abspath(sys.argv[sys.argv.index("--screens") + 1])
        wanted = [w for w in wanted if w != sys.argv[sys.argv.index("--screens") + 1]]
        os.makedirs(screens, exist_ok=True)
        os.makedirs(screens, exist_ok=True)
    wanted = wanted or ["selftest", "console", "gui"]
    for iso in ("vados-selftest.iso", "vados-console.iso", "vados-gui.iso"):
        if not os.path.exists(os.path.join(BUILD, iso)):
            print(f"missing build/{iso} - run 'make test-isos' first")
            return 2
    t0 = time.time()
    if "selftest" in wanted:
        test_selftest()
    if "console" in wanted:
        test_console()
    if "gui" in wanted:
        test_gui(screens)
    p = sum(1 for r in results if r[0] == "PASS")
    f = sum(1 for r in results if r[0] == "FAIL")
    s = sum(1 for r in results if r[0] == "SKIP")
    print(f"\nINTEGRATION SUMMARY: {p} passed, {f} failed, {s} skipped ({time.time() - t0:.0f} s)")
    with open(os.path.join(BUILD, "integration-results.txt"), "w") as fh:
        for st, name, detail in results:
            fh.write(f"[{st}] {name}" + (f" -- {detail}" if detail and st != "PASS" else "") + "\n")
        fh.write(f"SUMMARY: {p} passed, {f} failed, {s} skipped\n")
    return 1 if f else 0


if __name__ == "__main__":
    sys.exit(main())
