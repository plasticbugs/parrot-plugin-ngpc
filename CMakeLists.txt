# Neo Geo Pocket Color: Neo Geo Pocket Color and Neo Geo Pocket games on the ColecoVision.
#
#   cmake -B build -G Ninja -DPICO_SDK_PATH=$HOME/pico-sdk
#   ninja -C build                     -> build/NGPC.CVP
#
# and copy the .CVP into the card's /PLUGINS folder (docs/getting-started.md).
# Made by tools/new-plugin.py.
cmake_minimum_required(VERSION 3.13)
include(cmake/parrotcart.cmake)
project(neo_geo_pocket_color C CXX ASM)
parrotcart_init()

# The same source makes the same file, whenever and wherever it's built (your
# Mac today, GitHub's release build tomorrow): __DATE__ and __TIME__ come from
# SOURCE_DATE_EPOCH, fixed here (2026-11-28).
set(BUILD_EPOCH 1795824000)
set(CMAKE_C_COMPILER_LAUNCHER ${CMAKE_COMMAND} -E env SOURCE_DATE_EPOCH=${BUILD_EPOCH})
set(CMAKE_CXX_COMPILER_LAUNCHER ${CMAKE_COMMAND} -E env SOURCE_DATE_EPOCH=${BUILD_EPOCH})

# NeoPop's core (vendor/neopop, GPL-2.0-or-later) with the plugin's own Z80
# (src/ngpz80.c), the picture's encoder from the NES plugin (src/nescv.c,
# LGPL-2.1) and the plugin's own files. The emulator's files are built for
# speed (-O3 -fno-data-sections: references/porting.md, "Memory and the build").
set(NP ${CMAKE_CURRENT_LIST_DIR}/vendor/neopop)
set(NPSRC ${NP}/neopop.c ${NP}/bios.c ${NP}/biosHLE.c ${NP}/dma.c ${NP}/flash.c ${NP}/gfx.c
          ${NP}/interrupt.c ${NP}/mem.c ${NP}/rom.c ${NP}/sound.c ${NP}/Z80_interface.c
          ${NP}/TLCS-900h/TLCS900h_interpret.c ${NP}/TLCS-900h/TLCS900h_interpret_dst.c
          ${NP}/TLCS-900h/TLCS900h_interpret_reg.c ${NP}/TLCS-900h/TLCS900h_interpret_single.c
          ${NP}/TLCS-900h/TLCS900h_interpret_src.c ${NP}/TLCS-900h/TLCS900h_registers.c)
set_source_files_properties(${NPSRC} src/ngpcv.c src/nescv.c src/ngpz80.c PROPERTIES COMPILE_OPTIONS "-O3;-fno-data-sections;-w")
add_executable(neo_geo_pocket_color src/main.c src/ngpcv.c src/nescv.c src/ngpz80.c ${NPSRC})
target_include_directories(neo_geo_pocket_color PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src ${NP} ${NP}/TLCS-900h)
# NESCV_HEAL: each list sends a register and a slice of VRAM again, so a byte
# the console read wrong off the bus is gone within a second or two (nescv.h)
# NESCV_HUES: a row of three colours or more keeps its yellow, orange, green
# or purple, not the black outline next to it (nescv.c, dist_init)
target_compile_definitions(neo_geo_pocket_color PRIVATE NESCV_MEMO_BITS=12 NESCV_FAST_KEYS NESCV_HEAL NESCV_HUES)
parrotcart_frames(neo_geo_pocket_color)           # a whole picture every TV frame: the frame kernel

# The features (docs/features.md). Each one links its code, sets up the
# USB port with only what it needs, and puts its flag in the .CVP's USES:
#   PADS KEYBOARD MOUSE MIDI_IN   the USB port as a host, through a powered hub
#   MIDI_OUT                      the USB port as a MIDI device, on a computer
#   PSRAM                         the 8 MB PSRAM
#   CARD                          the card: files and saves (a plugin with
#                                 OPENS needs it to read its file)
# To add one later, add its word here and its code to src/main.c.
cvcart_features(neo_geo_pocket_color PADS PSRAM CARD)

# The plugin (docs/plugin-rules.md): the ID is yours for good; the version
# is the release's tag without its v.
cvcart_plugin(neo_geo_pocket_color ID parrotcart.ngpc NAME "Neo Geo Pocket Color" VERSION 0.1.8 BY "Parrot Cart"
              ICON src/icon.txt README README.md FILE NGPC.CVP
              HOME "/NG Pocket" OPENS .ngc .ngp FILE_ICON src/file_icon.txt)
