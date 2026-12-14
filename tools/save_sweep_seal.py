"""Checksum layers declared by save-sweep schemas.

Nearest existing: port/tools/texture_pack.py - seals PNG chunks, without save checksum layers.
"""
import hashlib
import hmac
import importlib.util
import operator
import struct
import zlib
from functools import reduce


def additive(payload, check, bits):
    endian = {"be": "big", "le": "little"}[check.get("byte_order", "be")]
    size = check.get("word_size", bits // 8)
    if size not in (1, 2, 4) or len(payload) % size:
        raise ValueError("unaligned additive checksum range")
    mask = (1 << bits) - 1
    total = sum(int.from_bytes(payload[i:i + size], endian) for i in range(0, len(payload), size))
    value = {"none": total, "ones": ~total, "twos": -total}[check.get("complement", "none")] & mask
    return value.to_bytes(bits // 8, endian), (value ^ mask).to_bytes(bits // 8, endian)


def mirror(data, ranges, offset):
    for start, end, target in ranges:
        start, end, target = map(offset, (start, end, target))
        if not (start <= end <= len(data) and target + end - start <= len(data)):
            raise ValueError("mirror range exceeds save")
        data[target:target + end - start] = data[start:end]


def seal(data, check, offset, directory):
    algorithm = check["algorithm"]
    if algorithm == "none":
        return
    start = offset(check.get("start", 0))
    end = offset(check["end"]) if "end" in check else len(data)
    target = offset(check["target"])
    if not (start <= end <= len(data)):
        raise ValueError("checksum range exceeds save")
    payload = data[start:end]
    if algorithm == "xor32_be":
        value = struct.pack(">I", reduce(operator.xor, (word for word, in struct.iter_unpack(">I", payload)), 0))
    elif algorithm == "crc32":
        endian = {"be": ">", "le": "<"}[check.get("byte_order", "be")]
        value = struct.pack(endian + "I", zlib.crc32(payload))
    elif algorithm in {"sum16", "sum32"}:
        value, inverse = additive(payload, check, int(algorithm[3:]))
        if "dual_inv_offset" in check:
            dest = offset(check["dual_inv_offset"])
            if dest + len(inverse) > len(data) or not (dest + len(inverse) <= target or target + len(value) <= dest):
                raise ValueError("invalid inverse checksum destination")
            data[dest:dest + len(inverse)] = inverse
    elif algorithm == "gc_card_dual_sum16_be":
        total = sum(word for word, in struct.iter_unpack(">H", payload))
        inverse = len(payload) // 2 * 0xffff - total
        value = struct.pack(">HH", (total & 0xffff) % 0xffff, (inverse & 0xffff) % 0xffff)
    elif algorithm == "xbox_xcalcsig":
        key = bytes.fromhex(check["key"])
        if "title_id" in check:
            title = struct.pack("<I", offset(check["title_id"]))
            key = hmac.digest(key, title, hashlib.sha1)
        value = hmac.digest(key, payload, hashlib.sha1)
    elif algorithm == "th1_container":
        length = struct.unpack_from(">I", data, offset(check["length_offset"]))[0]
        if not start <= target < target + 20 <= length <= len(data):
            raise ValueError("invalid container digest span")
        seeded = bytearray(data[start:length])
        where = target - start
        seeded[where:where + 20] = bytes([check.get("seed", 42)]) + bytes(19)
        plugin = importlib.util.spec_from_file_location("_save_digest", directory / check["digest_plugin"])
        module = importlib.util.module_from_spec(plugin)
        plugin.loader.exec_module(module)
        value = module.container_digest(bytes(seeded))
        if not isinstance(value, bytes) or len(value) != 20:
            raise ValueError("container digest plug-in must return 20 bytes")
    else:
        raise ValueError(f"unsupported checksum algorithm {algorithm}")
    if target + len(value) > len(data):
        raise ValueError("checksum destination exceeds save")
    data[target:target + len(value)] = value
