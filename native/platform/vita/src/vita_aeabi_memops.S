// Pure Thumb-2 integer __aeabi_mem{cpy,move,set,clr}* wrappers for ARM RTABI section 5.3.4 compliance.
//
// CRITICAL: ARM RTABI §5.3.4 requires __aeabi_memcpy*, __aeabi_memmove*, __aeabi_memset*, and
// __aeabi_memclr* to preserve ALL VFP/NEON registers (q0-q15 / d0-d31 / s0-s31) and FPSCR.
// This file contains ZERO VFP/NEON instructions and NEVER performs unaligned 32-bit loads/stores
// or unaligned ldm/stm/ldrd/strd, so it is 100% safe on ALL PS Vita memory types (cached USER_RW,
// uncached CDRAM, USER_RW_UNCACHE, PHYCONT_NC_RW) without requiring an uncached-page bitmap.
//
// Argument orders per ARM RTABI §5.3.4 (all return void):
//   __aeabi_memcpy{,4,8}(void* dst, const void* src, size_t n)  -> r0=dst, r1=src, r2=n
//   __aeabi_memmove{,4,8}(void* dst, const void* src, size_t n) -> r0=dst, r1=src, r2=n
//   __aeabi_memset{,4,8}(void* dst, size_t n, int c)            -> r0=dst, r1=n, r2=c  (SWAPPED vs C memset!)
//   __aeabi_memclr{,4,8}(void* dst, size_t n)                   -> r0=dst, r1=n
//
// Gating: g_aeabi_fast_enabled (defined in vita_plan.cpp, initialized to 0) keeps strictly scalar
// single-word/byte integer loops during early CRT init, Safe Mode, and MSC_VITA_AEABI_FAST=0.
// Once enabled after VitaPlan::Apply, aligned transfers >= 32 bytes use pld + 32-byte ldmia/stmia bursts.

    .syntax unified
    .thumb
    .arch armv7-a

    .section .text.__wrap___aeabi_memcpy, "ax", %progbits
    .balign 4
    .global __wrap___aeabi_memcpy
    .type __wrap___aeabi_memcpy, %function
    .thumb_func
__wrap___aeabi_memcpy:
    .global __wrap___aeabi_memcpy4
    .type __wrap___aeabi_memcpy4, %function
    .thumb_func
__wrap___aeabi_memcpy4:
    .global __wrap___aeabi_memcpy8
    .type __wrap___aeabi_memcpy8, %function
    .thumb_func
__wrap___aeabi_memcpy8:
    cmp     r2, #0
    beq     .Lcpy_done
    cmp     r2, #15
    bls     .Lcpy_tiny_scalar

    // Gate 32-byte ldmia/stmia bursts on g_aeabi_fast_enabled (0 during CRT init / Safe Mode / MSC_VITA_AEABI_FAST=0).
    movw    r12, #:lower16:g_aeabi_fast_enabled
    movt    r12, #:upper16:g_aeabi_fast_enabled
    ldr     r3, [r12]
    cmp     r3, #0
    beq     .Lcpy_scalar

    // Require shared mod-4 alignment so every ldr/str/ldmia/stmia is strictly 4-byte aligned (safe on all memory types).
    eor     r3, r0, r1
    tst     r3, #3
    bne     .Lcpy_byte_loop

    // Align head bytes to 4-byte boundary (n >= 16 here, so at most 3 bytes copied -> r2 >= 13).
.Lcpy_fast_head:
    tst     r0, #3
    beq     .Lcpy_fast_aligned
    ldrb    r3, [r1], #1
    strb    r3, [r0], #1
    subs    r2, r2, #1
    b       .Lcpy_fast_head

.Lcpy_fast_aligned:
    cmp     r2, #32
    blo     .Lcpy_small_check

    // Both dst and src are 4-byte aligned and n >= 32: 32-byte pure-integer ldmia/stmia burst with pld hints.
    push    {r4-r10, lr}
