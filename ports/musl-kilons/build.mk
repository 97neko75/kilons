# musl is built out of tree using its upstream build system.
MUSL_ROOT := $(abspath vendor/musl)
MUSL_BUILD := $(abspath $(BUILD)/musl)
MUSL_INC := -Isystem/libc/include -Iports/musl-kilons/include
MUSL_PORT_SRCS := $(wildcard ports/musl-kilons/src/*.c)
MUSL_PORT_OBJS := $(patsubst ports/musl-kilons/src/%.c,$(BUILD)/musl-port/%.o,$(MUSL_PORT_SRCS))
$(BUILD)/musl-port/%.o: ports/musl-kilons/src/%.c $(wildcard ports/musl-kilons/src/*.h) $(wildcard system/libc/include/*.h) | $(BUILD) $(MUSL_BUILD)/lib/libc.a
	mkdir -p $(@D)
	$(CC) $(filter-out -D_GNU_SOURCE,$(USER_CFLAGS)) -fno-strict-aliasing -Wno-unused-parameter -Wno-unused-value -Dhidden=__attribute__\(\(visibility\(\"hidden\"\)\)\) -D_GNU_SOURCE -I$(MUSL_BUILD)/obj/include $(MUSL_INC) -I$(MUSL_ROOT)/src/internal -I$(MUSL_ROOT)/src/network -I$(MUSL_ROOT)/arch/x86_64 -c $< -o $@
$(BUILD)/musl-port/%.o: ports/musl-kilons/src/%.S | $(BUILD)
	mkdir -p $(@D)
	$(CC) $(ASFLAGS) -c $< -o $@
# Track all source and header changes, including the native syscall port.
MUSL_INPUTS := $(shell find vendor/musl/src vendor/musl/arch vendor/musl/include -type f) vendor/musl/Makefile ports/musl-kilons/build.sh
$(MUSL_BUILD)/lib/libc.a: $(MUSL_INPUTS) | $(BUILD)
	+CC="$(CC)" AR="$(AR)" MAKE="$(MAKE)" sh ports/musl-kilons/build.sh "$(MUSL_BUILD)" > $(BUILD)/musl-build.log 2>&1 || { tail -40 $(BUILD)/musl-build.log; exit 1; }
# GCC supplies the complex arithmetic helpers used by C99 expressions.
GCC_RUNTIME := $(shell $(CC) -print-libgcc-file-name)
GCC_COMPLEX := _mulsc3.o _muldc3.o _mulxc3.o _divsc3.o _divdc3.o _divxc3.o
$(BUILD)/gcc-complex/.ready: | $(BUILD)
	mkdir -p $(@D)
	cd $(@D) && $(AR) x "$(GCC_RUNTIME)" $(GCC_COMPLEX)
	touch $@
$(BUILD)/libc.a: $(MUSL_PORT_OBJS) $(BUILD)/musl-port/context_amd64.o $(BUILD)/gcc-complex/.ready $(MUSL_BUILD)/lib/libc.a
	rm -f $@.tmp
	{ echo "create $@.tmp"; echo "addlib $(MUSL_BUILD)/lib/libc.a"; $(foreach o,$(MUSL_PORT_OBJS),echo "addmod $(o)";) echo "addmod $(BUILD)/musl-port/context_amd64.o"; $(foreach o,$(GCC_COMPLEX),echo "addmod $(BUILD)/gcc-complex/$(o)";) echo save; echo end; } | $(AR) -M
	mv $@.tmp $@
$(BUILD)/crt0.o: ports/musl-kilons/src/start.S | $(BUILD)
	$(CC) $(ASFLAGS) -c $< -o $@
