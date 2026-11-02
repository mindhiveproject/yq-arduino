"""An independent yq-arduino encoder, for decoding what the library sends.

This is deliberately written from the spec rather than from the C++: COBS is the
textbook "split on zeros" form, MessagePack comes from the `msgpack` package, and
the CRC is the bitwise definition. protocol/vectors.json (copied from yq-data,
which owns it) is what the bytes are checked against; this lets the tests read
messages the vectors do not cover.

Requires: pip install msgpack
"""

import msgpack


def crc16(data: bytes) -> int:
    """CRC-16/CCITT-FALSE. crc16(b"123456789") == 0x29B1."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def cobs_encode(data: bytes) -> bytes:
    if len(data) > 254:
        raise ValueError("yq-arduino frames are at most 254 bytes before COBS")
    return b"".join(bytes([len(part) + 1]) + part for part in data.split(b"\x00"))


def cobs_decode(data: bytes) -> bytes:
    out = bytearray()
    i = 0
    while i < len(data):
        code = data[i]
        if code == 0 or i + code > len(data):
            raise ValueError("bad COBS")
        out += data[i + 1 : i + code]
        i += code
        if code < 0xFF and i < len(data):
            out.append(0)
    return bytes(out)


def pack(msg) -> bytes:
    """MessagePack body. Floats are float32, as the firmware sends them."""
    return msgpack.packb(msg, use_single_float=True, use_bin_type=True)


def frame_raw(body: bytes) -> bytes:
    """Frame arbitrary body bytes (valid CRC, body not necessarily MessagePack)."""
    crc = crc16(body)
    return cobs_encode(body + bytes([crc & 0xFF, crc >> 8])) + b"\x00"


def frame(msg) -> bytes:
    """A complete wire frame for one message, delimiter included."""
    return frame_raw(pack(msg))


def unframe(wire: bytes):
    """Decode one frame (delimiter optional). Raises ValueError if it is bad."""
    if wire.endswith(b"\x00"):
        wire = wire[:-1]
    raw = cobs_decode(wire)
    if len(raw) < 3:
        raise ValueError("frame too short")
    body, crc = raw[:-2], raw[-2] | (raw[-1] << 8)
    if crc16(body) != crc:
        raise ValueError("bad CRC")
    return msgpack.unpackb(body, raw=False)


def materialise(value):
    """Replaces the vectors' {"$bin": hex} placeholders with real bytes."""
    if isinstance(value, list):
        return [materialise(v) for v in value]
    if isinstance(value, dict):
        if "$bin" in value:
            return bytes.fromhex(value["$bin"])
        return {k: materialise(v) for k, v in value.items()}
    return value
