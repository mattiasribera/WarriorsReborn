# warriors-launcher: a Dear ImGui (SDL2 + SDL_Renderer) front end that builds and runs the xbrun
# command line from profiles. 32-bit on both hosts like the runtime, so the Windows build shares
# the 32-bit SDL2.dll shipped next to TheWarriors.exe. Built with zig as in runtime/Makefile.
#
# The GUI needs the SDL2 headers and, for Windows, the import library: both come from the
# SDL2 mingw development package (make sdl2-devel fetches it into ~/.cache/launcher). On Linux
# the launcher links against the host's i386 libSDL2-2.0.so.0 (libsdl2-2.0-0:i386).
CXX = zig c++ -target x86-linux-gnu.2.34
WCXX = zig c++ -target x86-windows-gnu
WARN = -Wall -Wextra
CXXFLAGS = -std=c++17 -O1 -g $(WARN) -fno-exceptions -fno-rtti -mstackrealign
WCXXFLAGS = -std=c++17 -O1 $(WARN) -fno-exceptions -fno-rtti -mstackrealign
B = build
WB = $(B)/win

SDL2_VERSION = 2.32.10
SDL2_CACHE ?= $(HOME)/.cache/launcher
SDL2_DEVEL ?= $(SDL2_CACHE)/sdl/SDL2-$(SDL2_VERSION)/i686-w64-mingw32
SDL2_INCLUDE = $(SDL2_DEVEL)/include/SDL2
SDL2_LINUX_LIB ?= /usr/lib/i386-linux-gnu/libSDL2-2.0.so.0
SDL2_WIN_LIB = $(SDL2_DEVEL)/lib/libSDL2.dll.a

