; buffer_atomic_fmin_x2: the 64-bit float minimum. RDNA2 spells the 64-bit
; atomics with an `_X2` suffix and later generations renamed them `*_num_f64`,
; which is why the assembler rejects the newer name for this GPU. The surface
; holds a double and the atomic keeps the smaller of it and the operand,
; returning the value it replaced in a register pair.
;
; The operation is spelled with the "min_max" float extension's 64-bit
; capability, which this device does not report: the module translates and
; validates here, and a dispatch needs a device with that feature.
.text
.globl atomicf64
atomicf64:
  v_mov_b32 v0, 0
  ; the operand is 2.0: 0x4000000000000000, low word in v2
  v_mov_b32 v2, 0
  v_mov_b32 v3, 0x40000000
  buffer_atomic_fmin_x2 v[2:3], v0, s[0:3], 0 offen
  ; the replaced value went back into the same pair
  v_mov_b32 v10, 8
  global_store_dword v10, v2, s[0:1]
  v_mov_b32 v11, 12
  global_store_dword v11, v3, s[0:1]
  s_endpgm
