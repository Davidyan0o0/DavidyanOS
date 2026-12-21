"""Validate, migrate and provision DiskFS on a staged DavidyanOS image."""

from collections.abc import Mapping
from itertools import islice
import struct
from typing import NamedTuple, Optional


# On-disk ABI shared with kernel/fs/diskfs.h. All LBA ends are exclusive.
SECTOR = 512
MAGIC = 0x44534631
BASE_LBA, END_LBA = 4096, 16384
MAX_FILES, DATA_MAX, PATH_MAX = 128, 65537, 128
DATA_LBA = BASE_LBA + 1 + MAX_FILES
HEADER = struct.pack("<IIII", MAGIC, 3, MAX_FILES, DATA_MAX).ljust(SECTOR, b"\0")
ENTRY = struct.Struct("<24sIBBBB")  # name, size, used, directory, parent, flags (bank in v2)
BLOCKS = struct.Struct("<128H")
BINARY, MANAGED = 1, 2

V1_ENTRY = struct.Struct("<24sII")
V1_FILES = 8
V1_SIZE = (1 + V1_FILES) * SECTOR
V2_FILES, V2_BANK = 64, 8192
V2_HEADER = struct.pack("<IIII", MAGIC, 2, V2_FILES, V2_BANK + 1).ljust(SECTOR, b"\0")
V2_DATA = SECTOR + V2_FILES * ENTRY.size
V2_SIZE = V2_DATA + V2_FILES * 2 * V2_BANK


class _Node(NamedTuple):
    name: bytes
    parent: int
    data: Optional[bytes]  # None is a directory; b"" is an empty file.
    flags: int = 0


def _read(disk, lba, size):
    disk.seek(lba * SECTOR)
    data = disk.read(size)
    if len(data) != size:
        raise OSError(f"Short DiskFS read at LBA {lba}")
    return data


def _write_verified(disk, lba, data):
    disk.seek(lba * SECTOR)
    if disk.write(data) != len(data) or _read(disk, lba, len(data)) != data:
        raise OSError(f"DiskFS write verification failed at LBA {lba}")


def _validate_tree(nodes):
    siblings = set()
    for slot, node in nodes.items():
        key = (node.parent, node.name)
        if node.name in (b"", b".", b"..") or b"/" in node.name or key in siblings:
            raise ValueError(f"Invalid or duplicate DiskFS name in slot {slot}")
        siblings.add(key)

        length = 0
        current = node
        while True:
            length += 1 + len(current.name)
            if length >= PATH_MAX:
                raise ValueError("Cyclic or overlong DiskFS path")
            if not current.parent:
                break
            current = nodes.get(current.parent)
            if current is None or current.data is not None:
                raise ValueError(f"Invalid DiskFS parent for slot {slot}")

        if node.flags & MANAGED:
            if (not node.parent or nodes[node.parent].parent or nodes[node.parent].name != b"bin"
                    or len(node.name) <= 4 or not node.name.endswith(b".elf")):
                raise ValueError(f"Invalid managed DiskFS file in slot {slot}")


