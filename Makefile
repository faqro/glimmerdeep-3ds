#---------------------------------------------------------------------------------
.SUFFIXES:
#---------------------------------------------------------------------------------

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

#---------------------------------------------------------------------------------
# TARGET is the name of the output
# BUILD is the directory where object files & intermediate files will be placed
# SOURCES is a list of directories containing source code
# INCLUDES is a list of directories containing header files
# GRAPHICS is a list of directories containing .png/.grit pairs, converted with grit into linked-in data
# ROMFS is the directory packed into the 3dsx (sound effects and music)
#---------------------------------------------------------------------------------
TARGET		:=	glimmerdeep
BUILD		:=	build
SOURCES		:=	source source/core source/data source/game source/gfx source/net source/scenes
INCLUDES	:=	source
GRAPHICS	:=	gfx
ROMFS		:=	romfs

APP_TITLE		:=	Glimmerdeep
APP_DESCRIPTION	:=	16-bit Action Roguelike
APP_AUTHOR		:=	Faraaz Jan
ICON			:=	icon.png

# The pre-built multiplayer library must be downloaded once before the game: powershell -File tools/fetch_wiistero.ps1
ifeq ($(filter clean,$(MAKECMDGOALS)),)
ifeq ($(wildcard $(TOPDIR)/netlib/wiistero.mk),)
$(error netlib/wiistero.mk not found: download the pre-built Wiistero first with `powershell -File tools/fetch_wiistero.ps1` or `bash tools/fetch_wiistero.sh` (see README.md))
endif
endif

#---------------------------------------------------------------------------------
# options for code generation
#---------------------------------------------------------------------------------
ARCH	:=	-march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

CFLAGS	:=	-g -Wall -Wextra -Wno-unused-parameter -O2 -mword-relocations \
			-ffunction-sections \
			$(ARCH)

CFLAGS	+=	$(INCLUDE) -D__3DS__

CXXFLAGS	:= $(CFLAGS) -fno-rtti -fno-exceptions -std=gnu++20

ASFLAGS	:=	-g $(ARCH)
LDFLAGS	=	-specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map) \
		$(WIISTERO_LDFLAGS)

# Wiistero (Trystero wire protocol) and its dependencies: the pre-built 3ds-armv6k pack from faqro/wiistero-homebrew, unpacked into netlib/
# (include/, lib/) by tools/fetch_wiistero.ps1. netlib/wiistero.mk comes with the pack and holds the link order (WIISTERO_LIBS) and the
# --wrap options (WIISTERO_LDFLAGS: POSIX shims for libjuice / usrsctp, bigger thread stacks).
include $(TOPDIR)/netlib/wiistero.mk
LIBS	:= $(WIISTERO_LIBS) -lcitro2d -lcitro3d -lctru -lm

#---------------------------------------------------------------------------------
# list of directories containing libraries, this must be the top level containing
# include and lib
#---------------------------------------------------------------------------------
LIBDIRS	:= $(PORTLIBS) $(CTRULIB) $(CURDIR)/netlib

#---------------------------------------------------------------------------------
# no real need to edit anything past this point unless you need to add additional
# rules for different file extensions
#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT	:=	$(CURDIR)/$(TARGET)
export TOPDIR	:=	$(CURDIR)

export VPATH	:=	$(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
			$(foreach dir,$(GRAPHICS),$(CURDIR)/$(dir))

export DEPSDIR	:=	$(CURDIR)/$(BUILD)

CFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES	:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES		:=	$(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))
GRITFILES	:=	$(foreach dir,$(GRAPHICS),$(notdir $(wildcard $(dir)/*.png)))

export LD	:=	$(CXX)

export OFILES_SOURCES 	:=	$(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES_GRIT		:=	$(GRITFILES:.png=.o)
export OFILES := $(OFILES_GRIT) $(OFILES_SOURCES)

# grit emits <name>.h next to <name>.s; every source may include them
export HFILES	:=	$(GRITFILES:.png=.h)

export INCLUDE	:=	$(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
			$(foreach dir,$(LIBDIRS),-I$(dir)/include) \
			-I$(CURDIR)/$(BUILD)

export LIBPATHS	:=	$(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export _3DSXDEPS	:=	$(OUTPUT).smdh

ifneq ($(wildcard $(CURDIR)/$(ICON)),)
	export APP_ICON := $(TOPDIR)/$(ICON)
endif

export _3DSXFLAGS += --smdh=$(CURDIR)/$(TARGET).smdh --romfs=$(CURDIR)/$(ROMFS)

.PHONY: all clean

#---------------------------------------------------------------------------------
all: $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

$(BUILD):
	@mkdir -p $@

#---------------------------------------------------------------------------------
clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).3dsx $(OUTPUT).smdh $(TARGET).elf

#---------------------------------------------------------------------------------
else

#---------------------------------------------------------------------------------
# main targets
#---------------------------------------------------------------------------------
$(OUTPUT).3dsx	:	$(OUTPUT).elf $(_3DSXDEPS)

$(OFILES_SOURCES) : $(HFILES)

$(OUTPUT).elf	:	$(OFILES)

#---------------------------------------------------------------------------------
# sprite atlases, font and splash: png + grit options -> .s/.h (tiles, map and palette)
#---------------------------------------------------------------------------------
.PRECIOUS	:	%.s %.h
%.s %.h	:	%.png %.grit
	@echo $(notdir $<)
	@grit $< -ff $(word 2,$^) -o $*

-include $(DEPSDIR)/*.d

#---------------------------------------------------------------------------------------
endif
#---------------------------------------------------------------------------------------
