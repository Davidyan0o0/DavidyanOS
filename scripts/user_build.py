"""Build standalone i386 executables for provisioning in DiskFS /bin."""

from pathlib import Path
import subprocess


def build_users(root: Path, out: Path) -> dict[str, bytes]:
    root = root.resolve()
    target = out.resolve() / "user"
    target.mkdir(parents=True, exist_ok=True)

    def compile_object(source):
        obj = target / (source.stem + ".o")
        subprocess.run([
            "i686-elf-gcc", "-m32", "-march=i386", "-msoft-float", "-ffreestanding",
            "-fno-pie", "-fno-stack-protector", "-Os", "-Wall", "-Wextra", "-Werror",
            "-I.", "-c", source.relative_to(root), "-o", obj,
        ], cwd=root, check=True)
        return obj

    start = compile_object(root / "user/start.c")
    files = {}
    for source in sorted((root / "user").glob("*.c")):
        if source.name == "start.c":
            continue
        elf = target / (source.stem + ".elf")
        subprocess.run([
            "i686-elf-ld", "-m", "elf_i386", "-z", "noexecstack", "-s",
            "-T", "user/linker.ld", start, compile_object(source), "-o", elf,
        ], cwd=root, check=True)
        data = elf.read_bytes()
        if len(data) > 65536:
            raise ValueError(f"User executable too large for DiskFS: {elf.name}")
        files["/bin/" + elf.name] = data
    return files
