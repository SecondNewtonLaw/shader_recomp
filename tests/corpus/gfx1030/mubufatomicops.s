; Buffer atomics on a 32-lane workgroup, in a shape whose result does not depend
; on which lane wins a race. Each lane adds 5 to its own dword, so dwords 0..31
; each end at seed+5 and the value each atomic replaced is stored at dword
; 64+lane. Then every lane adds 1 to dword 32, so that word ends at seed+32
; whatever order the lanes win in. The descriptor is s0..s3 and the offset
; register s4, which the harness pushes as zero.
.text
.globl mubufatomicops
mubufatomicops:
  v_mbcnt_lo_u32_b32 v0, -1, 0
  v_lshlrev_b32 v1, 2, v0
  v_mov_b32 v2, 5
  buffer_atomic_add v2, v1, s[0:3], s4 offen
  v_lshlrev_b32 v6, 2, v0
  v_add_nc_u32 v6, 0x100, v6
  buffer_store_dword v2, v6, s[0:3], s4 offen
  v_mov_b32 v3, 0x80
  v_mov_b32 v4, 1
  buffer_atomic_add v4, v3, s[0:3], s4 offen
  s_endpgm
