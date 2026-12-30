/* Intentionally re-includable when NDEBUG changes. */
#undef assert
#ifdef NDEBUG
#define assert(expr) ((void)0)
#else
#ifdef __cplusplus
extern "C" {
#endif
__attribute__((noreturn)) void __assert_fail(const char *,const char *,unsigned,const char *);
#ifdef __cplusplus
}
#endif
#define assert(expr) ((expr)?(void)0:__assert_fail(#expr,__FILE__,__LINE__,__func__))
#endif
#if !defined(__cplusplus) && __STDC_VERSION__ >= 201112L
#define static_assert _Static_assert
#endif
