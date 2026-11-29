; NGG fixture published as a mesh with four staged exports, so the strip closes
; as two triangles rather than one: the counts come from the program's exports,
; not from the pipeline. Lift with --mesh --gs-output-registers 2 --gs-vertices 4,
; which sizes the staging area and the declared vertex array. The last stores
; mark the test buffer so a run is observable.
.text
.globl meshngg2
meshngg2:
  v_mov_b32 v0, 0
  ; vertex 0: position (-1, -1, 0, 1)
  v_mov_b32 v1, -1.0
  v_mov_b32 v2, -1.0
  v_mov_b32 v3, 0
  v_mov_b32 v4, 1.0
  v_mov_b32 v5, 1.0
  v_mov_b32 v6, 0
  v_mov_b32 v7, 0
  v_mov_b32 v8, 1.0
  ds_write_b32 v0, v1 offset:0
  ds_write_b32 v0, v2 offset:4
  ds_write_b32 v0, v3 offset:8
  ds_write_b32 v0, v4 offset:12
  ds_write_b32 v0, v5 offset:16
  ds_write_b32 v0, v6 offset:20
  ds_write_b32 v0, v7 offset:24
  ds_write_b32 v0, v8 offset:28
  s_sendmsg 0x22
  ; vertex 1: position (1, -1, 0, 1)
  v_mov_b32 v1, 1.0
  v_mov_b32 v2, -1.0
  ds_write_b32 v0, v1 offset:32
  ds_write_b32 v0, v2 offset:36
  ds_write_b32 v0, v3 offset:40
  ds_write_b32 v0, v4 offset:44
  ds_write_b32 v0, v5 offset:48
  ds_write_b32 v0, v6 offset:52
  ds_write_b32 v0, v7 offset:56
  ds_write_b32 v0, v8 offset:60
  s_sendmsg 0x22
  ; vertex 2: position (-1, 1, 0, 1)
  v_mov_b32 v1, -1.0
  v_mov_b32 v2, 1.0
  ds_write_b32 v0, v1 offset:64
  ds_write_b32 v0, v2 offset:68
  ds_write_b32 v0, v3 offset:72
  ds_write_b32 v0, v4 offset:76
  ds_write_b32 v0, v5 offset:80
  ds_write_b32 v0, v6 offset:84
  ds_write_b32 v0, v7 offset:88
  ds_write_b32 v0, v8 offset:92
  s_sendmsg 0x22
  ; vertex 3: position (1, 1, 0, 1); this message also ends the strip
  v_mov_b32 v1, 1.0
  v_mov_b32 v2, 1.0
  ds_write_b32 v0, v1 offset:96
  ds_write_b32 v0, v2 offset:100
  ds_write_b32 v0, v3 offset:104
  ds_write_b32 v0, v4 offset:108
  ds_write_b32 v0, v5 offset:112
  ds_write_b32 v0, v6 offset:116
  ds_write_b32 v0, v7 offset:120
  ds_write_b32 v0, v8 offset:124
  s_sendmsg 0x32
  s_sendmsg 0x3
  ; mark the test buffer: proof the translated mesh pipeline ran
  v_mov_b32 v10, 0
  v_mov_b32 v11, 0x600D
  global_store_dword v10, v11, s[0:1]
  s_endpgm
