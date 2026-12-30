struct basename_data {
  char *s;
};
struct head_data {
  long c, n;

  int file_no;
};
struct wc_data {
  unsigned long totals[5];
};
struct uniq_data {
  long w, s, f;

  long repeats;
};
struct cmp_data {
  long n;

  int fd;
  char *name;
};
struct tee_data {
  void *outputs;
  int out;
};
struct base64_data {
  long w;

  unsigned total;
  unsigned n;  // number of bits used in encoding. 5 for base32, 6 for base64
  unsigned align;  // number of bits to align to
};
struct tac_data {
  struct double_list *dl;
};
struct strings_data {
  long n;
  char *t;
};
extern union global_union {
  struct basename_data basename;
  struct head_data head;
  struct wc_data wc;
  struct uniq_data uniq;
  struct cmp_data cmp;
  struct tee_data tee;
  struct base64_data base64;
  struct tac_data tac;
  struct strings_data strings;
} this;
