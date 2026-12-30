# The selected applets are built against the kilons libc and startup ABI.
TOYBOX_DIR := ports/toybox
TOYBOX_SRC := $(TOYBOX_DIR)/src/dispatch.c $(TOYBOX_DIR)/src/runtime_upstream.c \
    $(TOYBOX_DIR)/src/lib/args.c $(TOYBOX_DIR)/src/lib/llist.c \
    $(sort $(wildcard $(TOYBOX_DIR)/src/toys/*/*.c))
TOYBOX_OBJS := $(patsubst $(TOYBOX_DIR)/src/%.c,$(BUILD)/toybox/%.o,$(TOYBOX_SRC))
TOYBOX_CPP := -I$(TOYBOX_DIR)/compat -I$(TOYBOX_DIR)
TOYBOX_CFLAGS := -std=gnu11 -O2 -funsigned-char -fno-strict-aliasing -ffunction-sections -fdata-sections \
    -ffreestanding -fno-stack-protector -fno-pie -m64 -mno-red-zone -mno-avx -mno-mmx \
    -Werror=implicit-function-declaration
TOYBOX_APPLETS := $(shell cat $(TOYBOX_DIR)/applets.txt)
TOYBOX_INSTALL := /bin/toybox=$(BUILD)/user_toybox.elf \
    /usr/share/licenses/toybox/LICENSE=+$(TOYBOX_DIR)/src/LICENSE \
    $(foreach app,$(TOYBOX_APPLETS),/usr/toybox/bin/$(app)=@/bin/toybox)

$(BUILD)/toybox/%.o: $(TOYBOX_DIR)/src/%.c $(wildcard $(TOYBOX_DIR)/compat/*.h) \
        $(TOYBOX_DIR)/src/lib/toyflags.h $(USER_HEADERS) | $(BUILD)
	mkdir -p $(@D)
	$(CC) $(TOYBOX_CFLAGS) -MMD -MP -nostdinc -isystem system/libc/include \
	    -isystem "$(shell $(CC) -print-file-name=include)" $(TOYBOX_CPP) -c $< -o $@

$(BUILD)/user_toybox.elf: $(TOYBOX_OBJS) $(BUILD)/crt0.o $(BUILD)/libc.a system/init/user.ld
	$(CC) $(USER_LINK) $(TOYBOX_OBJS) $(BUILD)/crt0.o $(BUILD)/libc.a -o $@

# Host binary exercises the same selected source and dispatch code with host libc.
$(BUILD)/toybox-host/toybox: $(TOYBOX_SRC) $(wildcard $(TOYBOX_DIR)/compat/*.h) \
        $(TOYBOX_DIR)/src/lib/toyflags.h | $(BUILD)
	mkdir -p $(@D)
	$(CC) $(TOYBOX_CFLAGS) -D_GNU_SOURCE -no-pie $(TOYBOX_CPP) $(TOYBOX_SRC) -Wl,--gc-sections -o $@

.PHONY: check-toybox check-toybox-guest
check-toybox: $(BUILD)/toybox-host/toybox $(BUILD)/user_toybox.elf
	python3 -B tests/toybox_test.py $(BUILD)/toybox-host/toybox
	@test -z "$$($(shell $(CC) -print-prog-name=nm) -u $(BUILD)/user_toybox.elf)" || { echo 'Toybox has unresolved symbols'; exit 1; }
check-toybox-guest: iso
	python3 -B tests/qemu_toybox_test.py $(BUILD)/kilons.iso
-include $(TOYBOX_OBJS:.o=.d)

.PHONY: check-toybox-libc
check-toybox-libc: | $(BUILD)
	mkdir -p $(BUILD)/toybox-libc-test
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fno-builtin -nostdinc \
	    -isystem system/libc/include -isystem "$(shell $(CC) -print-file-name=include)" \
	    -Dbasename=kilons_basename -Ddirname=kilons_dirname \
	    -c system/libc/libgen.c -o $(BUILD)/toybox-libc-test/libgen.o
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror -fno-builtin -nostdinc \
	    -isystem system/libc/include -isystem "$(shell $(CC) -print-file-name=include)" \
	    -ffunction-sections -fdata-sections -Dstrcasecmp=kilons_strcasecmp -Dstrncasecmp=kilons_strncasecmp \
	    -c system/libc/strings.c -o $(BUILD)/toybox-libc-test/strings.o
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror tests/host_toybox_libc_test.c \
	    $(BUILD)/toybox-libc-test/libgen.o $(BUILD)/toybox-libc-test/strings.o -Wl,--gc-sections -o $(BUILD)/host_toybox_libc_test
	$(BUILD)/host_toybox_libc_test

check-toybox: check-toybox-libc
