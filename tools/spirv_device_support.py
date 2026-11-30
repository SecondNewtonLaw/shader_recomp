#!/usr/bin/env python3
"""Reports whether a SPIR-V module uses constructs a software Vulkan device lacks.

SwiftShader aborts the whole process (``UNREACHABLE`` inside its interpreter)
when it meets an instruction it does not implement, which makes a corpus run look
like a crash rather than an unsupported module. Asking the module first keeps the
device away from those modules entirely.

Usage:
    spirv_device_support.py <module.spv> [--profile swiftshader]

Exit status 0 means the module can be dispatched; 1 means it cannot, and the
reason is printed as ``unsupported: <text>``.
"""

from __future__ import annotations

import struct
import sys

# Capabilities the software device reports as absent or does not implement.
UNSUPPORTED_CAPABILITIES = {
    5347: "physical storage buffer addresses",
    5612: "float min/max atomics",
    6033: "float add atomics",
    9: "16-bit float",
    22: "16-bit integer",
    11: "64-bit integer",
    10: "64-bit float",
}

# Execution models it cannot create a pipeline for.
UNSUPPORTED_EXECUTION_MODELS = {
    5365: "mesh shader",
    5366: "task shader",
}

OP_CAPABILITY = 17
OP_ENTRY_POINT = 15
OP_TYPE_INT = 21
OP_TYPE_FLOAT = 22


def unsupported_reason(words: list[int]) -> str | None:
    if len(words) < 5 or words[0] != 0x07230203:
        return "not a SPIR-V module"
    index = 5
    while index < len(words):
        word = words[index]
        count = word >> 16
        opcode = word & 0xFFFF
        if count == 0:
            return "malformed instruction stream"
        operands = words[index + 1 : index + count]
        if opcode == OP_CAPABILITY and operands:
            reason = UNSUPPORTED_CAPABILITIES.get(operands[0])
            if reason is not None:
                return f"capability: {reason}"
        elif opcode == OP_ENTRY_POINT and operands:
            reason = UNSUPPORTED_EXECUTION_MODELS.get(operands[0])
            if reason is not None:
                return f"execution model: {reason}"
        elif opcode in (OP_TYPE_INT, OP_TYPE_FLOAT) and len(operands) >= 2:
            if operands[1] == 16:
                return "16-bit type"
        index += count
    return None


def main(argv: list[str]) -> int:
    if len(argv) < 2:
        print("usage: spirv_device_support.py <module.spv> [--profile swiftshader]")
        return 2
    path = argv[1]
    profile = "swiftshader"
    if len(argv) >= 4 and argv[2] == "--profile":
        profile = argv[3]
    if profile != "swiftshader":
        print(f"unsupported: unknown profile {profile}")
        return 1

    with open(path, "rb") as handle:
        data = handle.read()
    if len(data) % 4 != 0:
        print("unsupported: module length is not a whole number of words")
        return 1
    words = list(struct.unpack(f"<{len(data) // 4}I", data))
    reason = unsupported_reason(words)
    if reason is not None:
        print(f"unsupported: {reason}")
        return 1
    print("supported")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
