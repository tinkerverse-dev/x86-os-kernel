import subprocess
import sys
import threading
import time


def main() -> int:
    img = sys.argv[1] if len(sys.argv) > 1 else "build/os-image.bin"
    cmd = [
        "qemu-system-x86_64",
        "-drive",
        f"format=raw,file={img}",
        "-serial",
        "stdio",
        "-display",
        "none",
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

    def reader() -> None:
        assert proc.stdout is not None
        for line in proc.stdout:
            clean = line.rstrip("\r\n")
            lines.append(clean)
            if "KERNEL_BOOT_PASS" in clean:
                break

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    th.join(timeout=15.0)
    proc.terminate()
    try:
        proc.wait(timeout=3.0)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()

    joined = "\n".join(lines)
    print(joined)
    for required in ("X86_KERNEL_START", "CPUID=", "FRAME_ALLOC_OK", "PIT_TICKS=5", "KERNEL_BOOT_PASS"):
        assert required in joined, f"Missing expected kernel output marker: {required}"
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
