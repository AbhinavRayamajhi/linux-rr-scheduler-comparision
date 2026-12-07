# Directories
KDIR := /lib/modules/$(shell uname -r)/build
BDIR := $(CURDIR)/build
MDIR := $(BDIR)/module

TARGET := $(BDIR)/linux_rr

# Compiler & Flags
CC := gcc
CFLAGS := -Wall -Wextra -Iinclude

# Source & Headers
SRCS := src/linux_rr_comparison.c src/simulator.c src/workload.c
HDRS := include/simulator.h include/workload.h include/sched_capture.h


.PHONY: all module clean

all: module $(TARGET)

module:
	mkdir -p $(MDIR)
	cp -u include/sched_capture.h src/sched_switch_hook.c src/Makefile $(MDIR)
	$(MAKE) -C $(KDIR) M=$(MDIR) modules

$(TARGET): $(SRCS) $(HDRS)
	mkdir -p $(BDIR)
	$(CC) $(CFLAGS) -o $@ $(SRCS)

clean:
	-$(MAKE) -C $(KDIR) M=$(MDIR) clean
	rm -rf $(BDIR)
