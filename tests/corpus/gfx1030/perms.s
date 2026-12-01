; v_perm_b32: src1 holds bytes 0..3 of the permute input and src0 bytes 4..7.
;   dword 0: selector 0x04010003 -> 0x44778855  (src1.b3, src1.b0, src1.b1, src0.b0)
;   dword 1: selector 0x0d0c0c0d -> 0xff0000ff  (13 = ones, 12 = zero)
;   dword 2: selector 0x08080808 -> 0xffffffff  (8 = sign of src1.b1, which is 0x80)
.text
.globl perms
perms:
  v_mov_b32 v0, 0x11223344
  v_mov_b32 v1, 0x55667788
  v_mov_b32 v2, 0x55807788
  v_perm_b32 v3, v0, v1, 0x04010003
  v_perm_b32 v4, v0, v1, 0x0d0c0c0d
  v_perm_b32 v5, v0, v2, 0x08080808
  v_mov_b32 v10, 0
  global_store_dword v10, v3, s[0:1]
  v_mov_b32 v11, 4
  global_store_dword v11, v4, s[0:1]
  v_mov_b32 v12, 8
  global_store_dword v12, v5, s[0:1]
  s_endpgm
