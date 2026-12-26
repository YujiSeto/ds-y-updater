# SPDX-License-Identifier: MIT
# DS Y Updater — OTA GitHub Updater & Browser Wi-Fi Drop for DSpico / Nintendo DS(i)

export BLOCKSDS    ?= /opt/wonderful/thirdparty/blocksds/core
export BLOCKSDSEXT ?= /opt/wonderful/thirdparty/blocksds/external

NAME          := DSYUpdater
GAME_TITLE    := DS Y Updater
GAME_SUBTITLE := OTA Updates & Wi-Fi Drop
GAME_AUTHOR   := YujiSeto
GAME_ICON     := icon.bmp

SOURCEDIRS    := source
INCLUDEDIRS   := source

ARM7ELF       := $(BLOCKSDS)/sys/arm7/main_core/arm7_dswifi.elf
LIBDIRS       += $(BLOCKSDS)/libs/dswifi $(BLOCKSDSEXT)/mbedtls $(BLOCKSDSEXT)/libcurl
LIBS          := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -ldswifi9 -lnds9

CXXFLAGS      += -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter

include $(BLOCKSDS)/sys/default_makefiles/rom_arm9/Makefile