def _decode(image, v2=False):
    """Read every live file and check the same metadata invariants as mount."""
    if not image.startswith(V2_HEADER if v2 else HEADER):
        raise ValueError("Invalid DiskFS superblock")
    nodes, blocks = {}, {}
    allocated = set()
    stride = ENTRY.size if v2 else SECTOR
    for slot in range(1, 1 + (V2_FILES if v2 else MAX_FILES)):
        start = SECTOR + (slot - 1) * stride
        record = image[start:start + stride]
        if not any(record):
            continue
        field, size, used, directory, parent, flags = ENTRY.unpack_from(record)
        name, nul, padding = field.partition(b"\0")
        if (used != 1 or directory > 1 or (directory and (size or flags))
                or not nul or any(padding)):
            raise ValueError(f"Invalid DiskFS entry {slot}")

        if v2:
            bank = flags
            if bank > 1 or size > V2_BANK:
                raise ValueError(f"Invalid DiskFS v2 bank or size in slot {slot}")
            start = V2_DATA + (2 * (slot - 1) + bank) * V2_BANK
            data = image[start:start + size]
            if b"\0" in data:
                raise ValueError(f"Invalid DiskFS v2 text in slot {slot}")
            flags = 0
        else:
            if (size >= DATA_MAX or flags not in (0, BINARY, BINARY | MANAGED)
                    or any(record[ENTRY.size + BLOCKS.size:])):
                raise ValueError(f"Invalid DiskFS v3 index {slot}")
            count = (size + SECTOR - 1) // SECTOR
            lbas = BLOCKS.unpack_from(record, ENTRY.size)
            if any(lbas[count:]):
                raise ValueError(f"Excess DiskFS blocks in slot {slot}")
            blocks[slot] = lbas[:count]
            for lba in blocks[slot]:
                if not DATA_LBA <= lba < END_LBA or lba in allocated:
                    raise ValueError(f"Invalid or overlapping DiskFS block {lba} in slot {slot}")
                allocated.add(lba)
            offsets = ((lba - BASE_LBA) * SECTOR for lba in blocks[slot])
            data = b"".join(image[pos:pos + SECTOR] for pos in offsets)[:size]
        nodes[slot] = _Node(name, parent, None if directory else data, flags)
    _validate_tree(nodes)
    return nodes, blocks


def _migrate_v1(old):
    if (not old.startswith(struct.pack("<II", MAGIC, 1))
            or any(old[8 + V1_FILES * V1_ENTRY.size:SECTOR])):
        raise ValueError("Invalid DiskFS v1 superblock")
    nodes, children = {}, {}
    for index in range(V1_FILES):
        field, size, used = V1_ENTRY.unpack_from(old, 8 + index * V1_ENTRY.size)
        sector = old[(1 + index) * SECTOR:(2 + index) * SECTOR]
        if not (used or size or any(field) or any(sector)):
            continue
        path, nul, padding = field.partition(b"\0")
        if (used != 1 or not nul or any(padding) or not path or path.endswith(b"/")
                or size >= SECTOR or b"\0" in sector[:size] or any(sector[size:])):
            raise ValueError(f"Invalid DiskFS v1 file at slot {index + 1}")

        # v1 allowed slashes in flat names. Preserve reachability, but never
        # merge files or resolve ambiguous file/directory collisions.
        parts = [part for part in path.split(b"/") if part]
        parent = 0
        for depth, name in enumerate(parts):
            directory = depth < len(parts) - 1
            key = (parent, name)
            if key in children:
                parent = children[key]
                if not directory or nodes[parent].data is not None:
                    raise ValueError(f"Conflicting DiskFS v1 path {path!r}")
                continue
            slot = len(nodes) + 1
            nodes[slot] = _Node(name, parent, None if directory else sector[:size])
            children[key] = parent = slot
    _validate_tree(nodes)
    return nodes


def _legacy(disk):
    # Old boot/loader/kernel owned [0,517). At 256, only a recognizable
    # signature (including a damaged magic with intact v1 layout) is special.
    old = _read(disk, 256, V1_SIZE)
    retire = []
    if old.startswith(HEADER[:4]):
        retire.append((256, V1_SIZE))
    else:
        if old[4:8] == struct.pack("<I", 1) and not any(old[8 + V1_FILES * V1_ENTRY.size:SECTOR]):
            raise ValueError("Damaged DiskFS v1 signature at LBA 256")
        old = None

    if any(_read(disk, 517, (1024 - 517) * SECTOR)):
        raise ValueError("Unknown data between the old kernel and DiskFS")
    region = _read(disk, 1024, (BASE_LBA - 1024) * SECTOR)
    if region.startswith(V2_HEADER):
        if old or any(region[V2_SIZE:]):
            raise ValueError("Conflicting data around DiskFS v2")
        nodes, _ = _decode(region[:V2_SIZE], v2=True)
        return nodes, [(1024, V2_SIZE)]
    if any(region):
        if any(region[V1_SIZE:]) or (old and old != region[:V1_SIZE]):
            raise ValueError("Conflicting or unknown data at LBA 1024 or later")
        old = region[:V1_SIZE]
        retire.append((1024, V1_SIZE))
    return (_migrate_v1(old) if old else {}), retire


