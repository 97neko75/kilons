#ifndef KILONS_TCC_VA_TYPE_H
#define KILONS_TCC_VA_TYPE_H
/* SysV AMD64 va_list layout used by the in-guest TinyCC runtime. */
typedef struct {
    unsigned int gp_offset, fp_offset;
    union { unsigned int overflow_offset; char *overflow_arg_area; };
    char *reg_save_area;
} __kilons_tcc_va_list_struct;
typedef __kilons_tcc_va_list_struct __kilons_tcc_va_list[1];
#endif
