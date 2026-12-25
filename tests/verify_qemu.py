from __future__ import annotations

import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time
from typing import Optional


def _connect_monitor(
    sock_path: str,
    proc: subprocess.Popen[str],
    timeout: float = 10.0,
) -> socket.socket:
    """Connect to the QEMU HMP Unix socket with bounded retry/backoff."""
    deadline = time.monotonic() + timeout
    delay = 0.02
    last_err: Optional[OSError] = None
    while time.monotonic() < deadline:
        if proc.poll() is not None:
            raise RuntimeError(
                f"QEMU exited early (rc={proc.returncode}) before monitor socket became ready"
            )
        if os.path.exists(sock_path):
            sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            try:
                sock.settimeout(5.0)
                sock.connect(sock_path)
                return sock
            except OSError as exc:
                sock.close()
                last_err = exc
        time.sleep(delay)
        delay = min(delay * 1.5, 0.2)
    raise TimeoutError(
        f"Timed out connecting to QEMU monitor socket {sock_path}: {last_err}"
    )


def _drain_prompt(mon: socket.socket, timeout: float = 5.0) -> bytes:
    """Read HMP output until QEMU displays the '(qemu) ' prompt or times out."""
    deadline = time.monotonic() + timeout
    buf = bytearray()
    while time.monotonic() < deadline:
        remaining = max(0.05, deadline - time.monotonic())
        mon.settimeout(remaining)
        try:
            chunk = mon.recv(4096)
        except socket.timeout:
            break
        if not chunk:
            break
        buf.extend(chunk)
        if b"(qemu) " in buf:
            break
    return bytes(buf)


def run_boot_case(
    img: str,
    mem_mb: int,
    keys: list[str],
    expected_line: Optional[str] = None,
    expect_panic: Optional[str] = None,
) -> dict[str, int]:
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
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
    )

    lines: list[str] = []
    lines_lock = threading.Lock()
    kbd_ready = threading.Event()
    done = threading.Event()

    def snapshot_output() -> str:
        with lines_lock:
            return "\n".join(lines)

    def reader() -> None:
        assert proc.stdout is not None
        for line in proc.stdout:
            clean = line.rstrip("\r\n")
            with lines_lock:
                lines.append(clean)
            if clean == "KBD_READY":
                kbd_ready.set()
            if "KERNEL_BOOT_PASS" in clean or "KERNEL_PANIC" in clean:
                done.set()
                break

    th = threading.Thread(target=reader, daemon=True)
    th.start()

    try:
        assert kbd_ready.wait(timeout=30.0), (
            f"Timed out waiting for KBD_READY ({mem_mb}M). Output:\n" + snapshot_output()
        )

        with _connect_monitor(sock_path, proc, timeout=10.0) as mon:
            _drain_prompt(mon, timeout=5.0)
            for k in keys:
                if done.is_set() or proc.poll() is not None:
                    break
                mon.sendall(f"sendkey {k} 50\n".encode("ascii"))
                _drain_prompt(mon, timeout=5.0)
                if done.wait(timeout=0.12):
                    break

        assert done.wait(timeout=30.0), (
            f"Timed out waiting for completion ({mem_mb}M). Output:\n" + snapshot_output()
        )
    finally:
        proc.terminate()
        try:
            proc.wait(timeout=3.0)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
        th.join(timeout=2.0)
        if proc.stdout is not None:
            proc.stdout.close()
        if os.path.exists(sock_path):
            os.unlink(sock_path)
        if os.path.isdir(sock_dir):
            os.rmdir(sock_dir)

    joined = snapshot_output()
    tag = "GP Fault" if expect_panic else f"{mem_mb}M Boot"
    print(f"=== QEMU {tag} Output ===")
    print(joined)

    for required in (
        "X86_KERNEL_START",
        "VGA_SCROLL_OK",
        "CPUID=",
        "E820_ENTRIES=",
        "E820_USABLE_KB=",
        "FRAME_ALLOC_OK",
        "FRAME_GUARD_OK",
        "EXC_BP_OK vec=3",
        "PIT_TICKS=5",
        "KBD_READY",
    ):
        assert required in joined, f"Missing expected marker ({tag}): {required}"

    if expect_panic is not None:
        assert expect_panic in joined, f"Expected panic marker '{expect_panic}' in:\n{joined}"
        assert "KERNEL_BOOT_PASS" not in joined, "Panic case must halt instead of continuing"
        return {"e820_entries": 0, "usable_kb": 0, "kbd_irqs": 0}

    assert expected_line is not None
    assert f"KBD_LINE={expected_line}" in joined, f"Missing expected KBD_LINE={expected_line}:\n{joined}"
    assert "KERNEL_BOOT_PASS" in joined, f"Missing KERNEL_BOOT_PASS:\n{joined}"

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
    # Case 1: 64M boot + Shift + Backspace + PrintScreen (0xE0 prefix must not leak '*')
    res64 = run_boot_case(
        img,
        mem_mb=64,
        keys=["o", "k", "x", "backspace", "print", "shift-a", "1", "ret"],
        expected_line="okA1",
    )
    # Case 2: 32M boot + verify E820 RAM scaling + keypad Enter (0xE0 0x1C)
    res32 = run_boot_case(
        img,
        mem_mb=32,
        keys=["g", "o", "kp_enter"],
        expected_line="go",
    )
    assert res64["usable_kb"] > res32["usable_kb"] + 20000, (
        f"E820 usable RAM did not scale with QEMU -m flag: 64M={res64['usable_kb']}KB vs 32M={res32['usable_kb']}KB"
    )
    # Case 3: Hardware error-code exception (#GP vec=13 err=0x00000028)
    run_boot_case(
        img,
        mem_mb=32,
        keys=["g", "p", "ret"],
        expect_panic="KERNEL_PANIC vec=13 err=0x00000028",
    )
    print(f"x86-os-kernel: 3/3 QEMU verification suites passed (64M={res64['usable_kb']}KB, 32M={res32['usable_kb']}KB, #GP err=0x28)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
