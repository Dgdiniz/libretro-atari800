# Tests for libretro/savedisk.c, what a game writes on its disks.
# Run by hand:
#   make check
#   make check SANITIZER=address,undefined

CORE   := ../..
CC     ?= cc
TARGET := savedisk_test

CFLAGS ?= -O1 -g
CFLAGS += -Wall -Wextra -Wdeclaration-after-statement -I$(CORE)/libretro -I$(CORE)/libretro/libretro-common/include
ifneq ($(SANITIZER),)
CFLAGS  += -fsanitize=$(SANITIZER) -fno-omit-frame-pointer
LDFLAGS += -fsanitize=$(SANITIZER)
endif

check: $(TARGET)
	rm -rf savedisk_test_tmp && mkdir savedisk_test_tmp
	./$(TARGET) savedisk_test_tmp
	rm -rf savedisk_test_tmp

$(TARGET): savedisk_test.c $(CORE)/libretro/savedisk.c $(CORE)/libretro/savedisk.h
	$(CC) $(CFLAGS) savedisk_test.c $(CORE)/libretro/savedisk.c -o $@ $(LDFLAGS)

clean:
	rm -rf $(TARGET) savedisk_test_tmp

.PHONY: check clean
