.global __unmapself
.hidden __unmapself
.type __unmapself,@function
__unmapself:
 mov $11,%eax
 int $0x80
 xor %edi,%edi
 mov $601,%eax
 int $0x80
 ud2
