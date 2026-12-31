.global __restore_rt
.hidden __restore_rt
.type __restore_rt,@function
__restore_rt:
 .byte 0xb8,0x0f,0,0,0,0xcd,0x80
 ud2
.size __restore_rt,.-__restore_rt
