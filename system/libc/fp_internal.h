#ifndef KILONS_FP_INTERNAL_H
#define KILONS_FP_INTERNAL_H
/* Return an allocated unsigned representation, or NULL on error.
 * The caller emits the sign and field padding. */
char *kilons_format_double(double,int,int,int);
int kilons_double_negative(double);
char *kilons_format_long_double(long double,int,int,int);
int kilons_long_double_negative(long double);
#endif
