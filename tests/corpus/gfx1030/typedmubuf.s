; A typed MUBUF load: buffer_load_format_xyzw takes its layout from the V#
; descriptor, so the pipeline states 8_8_8_8_UNORM (unified code 56 = number 3,
; data 8). The word 0x4000FF80 holds the bytes 0x80, 0xFF, 0x00, 0x40, so the
; four components are 128/255, 1.0, 0.0 and 64/255.
;
; The results go to dwords 4..7, never over the word they were read from: a
; dispatch runs a whole workgroup, so a lane that wrote its own result back to
; the source word would race with a lane that had not read it yet, and the
; observed values would depend on the wave's timing rather than on the load.
.text
.globl typedmubuf
typedmubuf:
  v_mov_b32 v0, 0
  buffer_load_format_xyzw v[1:4], v0, s[0:3], 0 offen
  v_mov_b32 v10, 16
  global_store_dword v10, v1, s[0:1]
  v_mov_b32 v10, 20
  global_store_dword v10, v2, s[0:1]
  v_mov_b32 v10, 24
  global_store_dword v10, v3, s[0:1]
  v_mov_b32 v10, 28
  global_store_dword v10, v4, s[0:1]
  s_endpgm
