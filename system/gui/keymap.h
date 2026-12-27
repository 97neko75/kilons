#ifndef KILONS_GUI_KEYMAP_H
#define KILONS_GUI_KEYMAP_H
#ifdef __cplusplus
extern "C" {
#endif
/* Translate the current US-layout keyboard state to an ASCII character. */
struct kg_keys {unsigned char down[128];int caps;};
int kg_key_char(struct kg_keys *,int code,int pressed);
#ifdef __cplusplus
}
#endif
#endif
