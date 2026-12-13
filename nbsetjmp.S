@ nbsetjmp.S -- setjmp/longjmp for the module, in ARM assembly.
@
@ WHY THE MODULE NEEDS THESE AT ALL: FreeType validates a font's `cmap`
@ sub-tables with an exception-style helper (src/sfnt/ttcmap.c ->
@ ft_validator_error -> longjmp).  That is not an optional path -- it is how
@ FreeType ABANDONS a malformed table without unwinding by hand.  A font that
@ is subtly broken must come out as "face refused", not as a jump into nowhere,
@ so the primitive has to be real, not a stub.
@
@ The convention is the ARM EABI one, derived from the callee-saved register set
@ in the architecture reference (r4-r11, sp, lr) -- there is no firmware SVC
@ here and nothing to reverse-engineer.  newlib's jmp_buf on this toolchain is
@ `long long[20]` = 160 bytes, so the 12 words written below fit with room to
@ spare.
@
@ Register use:
@   setjmp(env)      r0 = env      -> returns 0
@   longjmp(env, v)  r0 = env, r1 = v -> returns v (never 0) from setjmp

    .syntax unified
    .arm
    .text
    .align 2

    .global setjmp
    .type   setjmp, %function
setjmp:
    stmia   r0!, {r4-r11}
    mov     r1, sp
    stmia   r0!, {r1, lr}
    mov     r0, #0
    bx      lr
    .size   setjmp, . - setjmp

    .global longjmp
    .type   longjmp, %function
longjmp:
    ldmia   r0!, {r4-r11}
    ldmia   r0!, {r2, lr}
    mov     sp, r2
    mov     r0, r1
    cmp     r0, #0
    moveq   r0, #1              @ longjmp(env, 0) must still look like a return
    bx      lr
    .size   longjmp, . - longjmp

    .global _setjmp
    .global _longjmp
_setjmp:
    b       setjmp
_longjmp:
    b       longjmp
