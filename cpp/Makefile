CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -Isrc -Ithird_party
BUILD    := build
# Write .d files so an edit to a header (for example game.h) also rebuilds
# the objects that include it. Without them an old object can meet a new
# class layout and crash.
DEPFLAGS := -MMD -MP

SDL2_CONFIG ?= sdl2-config
SDL2_CFLAGS := $(shell $(SDL2_CONFIG) --cflags 2>/dev/null)
SDL2_LIBS   := $(shell $(SDL2_CONFIG) --libs 2>/dev/null)
ifeq ($(strip $(SDL2_LIBS)),)
HAVE_SDL2 := 0
else
HAVE_SDL2 := 1
CPPFLAGS += $(SDL2_CFLAGS)
# Every program here has its own main() and calls SDL_SetMainReady() where it
# needs SDL. Without this, SDL2.h renames main to a C-linkage SDL_main on
# Windows, which does not match main() with no arguments in the SDL tests.
CPPFLAGS += -DSDL_MAIN_HANDLED
endif

# The Windows crash handler reads unwind data and symbols through DbgHelp.
# MinGW triples contain "mingw" or (LLVM MinGW) "windows".
TARGET_TRIPLE := $(shell $(CXX) -dumpmachine 2>/dev/null)
ifneq (,$(findstring mingw,$(TARGET_TRIPLE))$(findstring windows,$(TARGET_TRIPLE)))
CLIENT_LIBS += -ldbghelp
endif

LIB_SRC := src/rgss/marshal.cpp src/rgss/inflate.cpp src/asset/asset.cpp src/asset/png_write.cpp \
           src/rpg/rpg.cpp src/game/game.cpp src/game/message_text.cpp \
           src/game/translation.cpp src/platform/atomic_file.cpp src/platform/config.cpp
LIB_OBJ := $(patsubst src/%.cpp,$(BUILD)/%.o,$(LIB_SRC)) $(BUILD)/third_party/stb_vorbis.o

CLIENT_SRC := src/app/client.cpp src/app/playtest.cpp src/platform/window.cpp src/platform/input.cpp \
              src/platform/loop.cpp src/platform/paths.cpp src/platform/audio.cpp \
              src/platform/crash.cpp src/render/render.cpp
CLIENT_OBJ := $(patsubst src/%.cpp,$(BUILD)/%.o,$(CLIENT_SRC))

TOOLS := $(BUILD)/rvdata2json $(BUILD)/extract_scripts $(BUILD)/rmvx $(BUILD)/parity
SAVE_TESTS := $(BUILD)/save_tests
GAME_TESTS := $(BUILD)/game_tests
PLAYTEST_TESTS := $(BUILD)/playtest_tests
DASH_TESTS := $(BUILD)/dash_tests
INPUT_TESTS := $(BUILD)/input_tests
WINDOW_TESTS := $(BUILD)/window_tests
RENDER_TESTS := $(BUILD)/render_tests

ifeq ($(HAVE_SDL2),1)
SDL_TESTS := $(INPUT_TESTS) $(WINDOW_TESTS) $(RENDER_TESTS)
all: $(TOOLS) $(BUILD)/changed
client: $(BUILD)/changed
else
SDL_TESTS :=
all: $(TOOLS)
client:
	@echo "SDL2 not found. Install libsdl2-dev, or set SDL2_CONFIG=/path/to/sdl2-config."
	@exit 1
endif

$(BUILD)/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(DEPFLAGS) -c $< -o $@

# stb_vorbis is plain C; its warnings are not ours to fix.
$(BUILD)/third_party/stb_vorbis.o: third_party/stb_vorbis.c
	@mkdir -p $(dir $@)
	$(CC) -O2 -w -c $< -o $@

$(BUILD)/rvdata2json: $(BUILD)/tools/rvdata2json.o $(BUILD)/rgss/marshal.o
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD)/extract_scripts: $(BUILD)/tools/extract_scripts.o $(BUILD)/rgss/marshal.o $(BUILD)/rgss/inflate.o
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD)/rmvx: $(BUILD)/tools/rmvx.o $(BUILD)/tools/dump.o $(BUILD)/tools/check.o \
              $(BUILD)/tools/sweep.o $(BUILD)/tools/translation.o $(LIB_OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD)/parity: $(BUILD)/tools/parity.o $(LIB_OBJ)
	$(CXX) $(CXXFLAGS) $^ -o $@

$(BUILD)/changed: $(CLIENT_OBJ) $(LIB_OBJ)
	$(CXX) $(CXXFLAGS) $^ $(SDL2_LIBS) $(CLIENT_LIBS) -o $@

$(SAVE_TESTS): tests/save_tests.cpp $(LIB_OBJ) $(BUILD)/tools/translation.o
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LIB_OBJ) $(BUILD)/tools/translation.o -o $@

$(GAME_TESTS): tests/game_tests.cpp $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LIB_OBJ) -o $@

$(PLAYTEST_TESTS): tests/playtest_tests.cpp $(BUILD)/app/playtest.o $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/playtest_tests.cpp $(BUILD)/app/playtest.o $(LIB_OBJ) -o $@

$(DASH_TESTS): tests/dash_tests.cpp $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< $(LIB_OBJ) -o $@

$(INPUT_TESTS): tests/input_tests.cpp $(BUILD)/platform/input.o
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ $(SDL2_LIBS) -o $@

$(WINDOW_TESTS): tests/window_tests.cpp $(BUILD)/platform/window.o $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ $(SDL2_LIBS) -o $@

$(RENDER_TESTS): tests/render_tests.cpp $(BUILD)/render/render.o $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ $(SDL2_LIBS) -o $@

# The data checks need a game copy. Without one they skip instead of failing,
# so CI can build and test the port in a folder that holds no game files.
check: all
	@if [ -f "$${RMVX_GAME_DIR:-..}/System.rvdata" ]; then \
		./build/rmvx "$${RMVX_GAME_DIR:-..}" --check; \
	else \
		echo "check: skipped (no game data; set RMVX_GAME_DIR to your own copy)"; \
	fi

# Runs every event page and common event in a clean state. Needs a game copy.
sweep: all
	@if [ -f "$${RMVX_GAME_DIR:-..}/System.rvdata" ]; then \
		./build/rmvx "$${RMVX_GAME_DIR:-..}" --sweep --no-translation; \
	else \
		echo "sweep: skipped (no game data; set RMVX_GAME_DIR to your own copy)"; \
	fi

test: all $(SAVE_TESTS) $(GAME_TESTS) $(PLAYTEST_TESTS) $(DASH_TESTS) $(SDL_TESTS)
	./$(SAVE_TESTS) tests/fixture
	./$(GAME_TESTS) tests/fixture
	./$(PLAYTEST_TESTS) tests/fixture
	./$(DASH_TESTS) tests/fixture
	@if [ -n "$(SDL_TESTS)" ]; then \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./$(INPUT_TESTS) && \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./$(WINDOW_TESTS) && \
		SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./$(RENDER_TESTS); \
	fi
	./$(BUILD)/rmvx tests/fixture --sweep --no-translation > $(BUILD)/sweep.log
	cat $(BUILD)/sweep.log
	grep -q "56/56 command codes in the game executed (56 known)$$" $(BUILD)/sweep.log
	bash tests/run_tests.sh

golden: all
	bash tests/run_tests.sh --update

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/*/*.d)

.PHONY: all client clean check sweep test golden
