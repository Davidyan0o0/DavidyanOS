"""Exercise the BIOS boot and keyboard shell on a disposable copy of os.img."""

import argparse
import json
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import tempfile
import time

from build import FS_LBA, FS_END as FS_LIMIT, KERNEL_LBA, MAX_KERNEL_SECTORS, SECTOR, boot_stages, write_image


VBE_MIRROR = 0x10000  # Loader bounce buffer reused by drivers/video/vga.c


def qmp(vm, command, **args):
    vm.stdin.write(json.dumps({"execute": command, "arguments": args}) + "\n")
    vm.stdin.flush()
    for line in vm.stdout:
        reply = json.loads(line)
        if "error" in reply:
            raise RuntimeError(reply["error"])
        if "return" in reply:
            return reply["return"]
    raise RuntimeError("QEMU exited unexpectedly")


def key(vm, code):
    qmp(vm, "send-key", keys=[{"type": "qcode", "data": code}], **{"hold-time": 10})
    time.sleep(0.025)


def type_text(vm, text):
    for char in text:
        key(vm, {" ": "spc", ".": "dot", "/": "slash", "\n": "ret"}.get(char, char))


def type_command(vm, command):
    type_text(vm, command + "\n")


def screen_text(vm, disk):
    if not getattr(vm, "vbe", None):
        qmp(vm, "pmemsave", val=0x6000, size=16, filename="video.bin")
        info = struct.unpack("<4sHHHHI", (disk.parent / "video.bin").read_bytes())
        if info[0] == b"VBE1":
            vm.vbe = info[1:]
    qmp(vm, "pmemsave", val=VBE_MIRROR if getattr(vm, "vbe", None) else 0xb8000,
        size=4000, filename="vga.bin")
    chars = (disk.parent / "vga.bin").read_bytes()[::2].decode("cp437")
    return "\n".join(chars[i:i+80].rstrip() for i in range(0, 2000, 80)).rstrip()


def expect_output(vm, disk, command, *expected):
    prompt = "DavidyanOS> " + command + "\n"
    deadline = time.monotonic() + 15
    while True:
        screen = screen_text(vm, disk)
        if screen.endswith("DavidyanOS>") and (not command or prompt in screen):
            break
        if time.monotonic() > deadline:
            raise AssertionError(f"No shell prompt after {command!r}:\n{screen}")
        time.sleep(0.05)
    output = screen.rsplit(prompt, 1)[-1]
    for text in expected:
        if text not in output:
            raise AssertionError(f"{command!r}: expected {text!r}, got:\n{output}")
    print(f"PASS: {command or 'boot'}", flush=True)
    return output


def check_memory(vm, disk):
    type_command(vm, "mem")
    output = expect_output(vm, disk, "mem", "mapped kernel pages:")
    pages = int(re.search(r"mapped kernel pages: (\d+)", output).group(1))
    if not hasattr(vm, "baseline_pages"):
        vm.baseline_pages = pages
    elif pages != vm.baseline_pages:
        raise AssertionError(f"Mapped pages changed from {vm.baseline_pages} to {pages}")


