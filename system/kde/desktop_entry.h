#ifndef KILONS_DESKTOP_ENTRY_H
#define KILONS_DESKTOP_ENTRY_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Desktop Entry files are data. Exec is parsed into argv without a shell. */
#define KD_NAME 256
#define KD_PATH 512
#define KD_EXEC 2048
#define KD_ARGS 64
#define KD_ARG_BYTES 8192
struct kd_entry {
    char id[KD_PATH],path[KD_PATH],name[KD_NAME],exec[KD_EXEC];
    char icon[KD_NAME],directory[KD_PATH],try_exec[KD_PATH];
    int hidden,terminal,dbus_activatable,visible;
};
struct kd_argv {char *v[KD_ARGS+1];char data[KD_ARG_BYTES];size_t count,used;};
struct kd_catalog {struct kd_entry *entries;size_t count,capacity;};
/* Return 0 on success, -1 on malformed input or I/O error. */
int kd_entry_read(struct kd_entry *,const char *path,const char *id,
                  const char *locale,const char *desktops);
int kd_entry_argv(const struct kd_entry *,const char *const *files,
                  const char *const *uris,struct kd_argv *);
int kd_catalog_load(struct kd_catalog *,const char *data_home,const char *data_dirs,
                    const char *locale,const char *desktops);
/* Include non-hidden entries that are not displayed in the application menu. */
int kd_catalog_load_all(struct kd_catalog *,const char *data_home,const char *data_dirs,
                        const char *locale,const char *desktops);
void kd_catalog_free(struct kd_catalog *);
int kd_entry_available(const struct kd_entry *);
/* Starts a child, honoring Path and Terminal. Caller owns wait/reaping. */
int kd_entry_launch(const struct kd_entry *,const char *const *files,
                    const char *const *uris,const char *terminal);
#ifdef __cplusplus
}
#endif
#endif
