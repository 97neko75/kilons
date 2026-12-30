# Standalone build. Use KILONS=1 for the kilons amd64 userspace ABI.
ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
BUILD_DIR ?= $(ROOT)/ports/gles2/build/$(if $(filter 1,$(KILONS)),kilons,host)
CC ?= cc
AR ?= ar
CFLAGS ?= -O2 -Wall -Wextra -Werror
CPPFLAGS += -I$(ROOT)/ports/gles2/include -I$(ROOT)/system/gui -I$(ROOT)/include
CFLAGS += -std=c11

ifeq ($(KILONS),1)
CPPFLAGS += -nostdinc -isystem $(ROOT)/system/libc/include -isystem $(shell $(CC) -print-file-name=include)
CFLAGS += -ffreestanding -fno-stack-protector -fno-pie -m64 -mno-red-zone -mno-avx -mno-mmx
else
CPPFLAGS += -D_GNU_SOURCE
endif

OBJECTS := $(addprefix $(BUILD_DIR)/,gles2.o glsl.o virgl_client.o virgl_pipeline.o)
LIB := $(BUILD_DIR)/libkilons-gles2.a

.PHONY: all clean
all: $(LIB)

$(BUILD_DIR):
	mkdir -p $@

$(BUILD_DIR)/gles2.o: $(ROOT)/ports/gles2/gles2.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/glsl.o: $(ROOT)/ports/gles2/glsl.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/virgl_client.o: $(ROOT)/system/gui/virgl_client.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/virgl_pipeline.o: $(ROOT)/system/gui/virgl_pipeline.c | $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(LIB): $(OBJECTS)
	$(AR) rcs $@ $^

clean:
	rm -f $(OBJECTS) $(OBJECTS:.o=.d) $(LIB)

-include $(OBJECTS:.o=.d)
