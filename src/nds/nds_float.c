/**
 * Faster versions of the float routines that the game needs the most, which replace those of libgcc.
 *
 * Denormals are treated as zero, and there are no NaNs. Results that are exactly between two
 * floats are rounded up instead of to an even number. Results that are too large become infinity.
 */

asm(R"(
    .syntax unified
    .arch armv5te
    .arm
    .section .itcm, "ax", %progbits

.macro FUNC name
    .global \name
    .type \name, %function
\name:
.endm

    .balign 32
FUNC __aeabi_fsub
FUNC __subsf3
    eor     r1, r1, #0x80000000
FUNC __aeabi_fadd
FUNC __addsf3
    // Make r0 the larger one
    mov     r2, r0, lsl #1
    cmp     r2, r1, lsl #1
    eorlo   r12, r0, r1
    eorlo   r0, r0, r12
    eorlo   r1, r1, r12
    movlo   r2, r0, lsl #1
    // Return it if the other one is too small to matter
    mov     r3, r1, lsl #1
    movs    r3, r3, lsr #24
    bxeq    lr
    mov     r2, r2, lsr #24
    sub     r3, r2, r3
    cmp     r3, #25
    bxge    lr

    mov     r12, #0x80000000
    teq     r0, r1
    orr     r1, r12, r1, lsl #8
    and     r12, r12, r0
    mov     r0, r0, lsl #8
    orr     r0, r0, #0x80000000
    bmi     1f

    // The leading one is added to the exponent, which is why it's decreased otherwise
    adds    r0, r0, r1, lsr r3
    movcs   r0, r0, rrx
    subcc   r2, r2, #1
    cmp     r2, #254
    orr     r12, r12, r2, lsl #23
    bhs     2f
    movs    r0, r0, lsr #8
    adc     r0, r0, r12
    bx      lr

1:  subs    r0, r0, r1, lsr r3
    bxeq    lr
    clz     r3, r0
    mov     r0, r0, lsl r3
    sub     r2, r2, r3
    subs    r2, r2, #1
    movmi   r0, #0
    bxmi    lr
    orr     r12, r12, r2, lsl #23
    movs    r0, r0, lsr #8
    adc     r0, r0, r12
    bx      lr

2:  and     r12, r12, #0x80000000
    orr     r0, r12, #0x7F000000
    orr     r0, r0, #0x00800000
    bx      lr

    .balign 32
FUNC __aeabi_fmul
FUNC __mulsf3
    eor     r12, r0, r1
    and     r12, r12, #0x80000000
    mov     r2, r0, lsl #1
    movs    r2, r2, lsr #24
    movne   r3, r1, lsl #1
    movsne  r3, r3, lsr #24
    beq     3f
    add     r2, r2, r3
    mov     r3, #0x80000000
    orr     r0, r3, r0, lsl #8
    orr     r1, r3, r1, lsl #8
    umull   r3, r0, r1, r0
    sub     r2, r2, #127
    cmp     r0, #0
    movpl   r0, r0, lsl #1
    subpl   r2, r2, #1
    cmp     r2, #254
    bhs     4f
    orr     r12, r12, r2, lsl #23
    movs    r0, r0, lsr #8
    adc     r0, r0, r12
    bx      lr
4:  cmp     r2, #0
    bgt     2b
3:  mov     r0, r12
    bx      lr

/*
 * Floats can be compared like integers, but the order of negative ones is reversed
 */
.macro COMPARE name, positive, negative, zeros
    .balign 16
FUNC \name
    orrs    r2, r0, r1
    bmi     1f
    cmp     r0, r1
    mov     r0, #0
    mov\positive r0, #1
    bx      lr
1:  movs    r2, r2, lsl #1
    moveq   r0, #\zeros
    bxeq    lr
    teq     r0, r1
    bmi     2f
    cmp     r1, r0
    mov     r0, #0
    mov\positive r0, #1
    bx      lr
2:  cmp     r0, r1
    mov     r0, #0
    mov\positive r0, #1
    bx      lr
.endm

    COMPARE __aeabi_fcmplt, lt, gt, 0
    COMPARE __aeabi_fcmple, le, ge, 1
    COMPARE __aeabi_fcmpgt, gt, lt, 0
    COMPARE __aeabi_fcmpge, ge, le, 1

    .balign 16
FUNC __aeabi_fcmpeq
    subs    r2, r0, r1
    orrne   r0, r0, r1
    movsne  r2, r0, lsl #1
    mov     r0, #0
    moveq   r0, #1
    bx      lr

FUNC __aeabi_ui2f
FUNC __floatunsisf
    mov     r12, #0
    b       5f
FUNC __aeabi_i2f
FUNC __floatsisf
    ands    r12, r0, #0x80000000
    rsbmi   r0, r0, #0
5:  cmp     r0, #0
    bxeq    lr
    clz     r3, r0
    mov     r0, r0, lsl r3
    rsb     r3, r3, #157
    orr     r12, r12, r3, lsl #23
    movs    r0, r0, lsr #8
    adc     r0, r0, r12
    bx      lr

FUNC __aeabi_f2iz
FUNC __fixsfsi
    mov     r2, r0, lsl #1
    mov     r2, r2, lsr #24
    rsbs    r2, r2, #158
    ble     6f
    mov     r3, r0, lsl #8
    orr     r3, r3, #0x80000000
    cmp     r0, #0
    mov     r0, r3, lsr r2
    rsbmi   r0, r0, #0
    bx      lr
6:  cmp     r0, #0
    mov     r0, #0x80000000
    subpl   r0, r0, #1
    bx      lr
    .pool
    .text
)");

#define SQRTCNT (*(volatile unsigned short*) 0x040002B0)
#define SQRT_RESULT (*(volatile unsigned*) 0x040002B4)
#define SQRT_PARAM (*(volatile unsigned long long*) 0x040002B8)

/**
 * Use the hardware for square roots. Interrupts may need it too.
 */
__attribute__((section(".itcm"), target("arm"))) float sqrtf(float x) {
    union {
        float f;
        unsigned i;
    } u = { x };
    unsigned exponent = u.i >> 23, mantissa = (u.i & 0x7FFFFF) | 0x800000, state, result;

    if (exponent == 0 || exponent >= 0xFF) { // zero, negative or infinite
        return (exponent == 0xFF) ? x : 0.0f;
    }
    if (!(exponent & 1)) {
        mantissa <<= 1;
    }
    asm volatile("mrs %0, cpsr\n orr r12, %0, #0x80\n msr cpsr_c, r12" : "=r"(state) : : "r12", "memory");
    SQRTCNT = 1;
    SQRT_PARAM = (unsigned long long) mantissa << 25;
    while (SQRTCNT & 0x8000) {}
    result = SQRT_RESULT;
    asm volatile("msr cpsr_c, %0" : : "r"(state) : "memory");

    // The result has 25 bits, where the highest one adds to the exponent
    u.i = ((result + 1) >> 1) + (((exponent + 1) / 2 + 62) << 23);
    return u.f;
}
