// AppleVPKeyStore _hw_crypt replacement: AES-256-CBC via the kernel's corecrypto, keyed with a fixed
// UID (no SEP/IOAESAccelerator on the Pi). From upstream patch_boot26_full.py; nop slots become BLs.
.text
.global _hw_crypt
_hw_crypt:
    bti     c
    pacibsp
    tst     w4, #0xf
    b.eq    1f
    mov     w0, #0
    ret
1:
    cbnz    w4, 2f
    mov     w0, #1
    ret
2:
    sub     sp, sp, #0x180
    stp     x21, x22, [sp, #0x150]
    stp     x19, x20, [sp, #0x160]
    stp     x29, x30, [sp, #0x170]
    add     x29, sp, #0x170

    mov     w19, w0
    cmp     w19, #0
    csel    x20, x2, x3, ne
    csel    x21, x3, x2, ne
    lsr     w22, w4, #4

    stp     xzr, xzr, [sp, #0x140]
    cbz     x1, 3f
    ldp     x8, x9, [x1]
    stp     x8, x9, [sp, #0x140]
3:
    adr     x0, uid_key
    mov     x1, sp
    cbz     w19, do_decrypt

do_encrypt:
.global bl_enc_key
bl_enc_key:
    nop
    mov     x0, x20
    add     x1, sp, #0x140
    mov     w2, w22
    mov     x3, x21
    mov     x4, sp
.global bl_enc_cbc
bl_enc_cbc:
    nop
    b       done

do_decrypt:
.global bl_dec_key
bl_dec_key:
    nop
    mov     x0, x20
    add     x1, sp, #0x140
    mov     w2, w22
    mov     x3, x21
    mov     x4, sp
.global bl_dec_cbc
bl_dec_cbc:
    nop

done:
    cmp     w0, #0
    cset    w0, eq

    ldp     x29, x30, [sp, #0x170]
    ldp     x19, x20, [sp, #0x160]
    ldp     x21, x22, [sp, #0x150]
    add     sp, sp, #0x180
    ret

    .balign 16
uid_key:
    .ascii  "RavynOS-Pi5-BCM2712-AKS-UID-Key!"
