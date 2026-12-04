/* Original model-wide first-stage data. The builder supplies the validated,
 * word-padded SDRAM runtime; no unit identity or Apple image is embedded. */
.section .rodata.embedded_runtime,"a",%progbits
.balign 4
.global ln_n58_embedded_runtime_start
ln_n58_embedded_runtime_start:
    .incbin "embedded_runtime.bin"
.global ln_n58_embedded_runtime_end
ln_n58_embedded_runtime_end:
#ifdef LINNET_N58_EMBEDDED_APPLE
.balign 4
.global ln_n58_embedded_apple_start, ln_n58_embedded_apple_end
ln_n58_embedded_apple_start:
    .incbin "embedded_apple.bin"
ln_n58_embedded_apple_end:
#endif
#ifdef LINNET_N58_INSTALLATION_TEMPLATE
.balign 4
.global ln_n58_installation_template_start,ln_n58_installation_template_end
ln_n58_installation_template_start:
    .incbin "installation.bin"
ln_n58_installation_template_end:
#endif
