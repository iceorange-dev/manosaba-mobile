# The Mac host, for development. ios/tools/gen_build.py takes the iOS app's sources, include paths and frameworks from the compile command below
# (make -n), so the app builds the same host. GAME: games/<GAME>/, whose game.json becomes gen/<GAME>/game_profile.c.
GAME ?= manosaba
GAMEDIR := ../games/$(GAME)
PROFILE := gen/$(GAME)/game_profile.c
RULES := $(wildcard $(GAMEDIR)/rules.py)
# The product this host expects (loader.c compares): tools/patch_nso.py and the game's rules as they are now
STAMP := $(shell python3 ../tools/rewriter_stamp.py $(RULES))
# Metal 4 needs macOS 26; dmhost_m3 is the build without it
MACOS_MIN = 26.0
MACOS_MIN_M3 = 15.0
SRC = config.c $(sort $(wildcard runtime/*.[cS] diag/*.c game/*.c hle/*.c front/*.[cm] media/*.m cloud/*.[cm] $(GAMEDIR)/*.c)) $(PROFILE)
GFX = $(sort $(wildcard ../gfx/*.c ../gfx/nvn/*.[cmS] ../gfx/nvn/mtl/*.m ../gfx/nvn/core/*.c ../gfx/tex/*.[cm]))
HDR = $(wildcard *.h runtime/*.h ../gfx/nvn/*.h ../gfx/nvn/*/*.h ../gfx/nvn/*/*.inc ../gfx/tex/*.h)
FRAMEWORKS = $(addprefix -framework ,Cocoa QuartzCore Metal MetalFX AudioToolbox CoreAudio ImageIO UniformTypeIdentifiers GameController CoreHaptics Network \
	AVFoundation CoreMedia CoreVideo)
FLAGS = -O1 -g -Wall -Wno-unused-function -DDM_REWRITER_STAMP=0x$(STAMP)ull -I. -I../gfx/nvn/include -I$(GAMEDIR) -fobjc-arc

.DEFAULT_GOAL := dmhost
.PHONY: FORCE profile print-macos-min print-macos-min-m3

dmhost: $(SRC) $(GFX) $(HDR) gen/last_game ../tools/patch_nso.py $(RULES)
	clang $(FLAGS) -mmacosx-version-min=$(MACOS_MIN) -o $@ $(SRC) $(GFX) $(FRAMEWORKS)
dmhost_m3: $(SRC) $(GFX) $(HDR) gen/last_game ../tools/patch_nso.py $(RULES)
	clang $(FLAGS) -mmacosx-version-min=$(MACOS_MIN_M3) -DDM_NVN_M3=1 -o $@ $(SRC) $(GFX) $(FRAMEWORKS)

$(PROFILE): $(GAMEDIR)/game.json ../tools/gen_game.py
	@mkdir -p $(@D)
	python3 ../tools/gen_game.py $< $@.tmp && mv $@.tmp $@
profile: $(PROFILE)
gen/last_game: FORCE   # rewritten when GAME changes, which relinks
	@mkdir -p gen; [ "$$(cat $@ 2>/dev/null)" = "$(GAME)" ] || echo "$(GAME)" > $@
FORCE:
print-macos-min:
	@echo $(MACOS_MIN)
print-macos-min-m3:
	@echo $(MACOS_MIN_M3)