def boot(disk, checks, hardware=None, shell=True):
    args = ["qemu-system-i386", "-display", "none", "-vga", "std", "-serial", "none", *(hardware or ["-nic", "none"]),
            "-no-reboot", "-qmp", "stdio", "-drive", f"format=raw,file={disk.name}"]
    with subprocess.Popen(args, cwd=disk.parent, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as vm:
        try:
            qmp(vm, "qmp_capabilities")
            for check in ([("", "DavidyanOS>")] if shell else []) + checks:
                if callable(check):
                    check(vm, disk)
                    continue
                command, expected = check
                if command:
                    type_command(vm, command)

                expect_output(vm, disk, command, expected)
        finally:
            if vm.poll() is None:
                try:
                    # Keep stdin open until QEMU has processed the quit request.
                    vm.stdin.write('{"execute":"quit"}\n')
                    vm.stdin.flush()
                    vm.wait(timeout=10)
                except subprocess.TimeoutExpired:
                    vm.kill()
                    raise
            if vm.returncode:
                raise RuntimeError(f"QEMU exited with status {vm.returncode}")
        return getattr(vm, "edited", False)


def test_shutdown(vm, disk):
    type_command(vm, "shutdown")
    try:
        vm.wait(timeout=7)
    except subprocess.TimeoutExpired:
        raise AssertionError(f"Guest did not power off:\n{screen_text(vm, disk)}") from None
    # With -no-reboot a triple fault would also exit QEMU with status zero.
    events = [json.loads(line) for line in vm.stdout]
    if not any(e.get("event") == "SHUTDOWN" and e["data"]["reason"] == "guest-shutdown" for e in events):
        raise AssertionError(f"Expected ACPI power-off, got {events}")
    print("PASS: ACPI shutdown", flush=True)


FS_START, FS_END = FS_LBA*SECTOR, FS_LIMIT*SECTOR


def test_loader(directory):
    # Use a different pattern per sector to catch wraparound or repeated chunks.
    payload = bytearray().join(struct.pack("<I", i)*(SECTOR//4) for i in range(MAX_KERNEL_SECTORS))
    payload[:4] = b"\xfa\xf4\xeb\xfd"  # cli; hlt; jmp back to hlt
    # 2 MiB fits 800x600x32, but not an extra 64 rows for display panning.
    stages = boot_stages(directory, len(payload), 800)
    disk = directory / "loader.img"
    disk.write_bytes(stages+payload)

    def verify(vm, disk):
        deadline = time.monotonic()+10
        while True:
            regs = qmp(vm, "human-monitor-command", **{"command-line": "info registers"})
            if "EIP=00100002" in regs and "HLT=1" in regs:
                break
            if time.monotonic() > deadline:
                raise AssertionError(f"High kernel entry not reached: {regs}")
            time.sleep(0.05)
        qmp(vm, "pmemsave", val=0x100000, size=len(payload), filename="kernel.ram")
        if (directory / "kernel.ram").read_bytes() != payload:
            raise AssertionError("High kernel image differs from disk")
        print("PASS: full 1 MiB kernel payload at 0x100000")
        qmp(vm, "pmemsave", val=0x6000, size=8, filename="video.bin")
        if struct.unpack("<4sHH", (directory / "video.bin").read_bytes()) != (b"VBE1", 800, 600):
            raise AssertionError("800x600 should not require offscreen video memory")
        print("PASS: 800x600 VBE with 2 MiB VRAM")

    boot(disk, [verify], hardware=["-nic", "none", "-global", "VGA.vgamem_mb=2"], shell=False)


def mouse(vm, width, height):
    cursor = [width//2, height//2]

    def move(x, y):
        # Split large displacements so a single PS/2 packet never saturates.
        while max(abs(x-cursor[0]), abs(y-cursor[1])) > 120:
            move((x+cursor[0])//2, (y+cursor[1])//2)
        qmp(vm, "input-send-event", events=[
            {"type": "rel", "data": {"axis": "x", "value": x-cursor[0]}},
            {"type": "rel", "data": {"axis": "y", "value": y-cursor[1]}}])
        cursor[:] = x, y
        time.sleep(0.06)

    def button(down):
        qmp(vm, "input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}}])
        time.sleep(0.06)

    def click(x, y):
        move(x, y)
        button(True)
        button(False)

    return move, button, click


def test_desktop(vm, disk, edit=False):
    indexed = VBE_MIRROR if getattr(vm, "vbe", None) else 0xa0000

    def expect(x, y, color):
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            qmp(vm, "pmemsave", val=indexed+y*320+x, size=1, filename="pixels.bin")
            actual = (disk.parent / "pixels.bin").read_bytes()[0]
            if actual == color:
                return
            time.sleep(0.05)
        raise AssertionError(f"Desktop at {x},{y}: expected {color}, got {actual}")

    move, button, click = mouse(vm, 320, 200)
    type_command(vm, "desktop legacy")
    # A blue title bar indicates the focused window. Start at (160,100).
    expect(200, 59, 243)
    if edit:
        click(245, 65)              # DiskFS, starting in /notes
        click(194, 94)              # sub/
        click(203, 158)             # + New
        type_text(vm, "desk.txt\nfirst")
        key(vm, "esc")
        expect(155, 82, 251)        # discard confirmation
        key(vm, "n")
        key(vm, "tab")
        expect(155, 139, 240)       # Saved
        click(274, 158)             # Edit
        type_text(vm, " second")
        click(274, 158)             # Save
        expect(155, 139, 240)
        key(vm, "ret")
        type_text(vm, " unwanted")
        key(vm, "esc")
        key(vm, "y")                # abandon only the last edit
    else:
        click(212, 106)             # readme.txt preview
        expect(196, 153, 243)       # Back button
        click(297, 65)              # close RAMFS, System takes focus
        expect(60, 17, 243)
        click(193, 189)             # taskbar reopens RAMFS
        expect(200, 59, 243)
        move(208, 65)
        button(True)
        move(158, 35)
        button(False)
        expect(111, 29, 243)       # title at the dragged position
    key(vm, "esc")
    deadline = time.monotonic()+3
    while not screen_text(vm, disk).endswith("DavidyanOS>"):
        if time.monotonic() > deadline:
            raise AssertionError("Desktop did not restore the text console")
        time.sleep(0.05)
    print("PASS: desktop DiskFS edit" if edit else "PASS: PS/2, preview, close, reopen, drag and Esc", flush=True)


def screen_rgb(vm, disk):
    # Inspect actual scanout, not just the firmware handoff or VGA text mirror.
    w, h = vm.vbe[:2]
    qmp(vm, "screendump", filename="screen.ppm")
    magic, dimensions, scale, rgb = (disk.parent / "screen.ppm").read_bytes().split(b"\n", 3)
    if (magic, dimensions, scale) != (b"P6", f"{w} {h}".encode(), b"255") or len(rgb)!=w*h*3:
        raise AssertionError("Unexpected QEMU framebuffer geometry")
    return rgb


def test_video(vm, disk):
    if not getattr(vm, "vbe", None):
        type_command(vm, "video")
        expect_output(vm, disk, "video", "VGA 80x25 / 320x200 fallback")
        return
    w,h = vm.vbe[:2]
    type_command(vm, "video")
    expect_output(vm, disk, "video", f"VBE {w}x{h}x32 UTF-8")
    type_command(vm, "cn")
    expect_output(vm, disk, "cn", "UTF-8: ")
    lines = screen_text(vm, disk).splitlines()
    row = next(i for i,s in enumerate(lines) if s.startswith("UTF-8: "))
    rgb = screen_rgb(vm, disk)
    if any(rgb[:w*3]):
        raise AssertionError("Text mirror overlaps the top of the visible framebuffer")
    # Distinct ink in each double-width cell excludes '?' fallback and cursor trails.
    x = (w-640)//2+7*8
    y = (h-400)//2+row*16
    masks = set()
    for column in (0,1,3,4):
        pos = y*w+x+16*column
        mask = tuple(rgb[3*(pos+r*w):3*(pos+r*w+16)] for r in range(14))
        if len(set(b"".join(mask)))<2:
            raise AssertionError("Blank VBE glyph")
        masks.add(mask)
    if len(masks)!=4:
        raise AssertionError("Chinese glyphs not distinct")
    print(f"PASS: {w}x{h} visible UTF-8 glyphs")


def test_workspace(vm, disk):
    if not getattr(vm, "vbe", None):
        return
    w,h = vm.vbe[:2]
    move, button, click = mouse(vm,w,h)
    dx,dy = (w-1024)//2, (h-768)//2

    def expect(x,y,color):
        deadline = time.monotonic()+4
        while True:
            rgb = screen_rgb(vm,disk)
            pos = (y*w+x)*3
            actual = int.from_bytes(rgb[pos:pos+3], "big")
            if actual==color:
                return
            if time.monotonic()>deadline:
                raise AssertionError(f"Pixel {x},{y}: {actual:#08x} != {color:#08x}")
            time.sleep(0.05)

    # Compare rendered ASCII against the firmware font, also for scaled digits.
    qmp(vm, "pmemsave", val=0x6400, size=2048, filename="ascii.bin")
    font = (disk.parent / "ascii.bin").read_bytes()

    def text(x,y,s,ink,scale=1):
        deadline = time.monotonic()+4
        bits = [(r,i*8+c, bool(font[16*ord(ch)+r] & (128>>c)))
                for i,ch in enumerate(s) for r in range(16) for c in range(8)]
        while True:
            rgb = screen_rgb(vm,disk)
            def lit(r,c):
                pos = ((y+scale*r)*w+x+scale*c)*3
                return rgb[pos:pos+3]==ink.to_bytes(3,"big")
            if all(lit(r,c)==on for r,c,on in bits):
                return
            if time.monotonic()>deadline:
                raise AssertionError(f"Missing desktop text {s!r} at {x},{y}")
            time.sleep(0.05)

    type_command(vm,"desktop")
    expect(0,0,0x14172d)
    click(w//2-308,h-33)
    x,y = 226+dx,154+dy
    expect(x+8,y+8,0x394caa)
    type_text(vm,"12")
    click(x+292,y+316)  # plus key
    type_text(vm,"30\n")
    text(x+282,y+82,"42",0x73efc6,2)
    move(x+60,y+18)
    button(True)
    move(x+85,y+30)
    button(False)
    expect(x+33,y+20,0x394caa)
    key(vm,"esc")
    key(vm,"2")
    x,y = 158+dx,142+dy
    expect(x+8,y+8,0x394caa)
    type_text(vm,"nhd.txt\nhello ")
    expect(x+22,y+82,0xffffff)
    click(x+472,y+418)
    key(vm,"tab")
    expect(x+22,y+82,0xdce4ef)
    type_text(vm,"\nunsaved")
    key(vm,"esc")
    expect(x+120,y+130,0x9e283d)
    key(vm,"y")
    key(vm,"5")
    x,y = 186+dx,160+dy
    expect(x+8,y+8,0x394caa)
    move(x+400,y+350)  # The previous click leaves the cursor over the button label.
    text(x+450,y+409,"DavidyanAgent",0x14172d)
    type_command(vm,"run upper desktop")
    text(x+30,y+114,"DESKTOP",0xf3f3ed)
    type_command(vm,"spawn")
    text(x+30,y+150,"Started counter task 2",0xf3f3ed)
    click(w//2,h-33)
    x,y = 298+dx,182+dy
    expect(x+8,y+8,0x394caa)
    text(x+84,y+147,"counter",0x14172d)
    type_text(vm,"2sy")
    text(x+84,y+147,"Free",0x536184)
    key(vm,"esc")
    key(vm,"esc")
    type_text(vm,"42")
    expect(0,34,0x007269)
    key(vm,"r")
    expect(0,34,0x394caa)
    key(vm,"esc")
    key(vm,"esc")
    expect_output(vm, disk, "", "DavidyanOS>")
    type_command(vm, "dfs cat hd.txt")
    expect_output(vm, disk, "dfs cat hd.txt", "hello ")
    vm.edited = True
    print(f"PASS: {w}x{h} calculator, UTF-8 notes, tasks, terminal, settings and dragging")


def test_http(vm, disk):
    with socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen(1)
        server.settimeout(5)
        port = server.getsockname()[1]
        command = f"http 10.0.2.2 {port} /notes"
        type_command(vm, command)
        conn, _ = server.accept()
        with conn:
            conn.settimeout(3)
            request = b""
            while b"\r\n\r\n" not in request and len(request)<1024:
                part = conn.recv(1024)
                if not part:
                    break
                request += part
            if not request.startswith(b"GET /notes HTTP/1.0\r\n") or f"Host: 10.0.2.2:{port}\r\n".encode() not in request:
                raise AssertionError(f"Unexpected HTTP request: {request!r}")
            body = b"Local TCP response " + b"z"*2000
            header = f"HTTP/1.0 200 OK\r\nContent-Length: {len(body)}\r\nConnection: close\r\n\r\n".encode()
            conn.sendall(header + body)
        expect_output(vm, disk, command, "HTTP/1.0 200 OK", "Local TCP response",
                      f"HTTP bytes buffered: {len(body)+len(header)} (preview truncated)")


def test_agent_ui(vm, disk):
    # This boot has no NIC. Exercise the actual request UI without sending a key.
    for command, expected in (("ai", "DavidyanAgent |"), ("ai status", "DavidyanAgent |"),
                              ("ai hello", "[AI] DavidyanAgent via HTTPS"), ("ai key", "DavidyanAgent API key")):
        type_command(vm, command)
        if command == "ai key":
            type_command(vm, "bad")
        output = expect_output(vm, disk, command, expected)
        if re.search("n[uv]idia", output, re.I):
            raise AssertionError("Provider name visible in the agent UI")


def test_tls(vm, disk, replies=("alert",)):
    # No external service or API key. Only a seeded TLS client can reach ClientHello.
    with socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen(1)
        server.settimeout(5)
        command = f"https gateway.local {server.getsockname()[1]}"
        type_command(vm, command)
        for reply in replies:
            conn, _ = server.accept()
            with conn:
                conn.settimeout(3)
                with conn.makefile("rb") as stream:
                    kind, version, size = struct.unpack("!BHH", stream.read(5))
                    hello = stream.read(size)
                    if kind != 22 or not 0x0301 <= version <= 0x0303 or hello[:1] != b"\x01" or b"gateway.local" not in hello:
                        raise AssertionError("Expected a TLS ClientHello with SNI")
                    if reply == "close":
                        conn.shutdown(socket.SHUT_WR)
                    else:
                        conn.sendall(b"\x15\x03\x03\x00\x02\x02\x28")  # fatal handshake_failure
        expected = ("Peer closed during TLS handshake" if replies[-1] == "close" else
                    "TLS handshake, certificate or record verification failed")
        expect_output(vm, disk, command, expected)


def test_network(disk):
    # QEMU user networking routes its gateway address to host loopback.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as host:
        host.bind(("127.0.0.1", 0))
        host.settimeout(5)
        port = host.getsockname()[1]

        def reply(vm, disk):
            data, peer = host.recvfrom(2048)
            if data != b"guest" or peer[0] != "127.0.0.1":
                raise AssertionError(f"Unexpected local datagram: {data!r} from {peer}")
            host.sendto(b"host reply!", peer)

        def dns(vm, disk):
            command = f"dns station.test 10.0.2.2 {port}"
            type_command(vm, command)
            query, peer = host.recvfrom(1024)
            question = b"\x07station\x04test\0\0\x01\0\x01"
            if query[12:] != question or peer[0] != "127.0.0.1":
                raise AssertionError(f"Unexpected local DNS question: {query!r}")
            # Echo the transaction and use a compressed owner name for the A record.
            answer = query[:2] + struct.pack("!HHHHH", 0x8180, 1, 1, 0, 0) + question
            answer += struct.pack("!HHHIH", 0xc00c, 1, 1, 60, 4) + socket.inet_aton("192.0.2.19")
            host.sendto(answer, peer)
            expect_output(vm, disk, command, "DNS A: 192.0.2.19")

        boot(disk, [check_memory, ("net", "hardware=ne2k"),
                    ("dhcp", "DHCP ACK: 10.0.2.26"), ("net", "ip=10.0.2.26 mask=255.255.255.0"),
                    ("ping 10.0.2.2", "icmp echo reply from 10.0.2.2: ttl="),
                    ("arp", "10.0.2.2  52:55:0a:00:02:02"),
                    ("listen 40000", "UDP socket bound"), ("sockets", "40000  udp  BOUND"),
                    (f"udp 10.0.2.2 {port} guest", "udp packet sent"), reply,
                    ("recv 40000", "UDP 11 bytes: host reply!"), ("close 40000", "Socket closed"),
                    ("recv 40000", "UDP port not bound"), ("dns localhost", "Local alias: 127.0.0.1"),
                    dns, test_http, test_tls,
                    lambda vm, disk: test_tls(vm, disk, ("close", "alert")),
                    lambda vm, disk: test_tls(vm, disk, ("close", "close")), check_memory,
                    ("link down", "net0 link down"), ("dhcp", "DHCP failed; settings unchanged"),
                    ("net", "ip=10.0.2.26"), ("ping 10.0.2.2", "network unavailable")],
             hardware=["-m", "32M", "-cpu", "qemu32,+rdrand", "-netdev", "user,id=net0,dhcpstart=10.0.2.26", "-device",
                       "ne2k_isa,netdev=net0,mac=52:54:00:12:34:56"])
    boot(disk, [("https gateway.local", "TLS needs RDRAND")],
         hardware=["-cpu", "qemu32,-rdrand", "-netdev", "user,id=net0", "-device", "ne2k_isa,netdev=net0"])

    # No explicit dhcp command: PCI NICs must acquire the non-QEMU-default
    # address, router and resolver before reaching the loopback TLS listener.
    def check_lease(vm, disk):
        type_command(vm, "net")
        expect_output(vm, disk, "net", "hardware=e1000", "ip=192.168.75.19",
                      "gateway=192.168.75.2 dns=192.168.75.3")

    for model in ("e1000", "e1000-82545em", "e1000e"):
        boot(disk, [check_memory, check_lease,
                    ("ping 192.168.75.2", "icmp echo reply"), test_tls,
                    ("link down", "net0 link down"), ("https gateway.local", "Network disabled"),
                    ("link up", "net0 link up"),
                    lambda vm, disk: qmp(vm, "set_link", name="lan", up=False),
                    ("net", "No carrier"), ("https gateway.local", "No Ethernet link"), check_memory],
             hardware=["-cpu", "qemu32,+rdrand", "-netdev", "user,id=net0,net=192.168.75.0/24,dhcpstart=192.168.75.19",
                       "-device", f"{model},netdev=net0,id=lan"])
    boot(disk, [("net", "PCI network vendor="), ("https gateway.local", "no supported NIC")],
         hardware=["-nic", "user,model=vmxnet3,restrict=on"])


def file_bytes(image, name):
    for slot in range(1, 129):
        offset = FS_START + slot*SECTOR
        field, size, used = struct.unpack_from("<24sIB", image, offset)
        if used and field.rstrip(b"\0") == name:
            blocks = struct.unpack_from("<128H", image, offset+32)
            return b"".join(image[i*SECTOR:(i+1)*SECTOR] for i in blocks if i)[:size]
    raise AssertionError(f"Missing DiskFS entry: {name!r}")


def test_migration(disk, original):
    end = (KERNEL_LBA+MAX_KERNEL_SECTORS)*SECTOR
    parts = original[:KERNEL_LBA*SECTOR], original[KERNEL_LBA*SECTOR:end], {}
    old = bytearray(len(original))
    old[:2*SECTOR] = original[:2*SECTOR]
    for lba in (256, 1024):
        image = old.copy()
        start = lba*512
        struct.pack_into("<II24sII", image, start, 0x44534631, 1, b"old/notes", 7, 1)
        image[start+512:start+519] = b"carried"
        disk.write_bytes(image)
        write_image(disk, *parts)
        upgraded = disk.read_bytes()
        write_image(disk, *parts)
        if upgraded != disk.read_bytes() or upgraded[:end] != original[:end]:
            raise AssertionError("DiskFS migration changed kernel bytes or was not repeatable")
        boot(disk, [("dfs cat /old/notes", "carried")])
        print(f"PASS: DiskFS v1 migration from LBA {lba}")

    # v2's second bank is live. Extend beyond the old limit via the real ATA driver.
    header = 1024*SECTOR
    struct.pack_into("<IIII", old, header, 0x44534631, 2, 64, 8193)
    struct.pack_into("<24sIBBBB", old, header+SECTOR, b"large", 8192, 1, 0, 0, 1)
    bank = header + 5*SECTOR + 8192
    old[bank:bank+8192] = b"x"*8192
    disk.write_bytes(old)
    write_image(disk, *parts)
    boot(disk, [("dfs add large abc", "disk file written"),
                ("dfs cp large clone", "Copied 8195 bytes"),
                ("dfs rm large", "disk file deleted"),
                ("dfs space", "free bytes: 6216704")])
    if file_bytes(disk.read_bytes(), b"clone") != b"x"*8192+b"abc":
        raise AssertionError("DiskFS v2 migration or v3 block reuse changed data")
    old[FS_START+1000] = 1
    disk.write_bytes(old)
    try:
        write_image(disk, *parts)
    except ValueError:
        if disk.read_bytes()!=old:
            raise AssertionError("Failed migration modified source")
    else:
        raise AssertionError("Migration overwrote occupied sectors")
    print("PASS: v2 migration, dynamic blocks, conflicting destination protection")


def test_programs(disk, edited):
    if not file_bytes(disk.read_bytes(), b"hello.elf").startswith(b"\x7fELF\x01\x01"):
        raise AssertionError("Missing ELF32 application")
    checks = []
    if edited:
        if file_bytes(disk.read_bytes(), b"hd.txt") != "hello \u4f60\u597d\u4e16\u754c".encode():
            raise AssertionError("UTF-8 Notepad save or discard mismatch")
        checks.append(("dfs cat hd.txt", "hello ? ? ? ?"))
    boot(disk, [*checks, check_memory, ("dfs cp /bin/hello.elf /other.elf", "Copied"),
                ("run /other.elf guest", " guest\n"),
                ("run write /bin/hello.elf bad", "Write denied"),
                ("dfs write /bin/hello.elf bad", "binary file, not text"),
                ("run write /note.txt hello disk", "Wrote 10 bytes"),
                ("run read /note.txt", "hello disk"), ("dfs cat /note.txt", "hello disk"),
                ("run /note.txt", "Invalid ELF"), ("run fault", "User exception 14 at 0x00100000"),
                ("run mem", "Memory test passed"), ("run ipc", "IPC reply: pong, child status=42"),
                check_memory])
    boot(disk, [("run /other.elf", "Hello from Ring 3"), ("run read /note.txt", "hello disk")])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", nargs="?", default=Path(__file__).resolve().parents[1] / "out/os.img", type=Path)
    source = parser.parse_args().image.resolve()
    with tempfile.TemporaryDirectory(dir=source.parent) as directory:
        test_loader(Path(directory))
        disk = Path(directory) / "test.img"
        shutil.copyfile(source, disk)
        boot(disk, [
            check_memory, test_video, ("dfs pwd", "/"),
            ("e820", "BIOS E820"), ("vmtest", "VM test passed"),
            ("valloc 1024", "VM block 0 at"), ("mem", "VM block 0: 1024 pages"),
            ("vfree 0", "VM block released"), ("vfree 0", "Unknown VM block"),
            ("valloc 4294967295", "Virtual allocation failed"),
            ("tasktest", "PIT preemption passed"), ("spawn", "Started counter task 2"),
            ("ps", "counter"), ("kill 2", "Task stopped"), ("kill 0", "Not a stoppable task"),
            ("run hello", "Hello from Ring 3, pid=2"), ("run upper hello os", "HELLO OS"),
            ("run wc hello  os", "words=2 bytes=9"), ("usertest", "Ring 3 isolation passed"),
            ("run clock", "Started Ring 3 clock task 2"), ("ps", "clock   R3"),
            ("vmtest", "VM test passed"), ("kill 2", "Task stopped"),
            ("devs", "mouse0"), test_desktop, check_memory,
            ("net", "hardware=none"), ("ping 10.0.2.2", "network unavailable"),
            ("https 127.0.0.1", "requires a DNS hostname"),
            ("https example.com", "Network unavailable"),
            test_agent_ui, ("ai status", "Key configured"), ("ai forget", "cleared for this boot"),
            ("ai status", "No key. Use ai key."),
            ("ai hello", "Run ai key first"), ("ai reset", "Conversation cleared"), check_memory,
            ("fsinfo", "inline bytes used: 184 free: 3896"),
            ("write test   first", "File written"),
            ("append test second", "File appended"),
            ("cat test", "firstsecond"),
            ("append davidyan.ppm x", "append failed"),
            ("imginfo davidyan.ppm", "image 128x128"),
            ("disk write abc invalid", "Usage:"),
            ("disk read 0", "DavidyanOS RAM disk sector zero"),
            ("alloc 4294967295", "Allocation failed"),
            ("alloc 4294967297", "Allocation failed"),
            ("mem", "used: 0 free: 65536"),
            ("alloc 65536", "Allocated 65536"),
            ("alloc 1", "Allocation failed"),
            test_shutdown,
        ])
        boot(disk, [("shutdown", "Shutdown failed:"), ("echo alive", "alive")],
             hardware=["-machine", "pc,acpi=off", "-nic", "none"])
        test_network(disk)
        if source.read_bytes() != disk.read_bytes():
            raise AssertionError("Startup or RAM-only commands modified the boot disk")

        edited = boot(disk, [check_memory, test_workspace, check_memory])
        test_programs(disk, edited)
        boot(disk, [check_memory, ("dfs format", "Erases all DiskFS files"),
                    ("dfs format erase", "diskfs formatted"),
                    ("run hello", "Cannot read ELF: /bin/hello.elf"),
                    ("dfs space", "free bytes: 6225408"),
                    ("dfs mkdir notes", "Disk directory created"),
                    ("dfs cd /notes", "/notes"), ("dfs mkdir sub", "Disk directory created"),
                    lambda vm, disk: test_desktop(vm, disk, edit=True),
                    ("dfs pwd", "/notes\n"), ("dfs cat sub/desk.txt", "first second\n"),
                    check_memory,
                    ("dfs write sub/test.txt   persist", "disk file written"),
                    ("dfs rm sub", "directory not empty"),
                    ("dfs open abcdefghijklmnopqrstuvwxyz", "bad file name"),
                    ("dfs open sub/test.txt", "Disk file loaded"), ("dfs cd ..", "/"),
                    ("dfs append ed", "buffer appended"), ("desktop", "Unsaved changes"),
                    ("dfs rm /notes/sub/test.txt", "Unsaved changes"), ("dfs save", "Disk file saved"),
                    ("dfs cd notes/sub", "/notes/sub"),
                    *[("dfs add test.txt " + chr(97+i)*48, "disk file written") for i in range(11)]])
        boot(disk, [("dfs cat /notes/sub/desk.txt", "first second\n"),
                    ("dfs cat /notes/./sub/test.txt", "persisted"),
                    ("dfs open /notes/sub/test.txt", "Disk file loaded"),
                    ("dfs status", "size=537"), ("imginfo davidyan.ppm", "image 128x128")])
        before, after = source.read_bytes(), disk.read_bytes()
        payload = b"persisted" + b"".join(bytes([97+i])*48 for i in range(11))
        if file_bytes(after,b"test.txt") != payload:
            raise AssertionError("Incorrect multi-sector data")
        if before[:FS_START] != after[:FS_START] or before[FS_END:] != after[FS_END:]:
            raise AssertionError("DiskFS wrote outside its reserved sectors")

        # Invalid directory entry: a failed mount must never auto-format the disk.
        with disk.open("r+b") as image:
            image.seek(FS_START + 512 + 24)
            image.write(b"\xff" * 4)
        damaged = disk.read_bytes()
        boot(disk, [("dfs", "diskfs mounted=no"), ("dfs write x y", "diskfs not mounted")])
        if disk.read_bytes() != damaged:
            raise AssertionError("Failed mount modified DiskFS")
        print("PASS: boot disk integrity, persistence and failed mount")
        test_migration(disk, before)


if __name__ == "__main__":
    main()