.Lcpy_loop32:
    pld     [r1, #128]
    ldmia   r1!, {r3-r10}
    stmia   r0!, {r3-r10}
    subs    r2, r2, #32
    cmp     r2, #32
    bhs     .Lcpy_loop32
    pop     {r4-r10, lr}

.Lcpy_small_check:
    cmp     r2, #4
    blo     .Lcpy_bytes
.Lcpy_word_loop:
    ldr     r3, [r1], #4
    str     r3, [r0], #4
    subs    r2, r2, #4
    cmp     r2, #4
    bhs     .Lcpy_word_loop

.Lcpy_bytes:
    cmp     r2, #0
    beq     .Lcpy_done
.Lcpy_byte_loop:
    ldrb    r3, [r1], #1
    strb    r3, [r0], #1
    subs    r2, r2, #1
    bne     .Lcpy_byte_loop

.Lcpy_done:
    bx      lr

.Lcpy_tiny_scalar:
    // Fast check for already-aligned small copies (<= 15 B).
    orr     r3, r0, r1
    tst     r3, #3
    beq     .Lcpy_small_check
.Lcpy_scalar:
    // Strictly 4-byte-aligned word / byte integer copy (safe on cached & uncached memory).
    eor     r3, r0, r1
    tst     r3, #3
    bne     .Lcpy_byte_loop
.Lcpy_scalar_head:
    tst     r0, #3
    beq     .Lcpy_small_check
    ldrb    r3, [r1], #1
    strb    r3, [r0], #1
    subs    r2, r2, #1
    beq     .Lcpy_done
    b       .Lcpy_scalar_head

    .size __wrap___aeabi_memcpy, . - __wrap___aeabi_memcpy
    .size __wrap___aeabi_memcpy4, . - __wrap___aeabi_memcpy4
    .size __wrap___aeabi_memcpy8, . - __wrap___aeabi_memcpy8

    .section .text.__wrap___aeabi_memmove, "ax", %progbits
    .balign 4
    .global __wrap___aeabi_memmove
    .type __wrap___aeabi_memmove, %function
    .thumb_func
__wrap___aeabi_memmove:
    .global __wrap___aeabi_memmove4
    .type __wrap___aeabi_memmove4, %function
    .thumb_func
__wrap___aeabi_memmove4:
    .global __wrap___aeabi_memmove8
    .type __wrap___aeabi_memmove8, %function
    .thumb_func
__wrap___aeabi_memmove8:
    cmp     r2, #0
    beq     .Lmm_done
    cmp     r0, r1
    beq     .Lmm_done
    blo     .Lmm_forward
    sub     r3, r0, r1
    cmp     r3, r2
    blo     .Lmm_backward
.Lmm_forward:
    // dst < src or non-overlapping: __wrap___aeabi_memcpy copies strictly low-to-high.
    b.w     __wrap___aeabi_memcpy

.Lmm_backward:
    // Overlapping copy with dst > src && dst - src < n: copy strictly high-to-low.
    adds    r0, r0, r2
    adds    r1, r1, r2

    cmp     r2, #15
    bls     .Lmm_back_scalar

    movw    r12, #:lower16:g_aeabi_fast_enabled
    movt    r12, #:upper16:g_aeabi_fast_enabled
    ldr     r3, [r12]
    cmp     r3, #0
    beq     .Lmm_back_scalar

    // Require shared mod-4 alignment for strictly aligned backward loads/stores.
    eor     r3, r0, r1
    tst     r3, #3
    bne     .Lmm_back_byte_loop

    // Align end pointers down to 4 bytes (n >= 16 here, so at most 3 bytes copied -> r2 >= 13).
.Lmm_back_fast_tail:
    tst     r0, #3
    beq     .Lmm_back_fast_aligned
    ldrb    r3, [r1, #-1]!
    strb    r3, [r0, #-1]!
    subs    r2, r2, #1
    b       .Lmm_back_fast_tail

.Lmm_back_fast_aligned:
    cmp     r2, #32
    blo     .Lmm_back_small

    push    {r4-r10, lr}
.Lmm_back_loop32:
    ldmdb   r1!, {r3-r10}
    stmdb   r0!, {r3-r10}
    subs    r2, r2, #32
    cmp     r2, #32
    bhs     .Lmm_back_loop32
    pop     {r4-r10, lr}

.Lmm_back_small:
    cmp     r2, #4
    blo     .Lmm_back_bytes
.Lmm_back_word_loop:
    ldr     r3, [r1, #-4]!
    str     r3, [r0, #-4]!
    subs    r2, r2, #4
    cmp     r2, #4
    bhs     .Lmm_back_word_loop

.Lmm_back_bytes:
    cmp     r2, #0
    beq     .Lmm_done
.Lmm_back_byte_loop:
    ldrb    r3, [r1, #-1]!
    strb    r3, [r0, #-1]!
    subs    r2, r2, #1
    bne     .Lmm_back_byte_loop

.Lmm_done:
    bx      lr

.Lmm_back_scalar:
    eor     r3, r0, r1
    tst     r3, #3
    bne     .Lmm_back_byte_loop
.Lmm_back_scalar_tail:
    tst     r0, #3
    beq     .Lmm_back_small
    ldrb    r3, [r1, #-1]!
    strb    r3, [r0, #-1]!
    subs    r2, r2, #1
    beq     .Lmm_done
    b       .Lmm_back_scalar_tail

    .size __wrap___aeabi_memmove, . - __wrap___aeabi_memmove
    .size __wrap___aeabi_memmove4, . - __wrap___aeabi_memmove4
    .size __wrap___aeabi_memmove8, . - __wrap___aeabi_memmove8

    .section .text.__wrap___aeabi_memset, "ax", %progbits
    .balign 4
    .global __wrap___aeabi_memclr
    .type __wrap___aeabi_memclr, %function
    .thumb_func
__wrap___aeabi_memclr:
    .global __wrap___aeabi_memclr4
    .type __wrap___aeabi_memclr4, %function
    .thumb_func
__wrap___aeabi_memclr4:
    .global __wrap___aeabi_memclr8
    .type __wrap___aeabi_memclr8, %function
    .thumb_func
__wrap___aeabi_memclr8:
    movs    r2, #0
    .global __wrap___aeabi_memset
    .type __wrap___aeabi_memset, %function
    .thumb_func
__wrap___aeabi_memset:
    .global __wrap___aeabi_memset4
    .type __wrap___aeabi_memset4, %function
    .thumb_func
__wrap___aeabi_memset4:
    .global __wrap___aeabi_memset8
    .type __wrap___aeabi_memset8, %function
    .thumb_func
__wrap___aeabi_memset8:
    // ARM RTABI §5.3.4 argument order: r0 = dst, r1 = n, r2 = c (byte value).
    cmp     r1, #0
    beq     .Lms_done

    uxtb    r2, r2
    cmp     r1, #4
    blo     .Lms_bytes

    // Broadcast byte in r2 across all 4 bytes of r2 (0x01010101 * c).
    orr     r2, r2, r2, lsl #8
    orr     r2, r2, r2, lsl #16

    // Align dst (r0) to 4 bytes so all subsequent stmia/str are strictly 4-byte aligned.
.Lms_align4:
    tst     r0, #3
    beq     .Lms_aligned4
    strb    r2, [r0], #1
    subs    r1, r1, #1
    b       .Lms_align4

.Lms_aligned4:
    cmp     r1, #16
    blo     .Lms_words

    // Gate stmia bursts on g_aeabi_fast_enabled (0 during CRT init / Safe Mode / MSC_VITA_AEABI_FAST=0).
    movw    r12, #:lower16:g_aeabi_fast_enabled
    movt    r12, #:upper16:g_aeabi_fast_enabled
    ldr     r3, [r12]
    cmp     r3, #0
    beq     .Lms_words

    cmp     r1, #32
    blo     .Lms_check16
    push    {r4-r9}
    mov     r3, r2
    mov     r4, r2
    mov     r5, r2
    mov     r6, r2
    mov     r7, r2
    mov     r8, r2
    mov     r9, r2
.Lms_loop32:
    stmia   r0!, {r2-r9}
    subs    r1, r1, #32
    cmp     r1, #32
    bhs     .Lms_loop32
    pop     {r4-r9}

.Lms_check16:
    cmp     r1, #16
    blo     .Lms_words
    push    {r4, r5}
    mov     r3, r2
    mov     r4, r2
    mov     r12, r2
.Lms_loop16:
    stmia   r0!, {r2, r3, r4, r12}
    subs    r1, r1, #16
    cmp     r1, #16
    bhs     .Lms_loop16
    pop     {r4, r5}

.Lms_words:
    cmp     r1, #4
    blo     .Lms_bytes
.Lms_word_loop:
    str     r2, [r0], #4
    subs    r1, r1, #4
    cmp     r1, #4
    bhs     .Lms_word_loop

.Lms_bytes:
    cmp     r1, #0
    beq     .Lms_done
.Lms_byte_loop:
    strb    r2, [r0], #1
    subs    r1, r1, #1
    bne     .Lms_byte_loop

.Lms_done:
    bx      lr

    .size __wrap___aeabi_memclr, . - __wrap___aeabi_memclr
    .size __wrap___aeabi_memclr4, . - __wrap___aeabi_memclr4
    .size __wrap___aeabi_memclr8, . - __wrap___aeabi_memclr8
    .size __wrap___aeabi_memset, . - __wrap___aeabi_memset
    .size __wrap___aeabi_memset4, . - __wrap___aeabi_memset4
    .size __wrap___aeabi_memset8, . - __wrap___aeabi_memset8
