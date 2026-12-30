/* Selected option masks generated from upstream generated/flags.h. */
#ifdef FORCE_FLAGS
#define FORCED_FLAG 1LL
#else
#define FORCED_FLAG 0LL
#endif

#ifdef FOR_base64
#define CLEANUP_base64
#ifndef TT
#define TT this.base64
#endif
#define FLAG_w (1LL<<0)
#define FLAG_i (1LL<<1)
#define FLAG_d (1LL<<2)
#endif

#ifdef FOR_basename
#define CLEANUP_basename
#ifndef TT
#define TT this.basename
#endif
#define FLAG_s (1LL<<0)
#define FLAG_a (1LL<<1)
#endif

#ifdef FOR_cat
#define CLEANUP_cat
#ifndef TT
#define TT this.cat
#endif
#define FLAG_e (1LL<<0)
#define FLAG_t (1LL<<1)
#define FLAG_v (1LL<<2)
#define FLAG_u (1LL<<3)
#endif

#ifdef FOR_cmp
#define CLEANUP_cmp
#ifndef TT
#define TT this.cmp
#endif
#define FLAG_n (1LL<<0)
#define FLAG_s (1LL<<1)
#define FLAG_l (1LL<<2)
#endif

#ifdef FOR_comm
#define CLEANUP_comm
#ifndef TT
#define TT this.comm
#endif
#define FLAG_1 (1LL<<0)
#define FLAG_2 (1LL<<1)
#define FLAG_3 (1LL<<2)
#endif

#ifdef FOR_dirname
#define CLEANUP_dirname
#ifndef TT
#define TT this.dirname
#endif
#endif

#ifdef FOR_echo
#define CLEANUP_echo
#ifndef TT
#define TT this.echo
#endif
#define FLAG_n (1LL<<0)
#define FLAG_e (1LL<<1)
#define FLAG_E (1LL<<2)
#endif

#ifdef FOR_false
#define CLEANUP_false
#ifndef TT
#define TT this.false
#endif
#endif

#ifdef FOR_head
#define CLEANUP_head
#ifndef TT
#define TT this.head
#endif
#define FLAG_v (1LL<<0)
#define FLAG_q (1LL<<1)
#define FLAG_c (1LL<<2)
#define FLAG_n (1LL<<3)
#endif

#ifdef FOR_printenv
#define CLEANUP_printenv
#ifndef TT
#define TT this.printenv
#endif
#define FLAG_0 (1LL<<0)
#define FLAG_null (1LL<<1)
#endif

#ifdef FOR_printf
#define CLEANUP_printf
#ifndef TT
#define TT this.printf
#endif
#endif

#ifdef FOR_pwd
#define CLEANUP_pwd
#ifndef TT
#define TT this.pwd
#endif
#define FLAG_P (1LL<<0)
#define FLAG_L (1LL<<1)
#endif

#ifdef FOR_rev
#define CLEANUP_rev
#ifndef TT
#define TT this.rev
#endif
#endif

#ifdef FOR_sleep
#define CLEANUP_sleep
#ifndef TT
#define TT this.sleep
#endif
#endif

#ifdef FOR_strings
#define CLEANUP_strings
#ifndef TT
#define TT this.strings
#endif
#define FLAG_o (1LL<<0)
#define FLAG_f (1LL<<1)
#define FLAG_n (1LL<<2)
#define FLAG_a (1LL<<3)
#define FLAG_t (1LL<<4)
#endif

#ifdef FOR_sync
#define CLEANUP_sync
#ifndef TT
#define TT this.sync
#endif
#endif

#ifdef FOR_tac
#define CLEANUP_tac
#ifndef TT
#define TT this.tac
#endif
#endif

#ifdef FOR_tee
#define CLEANUP_tee
#ifndef TT
#define TT this.tee
#endif
#define FLAG_a (1LL<<0)
#define FLAG_i (1LL<<1)
#endif

#ifdef FOR_true
#define CLEANUP_true
#ifndef TT
#define TT this.true
#endif
#endif

#ifdef FOR_uname
#define CLEANUP_uname
#ifndef TT
#define TT this.uname
#endif
#define FLAG_s (1LL<<0)
#define FLAG_n (1LL<<1)
#define FLAG_r (1LL<<2)
#define FLAG_v (1LL<<3)
#define FLAG_m (1LL<<4)
#define FLAG_o (1LL<<5)
#define FLAG_a (1LL<<6)
#define FLAG_p (1LL<<7)
#endif

#ifdef FOR_uniq
#define CLEANUP_uniq
#ifndef TT
#define TT this.uniq
#endif
#define FLAG_u (1LL<<0)
#define FLAG_d (1LL<<1)
#define FLAG_c (1LL<<2)
#define FLAG_i (1LL<<3)
#define FLAG_z (1LL<<4)
#define FLAG_w (1LL<<5)
#define FLAG_s (1LL<<6)
#define FLAG_f (1LL<<7)
#endif

#ifdef FOR_wc
#define CLEANUP_wc
#ifndef TT
#define TT this.wc
#endif
#define FLAG_l (1LL<<0)
#define FLAG_w (1LL<<1)
#define FLAG_m (1LL<<2)
#define FLAG_c (1LL<<3)
#define FLAG_L (1LL<<4)
#endif

#ifdef FOR_yes
#define CLEANUP_yes
#ifndef TT
#define TT this.yes
#endif
#endif
