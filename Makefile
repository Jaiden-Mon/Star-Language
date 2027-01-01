CXX      := clang++
CXXFLAGS := -std=c++17 -Wall -Wextra -g -Isrc -MMD -MP -O3 -flto
TARGET   := vnm

# install locations (override: make install PREFIX=$HOME/.local)
PREFIX     ?= /usr/local
BINDIR     ?= $(PREFIX)/bin
LIBEXECDIR  = $(PREFIX)/libexec/vnm
DESTDIR    ?=

SRC_DIR   := src
BUILD_DIR := build
OUT_DIR   := $(BUILD_DIR)/out
PEEP      := $(OUT_DIR)/peephole

# every .vnm in src/lib/ is built into the compiler
LIB_DIR   := $(SRC_DIR)/lib
LIB_SRC   := $(wildcard $(LIB_DIR)/*.vnm)
EMBED     := $(BUILD_DIR)/embedded_libs


# the VNM program to run: make run FILE=other.vnm
FILE ?= vnm_test.vnm
NAME  = $(basename $(notdir $(FILE)))


SRCS := $(shell find $(SRC_DIR) -name '*.cpp')
OBJS := $(SRCS:$(SRC_DIR)/%.cpp=$(BUILD_DIR)/%.o) $(EMBED).o
DEPS := $(OBJS:.o=.d)


# don't echo the commands
.SILENT:
.PHONY: all run clean install uninstall


all: $(TARGET) $(PEEP)


$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $^ -o $@


# mirrors src/ layout inside build/ (build/lexer/lexer.o, etc.)
$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp
	mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@


# src/lib/*.vnm -> a C++ file with one raw string per library.
# $(LIB_DIR) is a prerequisite so that adding or removing a file regenerates it.
$(EMBED).cpp: $(LIB_SRC) $(LIB_DIR) Makefile
	mkdir -p $(dir $@)
	{ echo '#include "library/embedded.h"'; \
	  echo 'const std::vector<EmbeddedFile> embedded_libs = {'; \
	  for f in $(LIB_SRC); do \
	    printf '{"%s", R"VNM(' "$$(basename $$f)"; cat "$$f"; echo ')VNM"},'; \
	  done; \
	  echo '};'; } > $@


$(EMBED).o: $(EMBED).cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@


# the optimizer is written in VNM, so the compiler builds it
$(PEEP): peephole.vnm $(TARGET)
	mkdir -p $(dir $@)
	./$(TARGET) -o $@ peephole.vnm


run: all
	mkdir -p $(OUT_DIR)
	./$(TARGET) -O -o $(OUT_DIR)/$(NAME) $(FILE)
	./$(OUT_DIR)/$(NAME); echo "exit code: $$?"


# install the compiler as `vnm` (libraries are inside it) and its optimizer
install: all
	install -d $(DESTDIR)$(BINDIR) $(DESTDIR)$(LIBEXECDIR)
	install -m 755 $(TARGET) $(DESTDIR)$(BINDIR)/$(TARGET)
	install -m 755 $(PEEP) $(DESTDIR)$(LIBEXECDIR)/peephole
	echo "installed $(DESTDIR)$(BINDIR)/$(TARGET)"

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/$(TARGET)
	rm -rf $(DESTDIR)$(LIBEXECDIR) $(DESTDIR)$(PREFIX)/share/vnm
	echo "removed $(TARGET)"


clean:
	rm -rf $(BUILD_DIR) $(TARGET)


-include $(DEPS)


# rebuild objects when a header they include changes
-include $(DEPS)
-include $(shell find build -name '*.d' 2>/dev/null)