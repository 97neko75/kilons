/* Compile with the installed SDK headers alone. */
#include <sys/soundcard.h>
#include <sys/fb.h>
#include <sys/input_event.h>
#include <sys/ioctl.h>
_Static_assert(sizeof(audio_buf_info)==16,"OSS buffer info ABI");
_Static_assert(sizeof(struct kilons_input_event)==16,"input event ABI");
int main(void) {
    audio_buf_info space={0};
    struct fb_var_screeninfo mode={0};
    return ioctl(-1,SNDCTL_DSP_GETOSPACE,&space)+ioctl(-1,FBIOGET_VSCREENINFO,&mode);
}
