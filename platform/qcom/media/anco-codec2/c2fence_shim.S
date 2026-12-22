/* SPDX-License-Identifier: MIT
 * asteroids: libqc2fence_shim.so. Qualcomm's Codec2 service (Nothing's Android 15 vendor) calls
 * C2Fence _C2FenceFactory::CreateSyncFence(int fd), which the Android container's libcodec2_vndk.so (Android 16) has only
 * as CreateSyncFence(int fd, bool validate = true). This is the old form in terms of the new one; the result comes back
 * through x8, which the branch leaves alone. DF_1_GLOBAL (-z global) puts the symbol in reach of libqcodec2_core.so,
 * which the service dlopens. The service loads it in place of libhidltransport.so, an empty library. */
    .text
    .globl _ZN15_C2FenceFactory15CreateSyncFenceEi
    .type _ZN15_C2FenceFactory15CreateSyncFenceEi, %function
    .p2align 2
_ZN15_C2FenceFactory15CreateSyncFenceEi:
    hint #34                /* bti c */
    mov w1, #1
    b _ZN15_C2FenceFactory15CreateSyncFenceEib
    .size _ZN15_C2FenceFactory15CreateSyncFenceEi, . - _ZN15_C2FenceFactory15CreateSyncFenceEi
    .section .note.GNU-stack, "", %progbits
    .section .note.gnu.property, "a"
    .p2align 3
    .word 4, 16, 5
    .asciz "GNU"
    .word 0xc0000000, 4, 1, 0
