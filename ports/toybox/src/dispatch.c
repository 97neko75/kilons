#include "toys.h"
#include "help.h"
#define TOY(n, fn, opt, help) void fn(void);
#include "applets.h"
#undef TOY
struct toy_context toys;
union global_union this;
char toybuf[4096], libbuf[4096];
const char *toybox_version = "887dc659 (kilons v0.6.22 port)";
static struct toy_list applets[] = {
#define TOY(n, fn, opt, help) {#n, fn, opt, 0, help},
#include "applets.h"
#undef TOY
};
static struct toy_list multiplexer = {"toybox", 0, 0, 0, ""};

void show_help(int full)
{
  (void)full;
  if (toys.which == &multiplexer) {
    puts("usage: toybox [COMMAND [ARG...]]\n       toybox --list | --version");
    return;
  }
  puts(toys.which->help);
}

void check_help(char **arg)
{
  if (!arg || !*arg || toys.which == &multiplexer ||
      !strcmp(toys.which->name, "true") || !strcmp(toys.which->name, "false")) return;
  if (!strcmp(*arg, "--help")) { show_help(1); xexit(); }
  if (!strcmp(*arg, "--version")) {
    printf("toybox %s\n", toybox_version);
    xexit();
  }
}

int main(int argc, char **argv)
{
  (void)argc;
  const char *name = strrchr(argv[0], '/');
  name = name ? name+1 : argv[0];
  toys.which = &multiplexer;
  if (!strcmp(name, "toybox")) {
    if (!argv[1] || !strcmp(argv[1], "--list")) {
      for (size_t i=0; i<ARRAY_LEN(applets); i++) puts(applets[i].name);
      xexit();
    }
    if (!strcmp(argv[1], "--help")) { show_help(1); xexit(); }
    if (!strcmp(argv[1], "--version")) { printf("toybox %s\n", toybox_version); xexit(); }
    argv++;
    name = strrchr(argv[0], '/');
    name = name ? name+1 : argv[0];
  }
  for (size_t i=0; i<ARRAY_LEN(applets); i++) if (!strcmp(name, applets[i].name)) {
    toys.which = applets+i;
    toys.argv = argv;
    toys.toycount = ARRAY_LEN(applets);
    if (toys.which->options) get_optflags();
    else {
      toys.optargs = argv+1;
      while (toys.optargs[toys.optc]) toys.optc++;
      check_help(toys.optargs);
    }
    toys.which->toy_main();
    xexit();
  }
  fprintf(stderr, "toybox: unknown command: %s\n", name);
  return 127;
}