CORE_SRCS = src/profile.cpp src/autostart.cpp src/command.cpp src/xbe_check.cpp src/iso.cpp src/prepare.cpp src/platform.cpp src/png.cpp src/titleimage.cpp src/i18n.cpp src/keymap.cpp src/backup.cpp src/report.cpp src/uiscale.cpp src/uirules.cpp src/padmap.cpp src/gpu.cpp src/vram.cpp src/mods.cpp src/settings_sync.cpp src/scn.cpp src/xlev.cpp src/coney.cpp src/home_scene.cpp src/kit_layout.cpp
CORE_HDRS = src/profile.h src/autostart.h src/command.h src/xbe_check.h src/iso.h src/prepare.h src/platform.h src/png.h src/titleimage.h src/i18n.h src/i18n_strings.h src/keymap.h src/backup.h src/report.h src/uiscale.h src/uirules.h src/padmap.h src/gpu.h src/vram.h src/async.h src/mods.h src/settings_sync.h src/scn.h src/xlev.h src/coney.h src/home_scene.h src/kit_layout.h ../runtime/src/modini.h ../runtime/src/modcheck.h ../runtime/src/settings_model.h
# The runtime's mod.ini parser and mod safety checks (C), shared so both read mods the same way (src/mods.h).
CC = zig cc -target x86-linux-gnu.2.34
WCC = zig cc -target x86-windows-gnu
CFLAGS = -std=gnu99 -O1 -g $(WARN) -mstackrealign
MODINI = ../runtime/src/modini.c
MODCHECK = ../runtime/src/modcheck.c
# The runtime's mod asset engine (assets.ini, runtime/src/modassets.h): the launcher builds the
# enabled mods' assets before the game starts ("Preparing mods"). Built with the runtime's flags.
ENGINE = disc modassets modassets_build modassets_own modassets_libs pyrand texpack texpack_stb xtex meshpack
ENGINE_OBJS = $(patsubst %,$(B)/rt_%.o,$(ENGINE))
WENGINE_OBJS = $(patsubst %,$(WB)/rt_%.o,$(ENGINE))
ENGINE_CFLAGS = -std=gnu99 -O1 -g -Wall -Wextra -Wno-unused-parameter -mstackrealign
ENGINE_HDRS = $(wildcard ../runtime/src/*.h)

IMGUI = third_party/imgui
IMGUI_SRCS = $(IMGUI)/imgui.cpp $(IMGUI)/imgui_draw.cpp $(IMGUI)/imgui_tables.cpp $(IMGUI)/imgui_widgets.cpp \
             $(IMGUI)/imgui_impl_sdl2.cpp $(IMGUI)/imgui_impl_sdlrenderer2.cpp $(IMGUI)/imgui_stdlib.cpp
# The GPU tier table (data/gpu_tiers.txt, src/gpu.h), generated and embedded like the fonts.
TIERS = $(B)/gpu_tiers.cpp
GUI_SRCS = src/main.cpp src/gui.cpp src/theme.cpp src/kit.cpp
GUI_HDRS = src/gui.h src/theme.h src/kit.h
# The fonts, embedded so the launcher stays one self-contained file (third_party/inter, OFL), and
# the port's icon for the window (tools/icon/make_icon.py).
FONTS = third_party/inter/Inter-Regular.ttf third_party/inter/Inter-SemiBold.ttf
ICON = ../assets/icon/wr-tile.ico
# The WR mark of the sidebar (the bare mark, no tile).
MARK = ../assets/icon/wr-bare.ico
# The launcher's version in About and the bug report: git describe of the nearest release tag
# without its "v", or RELEASE_VERSION without a tag or outside a checkout (see runtime/Makefile).
RELEASE_VERSION = 0.2.0
VERSION := $(patsubst v%,%,$(shell git describe --tags --match 'v[0-9]*' --dirty 2>/dev/null || echo $(RELEASE_VERSION)))
GUI_FLAGS = -isystem $(IMGUI) -isystem $(SDL2_INCLUDE) -DSDL_MAIN_HANDLED -DLAUNCHER_VERSION='"$(VERSION)"'
# Vendored and unmodified: v1.91.5's imgui_widgets.cpp trips clang's -Wuninitialized-const-pointer.
IMGUI_FLAGS = $(GUI_FLAGS) -Wno-uninitialized-const-pointer

SDL2_CHECK = @test -f $(SDL2_INCLUDE)/SDL.h || { echo "SDL2 headers not found in $(SDL2_INCLUDE):" \
             "run 'make -C launcher sdl2-devel' or set SDL2_DEVEL" >&2; false; }

IMGUI_OBJS = $(patsubst $(IMGUI)/%.cpp,$(B)/imgui_%.o,$(IMGUI_SRCS))
WIMGUI_OBJS = $(patsubst $(IMGUI)/%.cpp,$(WB)/imgui_%.o,$(IMGUI_SRCS))

all: $(B)/launcher_test $(B)/renderer_warning_test $(B)/settings_test $(B)/scn_test $(B)/xlev_test $(B)/coney_test $(B)/home_scene_test $(B)/kit_layout_test $(B)/warriors-launcher

windows: $(B)/warriors-launcher.exe

# The x86_64 Linux launcher of the AppImage (tools/appimage): the same sources against
# the host's x86_64 libSDL2-2.0.so.0, so the launcher needs no 32-bit libraries (its window, the
# Vulkan GPU probe). In build/linux64/; launcher_test stays at -O0 there too.
B64 = $(B)/linux64
SDL2_LINUX64_LIB ?= /usr/lib/x86_64-linux-gnu/libSDL2-2.0.so.0
linux64:
	$(MAKE) B=$(B64) CXX='zig c++ -target x86_64-linux-gnu.2.34' CC='zig cc -target x86_64-linux-gnu.2.34' \
	    SDL2_LINUX_LIB=$(SDL2_LINUX64_LIB) $(B64)/warriors-launcher $(B64)/launcher_test

# Game-independent core test (profiles, argv builder, quoting, synthetic XBE headers, child log).
# Built at -O0: zig 0.17 at -O1 grows past 17 GB of RAM on this file and gets OOM-killed.
$(B)/launcher_test: tools/launcher_test.cpp $(CORE_SRCS) $(CORE_HDRS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) | $(B)
	$(CXX) $(CXXFLAGS) -O0 -o $@ tools/launcher_test.cpp $(CORE_SRCS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) -lc++

# Game-independent "no 3D renderer" warning test (Home warning rule and strings, bug report Renderer line).
$(B)/renderer_warning_test: tests/renderer_warning_test.cpp $(CORE_SRCS) $(CORE_HDRS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) | $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/renderer_warning_test.cpp $(CORE_SRCS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) -lc++

# Game-independent in-game settings test: the runtime's settings model
# against profile.cpp, build_argv and apply_preset.
# Pure-data readers of the Coney Island art (scn.h, xlev.h, coney.h), on synthetic inputs.
$(B)/scn_test: tests/scn_test.cpp src/scn.cpp src/scn.h | $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/scn_test.cpp src/scn.cpp -lc++

$(B)/xlev_test: tests/xlev_test.cpp src/xlev.cpp src/xlev.h $(ENGINE_OBJS) | $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/xlev_test.cpp src/xlev.cpp $(ENGINE_OBJS) -lc++

$(B)/coney_test: tests/coney_test.cpp src/coney.cpp src/coney.h src/xlev.cpp src/scn.cpp $(ENGINE_OBJS) | $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/coney_test.cpp src/coney.cpp src/xlev.cpp src/scn.cpp $(ENGINE_OBJS) -lc++

# The Home scene's pure part (home_scene.h): wheel turn, neons, cart bulbs, rasterizer, motion curves.
$(B)/home_scene_test: tests/home_scene_test.cpp $(CORE_SRCS) $(CORE_HDRS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) | $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/home_scene_test.cpp $(CORE_SRCS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) -lc++

# The component kit's pure part (kit_layout.h): option plate layout, station band capitals.
$(B)/kit_layout_test: tests/kit_layout_test.cpp src/kit_layout.cpp src/kit_layout.h | $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/kit_layout_test.cpp src/kit_layout.cpp -lc++

$(B)/settings_test: tests/settings_test.cpp $(CORE_SRCS) $(CORE_HDRS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) | $(B)
	$(CXX) $(CXXFLAGS) -o $@ tests/settings_test.cpp $(CORE_SRCS) $(TIERS) $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) -lc++

# The runtime's settings model (C), shared like modini.c (runtime/src/settings_model.h).
$(B)/settings_model.o: ../runtime/src/settings_model.c ../runtime/src/settings_model.h | $(B)
	$(CC) $(CFLAGS) -c -o $@ $<

$(WB)/settings_model.o: ../runtime/src/settings_model.c ../runtime/src/settings_model.h | $(WB)
	$(WCC) $(CFLAGS) -g0 -c -o $@ $<

$(B)/modini.o: $(MODINI) ../runtime/src/modini.h | $(B)
	$(CC) $(CFLAGS) -c -o $@ $<

$(WB)/modini.o: $(MODINI) ../runtime/src/modini.h | $(WB)
	$(WCC) $(CFLAGS) -g0 -c -o $@ $<

$(B)/rt_%.o: ../runtime/src/%.c $(ENGINE_HDRS) | $(B)
	$(CC) $(ENGINE_CFLAGS) -c -o $@ $<

$(WB)/rt_%.o: ../runtime/src/%.c $(ENGINE_HDRS) | $(WB)
	$(WCC) $(ENGINE_CFLAGS) -g0 -c -o $@ $<

$(B)/modcheck.o: $(MODCHECK) ../runtime/src/modcheck.h ../runtime/src/modini.h | $(B)
	$(CC) $(CFLAGS) -c -o $@ $<

$(WB)/modcheck.o: $(MODCHECK) ../runtime/src/modcheck.h ../runtime/src/modini.h | $(WB)
	$(WCC) $(CFLAGS) -g0 -c -o $@ $<

$(TIERS): data/gpu_tiers.txt tools/embed_files.py | $(B)
	python3 tools/embed_files.py $@ gpu_tiers_txt=data/gpu_tiers.txt

$(B)/warriors-launcher: $(GUI_SRCS) $(GUI_HDRS) $(CORE_SRCS) $(CORE_HDRS) $(TIERS) $(IMGUI_OBJS) $(B)/fonts.o $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) | $(B)
	$(CXX) $(CXXFLAGS) $(GUI_FLAGS) -o $@ $(GUI_SRCS) $(CORE_SRCS) $(TIERS) $(IMGUI_OBJS) $(B)/fonts.o $(B)/modini.o $(B)/modcheck.o $(B)/settings_model.o $(ENGINE_OBJS) $(SDL2_LINUX_LIB) -lc++ \
	    -Wl,-rpath,'$$ORIGIN'

$(B)/fonts.cpp: tools/embed_files.py $(FONTS) $(ICON) $(MARK) Makefile | $(B)
	python3 tools/embed_files.py $@ inter_regular=third_party/inter/Inter-Regular.ttf \
	    inter_semibold=third_party/inter/Inter-SemiBold.ttf icon_ico=$(ICON) mark_ico=$(MARK)

$(B)/fonts.o: $(B)/fonts.cpp
	$(CXX) $(CXXFLAGS) -g0 -c -o $@ $<

$(WB)/fonts.o: $(B)/fonts.cpp | $(WB)
	$(WCXX) $(WCXXFLAGS) -c -o $@ $<

$(B)/imgui_%.o: $(IMGUI)/%.cpp $(IMGUI)/*.h | $(B)
	$(SDL2_CHECK)
	$(CXX) $(CXXFLAGS) $(IMGUI_FLAGS) -c -o $@ $<

# GUI subsystem (no console window); --smoke still reports through its exit code.
# src/launcher.rc: the port's icon (assets/icon/wr-tile.ico).
WRC = src/launcher.rc $(ICON)
$(B)/warriors-launcher.exe: $(GUI_SRCS) $(GUI_HDRS) $(CORE_SRCS) $(CORE_HDRS) $(TIERS) $(WIMGUI_OBJS) $(WB)/fonts.o $(WB)/modini.o $(WB)/modcheck.o $(WB)/settings_model.o $(WENGINE_OBJS) $(WRC) | $(WB)
	$(WCXX) $(WCXXFLAGS) $(GUI_FLAGS) -Wl,--subsystem,windows -o $@ $(GUI_SRCS) $(CORE_SRCS) $(TIERS) $(WIMGUI_OBJS) $(WB)/fonts.o $(WB)/modini.o $(WB)/modcheck.o $(WB)/settings_model.o $(WENGINE_OBJS) src/launcher.rc \
	    $(SDL2_WIN_LIB) -lc++ -lshell32 -lole32 -luuid -luser32

$(WB)/imgui_%.o: $(IMGUI)/%.cpp $(IMGUI)/*.h | $(WB)
	$(SDL2_CHECK)
	$(WCXX) $(WCXXFLAGS) $(IMGUI_FLAGS) -c -o $@ $<

# Fetches the SDL2 mingw development package (headers, i686 import library) into the cache.
SDL2_URL = https://github.com/libsdl-org/SDL/releases/download/release-$(SDL2_VERSION)/SDL2-devel-$(SDL2_VERSION)-mingw.tar.gz
sdl2-devel:
	mkdir -p $(SDL2_CACHE)/sdl
	curl -sSLf -o $(SDL2_CACHE)/SDL2-devel-$(SDL2_VERSION)-mingw.tar.gz $(SDL2_URL)
	tar -xzf $(SDL2_CACHE)/SDL2-devel-$(SDL2_VERSION)-mingw.tar.gz -C $(SDL2_CACHE)/sdl

$(B):
	mkdir -p $(B)

$(WB):
	mkdir -p $(WB)

clean:
	rm -rf $(B)

.PHONY: all windows linux64 sdl2-devel clean