def _provision(nodes, files):
    if not isinstance(files, Mapping):
        raise ValueError("Expected a mapping of /bin/*.elf paths to bytes")
    if not files:
        return
    children = {(node.parent, node.name): slot for slot, node in nodes.items()}
    free = (slot for slot in range(1, MAX_FILES + 1) if slot not in nodes)

    def new_slot():
        slot = next(free, None)
        if slot is None:
            raise ValueError("No free DiskFS slots for managed files")
        return slot

    parent = children.get((0, b"bin"))
    if parent is None:
        parent = new_slot()
        nodes[parent] = _Node(b"bin", 0, None)
    elif nodes[parent].data is not None:
        raise ValueError("DiskFS /bin exists and is not a directory")

    for path, data in files.items():
        if not isinstance(path, str) or not path.startswith("/bin/"):
            raise ValueError(f"Invalid managed DiskFS path {path!r}")
        name = path[5:].encode("utf-8")
        if (not 4 < len(name) < 24 or not name.endswith(b".elf") or b"/" in name or b"\0" in name
                or not isinstance(data, bytes) or len(data) >= DATA_MAX):
            raise ValueError(f"Invalid managed DiskFS file {path!r}")
        slot = children.get((parent, name))
        if slot is None:
            slot = new_slot()
        elif not nodes[slot].flags & MANAGED:
            raise ValueError(f"Refusing to overwrite unmanaged DiskFS path {path}")
        nodes[slot] = _Node(name, parent, data, BINARY | MANAGED)


def prepare_diskfs(disk, files):
    """Prepare an opened staging image before build.py replaces its kernel."""
    if disk.seek(0, 2) < 20000 * SECTOR:
        raise ValueError("Image is too small for DavidyanOS")
    current = _read(disk, BASE_LBA, (END_LBA - BASE_LBA) * SECTOR)
    if current.startswith(HEADER):
        # Once v3 exists, both legacy signatures can be ordinary kernel bytes.
        original, blocks = _decode(current)
        nodes, retire = original.copy(), []
    else:
        if any(current):
            raise ValueError("Damaged DiskFS v3 or nonempty target region")
        original, blocks = {}, {}
        nodes, retire = _legacy(disk)
    _provision(nodes, files)
    if current.startswith(HEADER) and nodes == original:
        return

    # Construct and check the replacement in memory. Keep unchanged indices,
    # data and unused sectors byte-for-byte, including fragmented user files.
    image = bytearray(current)
    image[:SECTOR] = HEADER
    changed = {slot for slot in nodes if nodes[slot] != original.get(slot)}
    used = {lba for slot in blocks if slot not in changed for lba in blocks[slot]}
    free = (lba for lba in range(DATA_LBA, END_LBA) if lba not in used)
    for slot in sorted(changed):
        node = nodes[slot]
        data = node.data or b""
        count = (len(data) + SECTOR - 1) // SECTOR
        lbas = list(islice(free, count))
        if len(lbas) != count:
            raise ValueError("Not enough DiskFS data blocks")
        entry = ENTRY.pack(node.name, len(data), 1, node.data is None, node.parent, node.flags)
        index = entry + struct.pack(f"<{count}H", *lbas)
        image[slot * SECTOR:(slot + 1) * SECTOR] = index.ljust(SECTOR, b"\0")
        for i, lba in enumerate(lbas):
            start = (lba - BASE_LBA) * SECTOR
            image[start:start + SECTOR] = data[i * SECTOR:(i + 1) * SECTOR].ljust(SECTOR, b"\0")

    if _decode(image)[0] != nodes:
        raise ValueError("DiskFS migration verification failed")
    _write_verified(disk, BASE_LBA, image)
    for lba, size in retire:
        _write_verified(disk, lba, bytes(size))
