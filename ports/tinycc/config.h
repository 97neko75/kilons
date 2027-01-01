/* AMD64 kilons target. The compiler runs in userspace. */
#define TCC_VERSION "0.9.27-kilons"
#define CONFIG_TCCDIR "/usr/lib/tcc"
#define CONFIG_TCC_SYSINCLUDEPATHS "/usr/include:/usr/lib/tcc/include"
#define CONFIG_TCC_LIBPATHS "/usr/lib:/lib"
#define CONFIG_TCC_CRTPREFIX "/usr/lib"
#define CONFIG_TCC_ELFINTERP "/lib/ld-kilons.so.1"
#define CONFIG_TCCBOOT 1
#define CONFIG_TCC_STATIC 1
#define CONFIG_TCC_KILONS 1
#define TCC_TARGET_X86_64 1
#define ONE_SOURCE 1
