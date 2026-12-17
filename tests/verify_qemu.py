import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time


def run_boot_case(img: str, mem_mb: int, keys: list[str], expected_line: str) -> dict[str, int]:
    sock_dir = tempfile.mkdtemp(prefix="x86mon_")
    sock_path = os.path.join(sock_dir, "m.sock")
    cmd = [
        "qemu-system-x86_64",
        "-m",
        f"{mem_mb}M",
        "-drive",
        f"format=raw,file={img}",
        "-serial",
        "stdio",
        "-display",
        "none",
        "-monitor",
        f"unix:{sock_path},server,nowait",
        "-no-reboot",
        "-no-shutdown",
    ]
    proc = subprocess.Popen(
        cmd,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )

    lines: list[str] = []
    kbd_ready = threading.Event()
    done = threading.Event()

    def reader() -> None:
        assert proc.stdout is not None
        for line in proc.stdout:
            clean = line.rstrip("\r\n")
            lines.append(clean)
            if clean == "KBD_READY":
                kbd_ready.set()
            if "KERNEL_BOOT_PASS" in clean or "KERNEL_PANIC" in clean:
                done.set()
                break

    th = threading.Thread(target=reader, daemon=True)
    th.start()

    try:
        assert kbd_ready.wait(timeout=15.0), f"Timed out waiting for KBD_READY ({mem_mb}M). Output:\n" + "\n".join(lines)

        deadline = time.time() + 5.0
        while not os.path.exists(sock_path) and time.time() < deadline:
            time.sleep(0.05)

        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as mon:
            mon.settimeout(5.0)
            mon.connect(sock_path)
            time.sleep(0.1)
            for k in keys:
                mon.sendall(f"sendkey {k}\n".encode("ascii"))
                time.sleep(0.06)

        assert done.wait(timeout=15.0), f"Timed out waiting for KERNEL_BOOT_PASS ({mem_mb}M). Output:\n" + "\n".join(lines)
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        if os.path.exists(sock_path):
            os.unlink(sock_path)
        if os.path.isdir(sock_dir):
            os.rmdir(sock_dir)

    joined = "\n".join(lines)
    print(f"=== QEMU {mem_mb}M Boot Output ===")
    print(joined)

    for required in (
        "X86_KERNEL_START",
        "CPUID=",
        "E820_ENTRIES=",
        "E820_USABLE_KB=",
        "FRAME_ALLOC_OK",
        "FRAME_GUARD_OK",
        "EXC_BP_OK vec=3",
        "PIT_TICKS=5",
        "KBD_READY",
        f"KBD_LINE={expected_line}",
        "KERNEL_BOOT_PASS",
    ):
        assert required in joined, f"Missing expected marker ({mem_mb}M): {required}"

    m_entries = re.search(r"E820_ENTRIES=(\d+)", joined)
    m_usable = re.search(r"E820_USABLE_KB=(\d+)", joined)
    m_kbd = re.search(r"KBD_IRQ_COUNT=(\d+)", joined)
    assert m_entries and int(m_entries.group(1)) >= 3, f"Unexpected E820_ENTRIES: {joined}"
    assert m_usable and int(m_usable.group(1)) >= (mem_mb - 4) * 1024, f"Unexpected E820_USABLE_KB: {joined}"
    assert m_kbd and int(m_kbd.group(1)) >= len(keys), f"Unexpected KBD_IRQ_COUNT: {joined}"

    return {
        "e820_entries": int(m_entries.group(1)),
        "usable_kb": int(m_usable.group(1)),
        "kbd_irqs": int(m_kbd.group(1)),
    }


def main() -> int:
    img = sys.argv[1] if len(sys.argv) > 1 else "build/os-image.bin"
    res64 = run_boot_case(
        img,
        mem_mb=64,
        keys=["o", "k", "x", "backspace", "shift-a", "1", "ret"],
        expected_line="okA1",
    )
    res32 = run_boot_case(
        img,
        mem_mb=32,
        keys=["g", "o", "ret"],
        expected_line="go",
    )
    assert res64["usable_kb"] > res32["usable_kb"] + 20000, (
        f"E820 usable RAM did not scale with QEMU -m flag: 64M={res64['usable_kb']}KB vs 32M={res32['usable_kb']}KB"
    )
    print(f"x86-os-kernel: 2/2 QEMU verification suites passed (64M={res64['usable_kb']}KB, 32M={res32['usable_kb']}KB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
