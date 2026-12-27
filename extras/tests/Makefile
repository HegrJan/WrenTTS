# Tests that run on a PC (Linux, g++). SPDX-License-Identifier: GPL-3.0-or-later
#
#   make -C extras/tests                        build and run all
#   make -C extras/tests FILTER=pack            only tests whose name contains "pack"
#   make -C extras/tests SANITIZE=address,undefined
#   make -C extras/tests VOICES=WrenTTS.bin      also speak with the released voices

SRC := ../../src
SANITIZE ?=
comma := ,
# A sanitizer build gets its own folder, so objects built with and without it never mix
BUILD := build$(if $(SANITIZE),-$(subst $(comma),-,$(SANITIZE)))
ifneq ($(SANITIZE),)
SANFLAGS := -fsanitize=$(SANITIZE) -fno-omit-frame-pointer -fno-sanitize-recover=all
endif

CPPFLAGS := -Icommon -I$(SRC) -MMD -MP
CXXFLAGS := -std=c++20 -Wall -Wextra -Werror -O1 -g $(SANFLAGS)
CFLAGS := -std=c11 -Wall -Wextra -Wshadow -Wdouble-promotion -Wstrict-prototypes -Wmissing-prototypes -Werror -O1 -g $(SANFLAGS)
# espeak-ng is not ours: no warnings, and only the memory checks (it shifts and overflows on purpose)
ESPEAK_FLAGS := -w -O1 -g $(if $(findstring address,$(SANITIZE)),-fsanitize=address)

obj = $(patsubst $(SRC)/%,$(BUILD)/src/%.o,$(1))
ENGINE := $(call obj,$(wildcard $(SRC)/wren_*.c))
ESPEAK := $(call obj,$(wildcard $(SRC)/espeak/*.c) $(SRC)/espeak_data.c $(SRC)/espk_vfs.c)
LIBRARY := $(call obj,$(wildcard $(SRC)/*.cpp))
MAIN := $(BUILD)/common/test_main.cpp.o

.PHONY: test clean
test: $(BUILD)/engine_tests $(BUILD)/library_tests
	./$(BUILD)/engine_tests $(FILTER)
	WREN_VOICES="$(abspath $(VOICES))" ./$(BUILD)/library_tests $(FILTER)

$(BUILD)/engine_tests: $(BUILD)/engine/test_engine.cpp.o $(MAIN) $(ENGINE)
	$(CXX) $(CXXFLAGS) -o $@ $^
$(BUILD)/library_tests: $(BUILD)/library/test_library.cpp.o $(MAIN) $(ENGINE) $(LIBRARY) $(ESPEAK)
	$(CXX) $(CXXFLAGS) -o $@ $^

$(ESPEAK): $(BUILD)/src/%.c.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) -I$(SRC) -I$(SRC)/espeak -MMD -MP $(ESPEAK_FLAGS) -c -o $@ $<
$(ENGINE): $(BUILD)/src/%.c.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<
$(BUILD)/src/%.cpp.o: $(SRC)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<
$(BUILD)/%.cpp.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c -o $@ $<

clean:
	rm -rf build build-*

-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
