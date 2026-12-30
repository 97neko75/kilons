#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../kernel/drivers/console.c"

static char serial[4096];
static size_t serial_len;
void serial_write(const char *s) {
    while(*s && serial_len+1<sizeof serial)serial[serial_len++]=*s++;
}
int main(void) {
    static uint8_t pixels[600][3216];
    struct framebuffer_view view={&pixels[0][0],800,600,3216,32,1,8,16,8,8,8,0};
    struct framebuffer_view *views[]={&view};
    struct fb_response reply={0,1,views};
    unsigned short size[4];
    fb_request.response=&reply;console_init();console_get_winsize(size);
    assert(screen_ready && size[0]==37 && size[1]==100 && size[2]==800 && size[3]==600);
    console_write("hello\033[31mR\033[0m!");
    assert(cells[0]=='h' && cells[5]=='R' && colors[5]==1 && colors[6]==7);
    console_write("\033[?25l\033[?25h");
    assert(row==0 && col==7);
    console_write("\033[2;3HX");
    assert(cells[width+2]=='X' && row==1 && col==3);
    console_write("\033[2K");assert(cells[width+2]==' ' && col==3);
    console_write("\033[2J\033[H");assert(row==0 && col==0);
    console_write("abc\033[2D!");assert(cells[1]=='!');
    console_clear();
    for(unsigned i=0;i<height+2;i++)console_write("abc\n");
    assert(row==height-1 && col==0 && cells[(height-2)*width]=='a');
    for(unsigned y=0;y<600;y++)for(unsigned x=3200;x<3216;x++)assert(pixels[y][x]==0);
    console_clear();
    log_len=log_start=0;
    console_write("early log\n");
    console_clear();
    size_t before=serial_len;
    console_boot_begin(false);console_boot_stage("Memory");console_boot_finish();
    assert(serial_len==before);
    assert(cells[0]=='k' && cells[1]=='i');
    assert(cells[width]=='C' && cells[width+1]=='o');
    assert(cells[3*width]=='[');
    char log[64]={0};size_t n=console_log_read(0,log,sizeof log-1);
    assert(n && strstr(log,"early log\n"));
    assert(!console_log_read(n,log,sizeof log));
    console_tty_putc('X');
    assert(console_log_read(0,log,sizeof log)==n);
    console_write("runtime");
    assert(console_log_read(0,log,sizeof log)==n+7);
    screen_ready=false;
    for(size_t i=0;i<LOG_SIZE+20;i++)console_putc('x');
    screen_ready=true;
    assert(log_len==LOG_SIZE && console_log_read(LOG_SIZE-1,log,2)==1 && log[0]=='x');
    /* Full HD defaults to 240 columns. Large text remains selectable. */
    uint8_t *hd=calloc(1080,1920*4);
    assert(hd);
    struct framebuffer_view fullhd={hd,1920,1080,1920*4,32,1,8,16,8,8,8,0};
    views[0]=&fullhd;console_init();console_get_winsize(size);
    assert(screen_ready && scale==1 && size[0]==67 && size[1]==240 &&
           size[2]==1920 && size[3]==1080);
    console_set_scale(2);console_init();console_get_winsize(size);
    assert(scale==2 && size[0]==33 && size[1]==120);
    console_set_scale(0);
    views[0]=&view;free(hd);
    view.bpp=24;console_init();assert(screen_ready);
    view.green_shift=view.red_shift;console_init();assert(!screen_ready);
    console_get_winsize(size);assert(size[0]==25 && size[1]==80 && !size[2]);
    puts("console geometry / stride / ANSI / scroll / boot log PASS");
}
