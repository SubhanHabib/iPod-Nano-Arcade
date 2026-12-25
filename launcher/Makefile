# Arcade's home-screen launcher: shows Arcade's black start style, then boots its own kernel
# (/Apps/Data/$(ARCADE_DATA)/kernel.bin) with its front end (/Apps/Data/$(ARCADE_DATA)/game.bin).
#   stable: make                                                   (Arcade, Apps/Data/Arcade)
#   beta:   make BUILD=build-beta ARCADE_DATA=ArcadeBeta ARCADE_NAME="Arcade Beta"
ARCADE_DATA  ?= Arcade
ARCADE_NAME  ?= Arcade
APP_NAME     := nanoosarcade
SRCS         := boot.c saves.c
GL_SURFACE   := 1
EXTRA_CFLAGS += -mno-unaligned-access -DGAME_PATH='"/Apps/Data/$(ARCADE_DATA)/game.bin"'
EXTRA_CFLAGS += -DKERNEL_PATH='"/Apps/Data/$(ARCADE_DATA)/kernel.bin"' -DCONSOLE_NAME='"$(ARCADE_NAME)"'
EXTRA_CFLAGS += -DSETTINGS_PATH='"/Apps/Data/$(ARCADE_DATA)/settings.bin"'
EXTRA_CFLAGS += -DLS_BG=0x0b0b0du -DLS_TEXT=0xffffffu -DLS_DIM=0x8e8e93u -DLS_TRACK=0x353537u -DLS_FILL=0xffffffu -DARCADE_SPLASH
include $(NANOAPPS_DIR)/sdk/hb_app.mk
