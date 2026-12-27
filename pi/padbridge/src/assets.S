// SPDX-License-Identifier: GPL-3.0-only
// Toffee's standby clip and "nothing changed" picture, embedded so the service is a single file.
    .section .rodata
    .balign 8
    .global standby_start, standby_end, hold_start, hold_end
standby_start:
    .incbin "assets/standby-idr-p.drc"
standby_end:
    .balign 8
hold_start:
    .incbin "assets/hold-p.drc"
hold_end:
#if defined(__linux__) && defined(__ELF__)
    .section .note.GNU-stack,"",%progbits
#endif
