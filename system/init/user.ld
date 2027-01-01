ENTRY(_start)
PHDRS { text PT_LOAD FLAGS(5); data PT_LOAD FLAGS(6); tls PT_TLS FLAGS(4); eh 0x6474e550 FLAGS(4); }
SECTIONS {
  . = 0x32000000;
  __kilons_text_start = .;
  .text : { *(.text*) *(.rodata*) } :text
  .eh_frame_hdr : {
    __kilons_eh_hdr_start = .;
    *(.eh_frame_hdr)
    __kilons_eh_hdr_end = .;
  } :text :eh
  .eh_frame : { KEEP(*(.eh_frame)) } :text
  __kilons_text_end = .;
  . = ALIGN(4096);
  .data : { *(.data*) } :data
  .init_array : {
    __init_array_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.init_array.*))) KEEP(*(.init_array))
    __init_array_end = .;
  } :data
  /* Bare-metal GNU targets may emit legacy constructors. */
  .legacy_ctors : {
    __ctors_start = .;
    KEEP(*(.ctors)) KEEP(*(SORT_BY_NAME(.ctors.*)))
    __ctors_end = .;
  } :data
  .fini_array : {
    __fini_array_start = .;
    KEEP(*(SORT_BY_INIT_PRIORITY(.fini_array.*))) KEEP(*(.fini_array))
    __fini_array_end = .;
  } :data
  .legacy_dtors : {
    __dtors_start = .;
    KEEP(*(.dtors)) KEEP(*(SORT_BY_NAME(.dtors.*)))
    __dtors_end = .;
  } :data
  .tdata : { *(.tdata*) } :data :tls
  .tbss (NOLOAD) : { *(.tbss*) *(.tcommon) } :data :tls
  . = ALIGN(16);
  .bss : { *(.bss*) *(COMMON) } :data
  /DISCARD/ : { *(.note*) *(.comment*) }
}
