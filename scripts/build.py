"""Build DavidyanOS into a staged BIOS disk image without erasing user files."""

import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from diskfs_image import BASE_LBA as FS_LBA, END_LBA as FS_END, SECTOR, prepare_diskfs


ROOT = Path(__file__).resolve().parents[1]
LOADER_SECTORS = 16
KERNEL_LBA = 1 + LOADER_SECTORS
MAX_KERNEL_SECTORS = 2048
DISK_BYTES = 10240000


def run(*args):
    subprocess.run(args, cwd=ROOT, check=True)


def boot_stages(out, kernel_size, width):
    sectors = (kernel_size + SECTOR - 1) // SECTOR
    if not 0 < sectors <= MAX_KERNEL_SECTORS or KERNEL_LBA + MAX_KERNEL_SECTORS > FS_LBA:
        raise ValueError("Invalid kernel size or overlapping boot region")
    for stage in ("boot", "loader"):
        run("nasm", f"boot/{stage}.asm", "-f", "bin", f"-DLOADER_SECTORS={LOADER_SECTORS}",
            f"-DKERNEL_SECTORS={sectors}", "-DKERNEL_RAM_END=0x380000", f"-DVIDEO_WIDTH={width}",
            "-o", out / f"{stage}.bin")
    boot = (out / "boot.bin").read_bytes()
    loader = (out / "loader.bin").read_bytes()
    if len(boot) != SECTOR or boot[-2:] != b"\x55\xaa":
        raise ValueError("Invalid boot sector")
    if not loader.startswith(b"\xda\xda") or len(loader) > LOADER_SECTORS * SECTOR:
        raise ValueError("Invalid or oversized second-stage loader")
    return boot + loader.ljust(LOADER_SECTORS * SECTOR, b"\0")


def write_image(path, stages, kernel, files):
    if len(stages) != KERNEL_LBA * SECTOR or not 0 < len(kernel) <= MAX_KERNEL_SECTORS * SECTOR:
        raise ValueError("Invalid boot region size")
    with tempfile.TemporaryDirectory(dir=path.parent) as tmp:
        staged = Path(tmp) / path.name
        with staged.open("w+b") as disk:
            if path.exists():
                with path.open("rb") as old:
                    if old.read(SECTOR + 2)[510:] != b"\x55\xaa\xda\xda":
                        raise ValueError(f"Not a DavidyanOS image: {path}")
                    old.seek(0)
                    shutil.copyfileobj(old, disk)
            else:
                disk.truncate(DISK_BYTES)

            # Migrate before overwriting the v1/v2 LBAs now used by the kernel.
            prepare_diskfs(disk, files)
            disk.seek(0)
            disk.write(stages)
            disk.write(kernel.ljust(MAX_KERNEL_SECTORS * SECTOR, b"\0"))
        staged.replace(path)


def build(out, width):
    from font_build import build_font
    from tls_build import build_tls
    from user_build import build_users

    if not (ROOT / "kernel/ai_key.local.h").is_file():
        raise ValueError('Define NVIDIA_API_KEY as a string in kernel/ai_key.local.h before building')
    out.mkdir(parents=True, exist_ok=True)
    run(sys.executable, "scripts/embed_text_asset.py", "scripts/Davidyan.ppm",
        out / "kernel/fs/ramfs_assets.h", "ramfs_davidyan_ppm", "davidyan.ppm")
    files = build_users(ROOT, out)
    objects = build_font(ROOT, out)
    tls = build_tls(ROOT, out)
    for name in ("kernel_entry", "isr", "irq"):
        obj = out / f"{name}.o"
        run("nasm", f"kernel/arch/x86/{name}.asm", "-f", "elf32", "-o", obj)
        objects.append(obj)

    for folder in ("kernel", "drivers"):
        for src in sorted((ROOT / folder).rglob("*.c")):
            obj = out / (src.stem + ".o")
            if obj in objects:
                raise ValueError(f"Duplicate object name: {obj.name}")
            run("i686-elf-gcc", "-m32", "-ffreestanding", "-fno-pie", "-fno-stack-protector",
                "-Wall", "-Wextra", "-Wframe-larger-than=4096", "-I", out, "-I.",
                "-I", out / "tls/inc", "-Ikernel/lib",
                "-c", src.relative_to(ROOT), "-o", obj)
            objects.append(obj)

    run("i686-elf-ld", "-T", "linker.ld", "-o", out / "kernel.elf", *objects, *tls)
    run("i686-elf-objcopy", "-O", "binary", out / "kernel.elf", out / "kernel.bin")
    kernel = (out / "kernel.bin").read_bytes()
    stages = boot_stages(out, len(kernel), width)
    write_image(out / "os.img", stages, kernel, files)
    mode = {1024: "1024x768", 800: "800x600", 0: "VGA"}[width]
    print(f"Built {out / 'os.img'} (kernel: {len(kernel)} bytes at 1 MiB, {len(files)} apps, {mode})")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output_directory", nargs="?", default=ROOT / "out", type=Path)
    parser.add_argument("--video", choices=(1024, 800, 0), type=int, default=1024,
                        help="preferred VBE width, or 0 to force legacy VGA")
    args = parser.parse_args()
    try:
        build(args.output_directory.resolve(), args.video)
    except subprocess.CalledProcessError as error:
        sys.exit(f"Build failed: {error.cmd[0]} returned {error.returncode}")
    except (OSError, ValueError) as error:
        sys.exit(f"Build failed: {error}")
