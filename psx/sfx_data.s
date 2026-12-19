# The SPU sound bank (tools/make_sfx.py), copied into SPU RAM at startup.
	.section .rodata
	.balign 64
	.global sfx_bank
	.global sfx_bank_end
sfx_bank:
	.incbin "sfx.bin"
sfx_bank_end:
