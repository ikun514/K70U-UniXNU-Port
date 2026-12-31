; SPDX-License-Identifier: BSD-2-Clause-Patent
; Hand-written typed-pointer AIR input for NativeMetal's LLVM bitcode reader.
; Launch 16x12 threads. Premultiplied BGRA8 source over destination, row pitch 144.
target triple = "air64-apple-ios27.2.0"

define void @rothko_over(<2 x i32> addrspace(1)* %rows, <2 x i32> %gid) {
entry:
  %x = extractelement <2 x i32> %gid, i32 0
  %y = extractelement <2 x i32> %gid, i32 1
  %xok = icmp ult i32 %x, 16
  %yok = icmp ult i32 %y, 12
  %inbounds = and i1 %xok, %yok
  br i1 %inbounds, label %draw, label %done
draw:
  %pitch = mul i32 %y, 18
  %column = add i32 %x, 1
  %idx = add i32 %pitch, %column
  %dst = getelementptr <2 x i32>, <2 x i32> addrspace(1)* %rows, i32 %idx
  ; The first 12 guarded rows are the destination, the next 12 the foreground.
  %srcidx = add i32 %idx, 216
  %src = getelementptr <2 x i32>, <2 x i32> addrspace(1)* %rows, i32 %srcidx
  %fg = load <2 x i32>, <2 x i32> addrspace(1)* %src, align 8
  %bg = load <2 x i32>, <2 x i32> addrspace(1)* %dst, align 8
  %alpha = lshr <2 x i32> %fg, <i32 24, i32 24>
  %inv = sub <2 x i32> <i32 255, i32 255>, %alpha
  ; Process B/R and G/A as two independent 16-bit products per pixel.
  ; For each 0..65025 product p, round p/255 via t=p+128, (t+(t>>8))>>8.
  %br = and <2 x i32> %bg, <i32 16711935, i32 16711935>
  %shift = lshr <2 x i32> %bg, <i32 8, i32 8>
  %ga = and <2 x i32> %shift, <i32 16711935, i32 16711935>
  %prod0 = mul <2 x i32> %br, %inv
  %prod1 = mul <2 x i32> %ga, %inv
  %t0 = add <2 x i32> %prod0, <i32 8388736, i32 8388736>
  %t1 = add <2 x i32> %prod1, <i32 8388736, i32 8388736>
  %u0 = lshr <2 x i32> %t0, <i32 8, i32 8>
  %u1 = lshr <2 x i32> %t1, <i32 8, i32 8>
  %hi0 = and <2 x i32> %u0, <i32 16711935, i32 16711935>
  %hi1 = and <2 x i32> %u1, <i32 16711935, i32 16711935>
  %v0 = add <2 x i32> %t0, %hi0
  %v1 = add <2 x i32> %t1, %hi1
  %lo = lshr <2 x i32> %v0, <i32 8, i32 8>
  %out0 = and <2 x i32> %lo, <i32 16711935, i32 16711935>
  %out1 = and <2 x i32> %v1, <i32 -16711936, i32 -16711936>
  %scaled = or <2 x i32> %out0, %out1
  ; Premultiplication guarantees no byte can carry into its neighbour.
  %mixed = add <2 x i32> %fg, %scaled
  store <2 x i32> %mixed, <2 x i32> addrspace(1)* %dst, align 8
  br label %done
done:
  ret void
}

!air.kernel = !{!0}
!0 = !{void (<2 x i32> addrspace(1)*, <2 x i32>)* @rothko_over, !1, !2, !5}
!1 = !{}
!2 = !{!3, !4}
!3 = !{i32 0, !"air.buffer", !"air.location_index", i32 0, i32 1, !"air.read_write", !"air.address_space", i32 1, !"air.arg_type_size", i32 8, !"air.arg_type_align_size", i32 8, !"air.arg_type_name", !"uint2", !"air.arg_name", !"rows"}
!4 = !{i32 1, !"air.thread_position_in_grid", !"air.arg_type_name", !"uint2", !"air.arg_name", !"gid"}
!5 = !{!"air.reqd_workgroup_size", i32 8, i32 4, i32 1}
