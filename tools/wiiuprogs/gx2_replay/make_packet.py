#!/usr/bin/env python3
"""Generate the first normalized GX packet for the target replay content."""
import struct
from pathlib import Path

positions = [
    (320.0, 80.0, 0.0),
    (80.0, 400.0, 0.0),
    (560.0, 400.0, 0.0),
]
colours = [
    (255, 0, 0, 255),
    (0, 255, 0, 255),
    (0, 0, 255, 255),
]

payload = bytearray()
payload += struct.pack(">IIIII", 0x47585031, 1, 2, len(positions), 16)
for position, colour in zip(positions, colours):
    payload += struct.pack(">fff", *position)
    payload += bytes(colour)

content = Path(__file__).with_name("content")
content.mkdir(exist_ok=True)
(content / "triangle.gxp").write_bytes(payload)
