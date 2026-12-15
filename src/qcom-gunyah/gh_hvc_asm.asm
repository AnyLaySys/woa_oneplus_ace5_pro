; SPDX-License-Identifier: GPL-2.0-only
;
; gh_hvc_asm.asm - ARM64 hypercall stubs for qcom_gunyah.sys.
;
; Gunyah encodes the call number in the HVC immediate rather than in x0, so
; these stubs are deliberately not the ARM SMCCC wrappers. Windows reserves
; x18 (KPCR in kernel mode), and Gunyah preserves it, but older firmware has
; been observed to clobber it, so every stub saves and restores it anyway.
;
; Each stub allocates a 32-byte frame, saves x19/x20 and the result pointer,
; performs the call, and stores x0..x7 into the caller's result block. They
; never raise, so no unwind directives are emitted: making the fixed frame
; visible to the unwinder only matters for functions that can fault, and an
; incorrect directive set is rejected by the assembler.
;
; AAPCS64 mapping:
; GhHvc0(ULONG64 call, GH_HVC_RESULT *out)          x0=call  x1=out
; GhHvc6(ULONG64 call, x0..x5, GH_HVC_RESULT *out)  x0=call  x1..x6=args  x7=out
; SmcccHvc1(ULONG64 fnid, GH_HVC_RESULT *out)       x0=fnid  x1=out
;
; Gunyah's vcpu_run takes x0..x5 and returns x0..x4; the wider result block
; is harmless for the calls that only use x0..x2.
;

        AREA |.text|, CODE, READONLY, ALIGN=2

; -------------------------------------------------------------------------
; VOID GhHvc0(ULONG64 CallNumber, GH_HVC_RESULT *Result)
; -------------------------------------------------------------------------
        EXPORT GhHvc0
GhHvc0
        stp     x19, x20, [sp, #-32]!
        str     x1, [sp, #16]           ; save Result pointer
        mov     x19, x18                ; preserve the Windows x18

        mov     x1, xzr
        mov     x2, xzr
        mov     x3, xzr
        mov     x4, xzr
        mov     x5, xzr
        isb
        hvc     #0

        mov     x18, x19                ; restore KPCR
        ldr     x9, [sp, #16]
        stp     x0, x1, [x9, #0]
        stp     x2, x3, [x9, #16]
        stp     x4, x5, [x9, #32]
        stp     x6, x7, [x9, #48]
        ldp     x19, x20, [sp], #32
        ret

; -------------------------------------------------------------------------
; VOID GhHvc6(ULONG64 CallNumber, x0..x5, GH_HVC_RESULT *Result)
; -------------------------------------------------------------------------
        EXPORT GhHvc6
GhHvc6
        stp     x19, x20, [sp, #-32]!
        str     x7, [sp, #16]           ; save Result pointer
        mov     x19, x18

        isb
        hvc     #0

        mov     x18, x19
        ldr     x9, [sp, #16]
        stp     x0, x1, [x9, #0]
        stp     x2, x3, [x9, #16]
        stp     x4, x5, [x9, #32]
        stp     x6, x7, [x9, #48]
        ldp     x19, x20, [sp], #32
        ret

; -------------------------------------------------------------------------
; VOID SmcccHvc1(ULONG64 FunctionId, GH_HVC_RESULT *Result)
;
; The ARM SMCCC vendor UID call uses x0 for the function ID, and HVC #0.
; -------------------------------------------------------------------------
        EXPORT SmcccHvc1
SmcccHvc1
        stp     x19, x20, [sp, #-32]!
        str     x1, [sp, #16]
        mov     x19, x18

        mov     x1, xzr
        mov     x2, xzr
        mov     x3, xzr
        isb
        hvc     #0

        mov     x18, x19
        ldr     x9, [sp, #16]
        stp     x0, x1, [x9, #0]
        stp     x2, x3, [x9, #16]
        stp     x4, x5, [x9, #32]
        stp     x6, x7, [x9, #48]
        ldp     x19, x20, [sp], #32
        ret

; -------------------------------------------------------------------------
; BOOLEAN GhCurrentElIsHypervisorGuest(VOID)
;
; TRUE when running at EL1 with EL2 implemented below us.
; -------------------------------------------------------------------------
        EXPORT GhCurrentElIsHypervisorGuest
GhCurrentElIsHypervisorGuest
        mrs     x0, CurrentEL
        lsr     x0, x0, #2
        cmp     x0, #1
        b.ne     GhNotGuest

        mrs     x1, ID_AA64PFR0_EL1
        ubfx    x1, x1, #8, #4          ; EL2 field
        cbz     x1, GhNotGuest

        mov     x0, #1
        ret
GhNotGuest
        mov     x0, #0
        ret

; -------------------------------------------------------------------------
; ULONG64 GhReadCntVct(VOID) / ULONG64 GhReadCntFrq(VOID)
; -------------------------------------------------------------------------
        EXPORT GhReadCntVct
GhReadCntVct
        isb
        mrs     x0, CNTVCT_EL0
        ret

        EXPORT GhReadCntFrq
GhReadCntFrq
        mrs     x0, CNTFRQ_EL0
        ret

; -------------------------------------------------------------------------
; VOID GhQualcommSmc(ULONG64 call, x0..x5, GH_HVC_RESULT *out)
;
; The SMC that returns the HypBootInfo address. Same shape as GhHvc6 but
; issues SMC #0; the call number is passed in x0 per the Qualcomm SCM
; convention (SIP owner, 0x02xxxxxx).
; -------------------------------------------------------------------------
        EXPORT GhQualcommSmc
GhQualcommSmc
        stp     x19, x20, [sp, #-32]!
        str     x7, [sp, #16]
        mov     x19, x18

        isb
        smc     #0

        mov     x18, x19
        ldr     x9, [sp, #16]
        stp     x0, x1, [x9, #0]
        stp     x2, x3, [x9, #16]
        stp     x4, x5, [x9, #32]
        stp     x6, x7, [x9, #48]
        ldp     x19, x20, [sp], #32
        ret

; -------------------------------------------------------------------------
; VOID GhSmc7(const struct { u64 call; u64 x0..x6; u64 out[8]; } *args)
;
; Seven-argument SMC used by the Qualcomm assign-memory-protection call,
; which needs x0..x6. Passing the arguments through a structure avoids
; depending on how the ninth register argument is laid out on the stack.
;
; Layout: 0x00 call, 0x08..0x38 x0..x6, 0x40 result block (8 x u64).
; -------------------------------------------------------------------------
        EXPORT GhSmc7
GhSmc7
        stp     x19, x20, [sp, #-32]!
        str     x21, [sp, #16]
        mov     x19, x18                ; preserve KPCR: SMC may clobber x18
        mov     x20, x0                 ; args block

        ldr     x0, [x20, #0x00]        ; call number goes in x0
        ldp     x1, x2, [x20, #0x08]
        ldp     x3, x4, [x20, #0x18]
        ldp     x5, x6, [x20, #0x28]

        isb
        smc     #0

        mov     x18, x19                ; restore KPCR immediately
        str     x0, [x20, #0x40]
        str     x1, [x20, #0x48]
        str     x2, [x20, #0x50]
        str     x3, [x20, #0x58]

        ldr     x21, [sp, #16]
        ldp     x19, x20, [sp], #32
        ret
        END
