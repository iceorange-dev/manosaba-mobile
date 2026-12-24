# The Mac host, for development. ios/tools/gen_build.py takes the iOS app's sources, include paths and frameworks from the compile command below
# (make -n), so the app builds the same host. GAME: games/<GAME>/, whose game.json becomes gen/<GAME>/game_profile.c.
GAME ?= manosaba
GAMEDIR := ../games/$(GAME)
PROFILE := gen/$(GAME)/game_profile.c
RULES := $(wildcard $(GAMEDIR)/rules.py)
REWRITER = $(addprefix ../tools/,patch_nso.py nso.py a64.py) $(RULES)
# The product this host expects (loader.c compares): tools/patch_nso.py and the game's rules as they are now
STAMP := $(shell python3 ../tools/rewriter_stamp.py $(RULES))
MACOS_MIN = 15.0
SRC = config.c $(sort $(wildcard runtime/*.[cS] hle/*.c front/*.[cm] media/*.m cloud/*.[cm] $(GAMEDIR)/*.c)) $(PROFILE)
GFX = $(sort $(wildcard ../gfx/*.c ../gfx/nvn/*.c ../gfx/nvn/core/*.c ../gfx/nvn/metal/*.m ../gfx/tex/*.c))
HDR = $(wildcard *.h hle/*.h runtime/*.h ../gfx/nvn/*.h ../gfx/nvn/*/*.h ../gfx/nvn/*/*.inc ../gfx/tex/*.h)
FRAMEWORKS = $(addprefix -framework ,Cocoa QuartzCore Metal MetalFX AudioToolbox CoreAudio ImageIO UniformTypeIdentifiers GameController CoreHaptics Network \
	AVFoundation CoreMedia CoreVideo)
WARN = -Wall -Wextra -Wswitch-enum -Werror -Wno-unused-function -Wno-unused-parameter -Wno-missing-field-initializers
FLAGS = -O1 -g $(WARN) -DDM_REWRITER_STAMP=0x$(STAMP)ull -I. -I../gfx/nvn/include -I$(GAMEDIR) -fobjc-arc

.DEFAULT_GOAL := dmhost
.PHONY: FORCE profile print-macos-min

dmhost: $(SRC) $(GFX) $(HDR) gen/last_game $(REWRITER)
	clang $(FLAGS) -mmacosx-version-min=$(MACOS_MIN) -o $@ $(SRC) $(GFX) $(FRAMEWORKS)

$(PROFILE): $(GAMEDIR)/game.json ../tools/gen_game.py
	@mkdir -p $(@D)
	python3 ../tools/gen_game.py $< $@.tmp && mv $@.tmp $@
profile: $(PROFILE)
gen/last_game: FORCE   # rewritten when GAME changes, which relinks
	@mkdir -p gen; [ "$$(cat $@ 2>/dev/null)" = "$(GAME)" ] || echo "$(GAME)" > $@
FORCE:
print-macos-min:
	@echo $(MACOS_MIN)
