CC ?= cc
CFLAGS ?= -std=c11 -O2 -g -Wall -Wextra -Wpedantic -Werror
CPPFLAGS += -I../../components/ducky/include -I../../components/ducky

BUILD_DIR := build
TARGET := $(BUILD_DIR)/test_ducky
SOURCES := \
	test_ducky.c \
	../../components/ducky/ducky.c \
	../../components/ducky/ducky_keymap.c

.PHONY: all test clean

all: $(TARGET)

$(TARGET): $(SOURCES)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SOURCES) -o $@

test: $(TARGET)
	$(TARGET)

clean:
	rm -rf $(BUILD_DIR)
