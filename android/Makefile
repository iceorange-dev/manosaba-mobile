# The Android app (NDK, arm64): the shared host sources with this directory's own, drawing on Vulkan.
#   make -C android              build/<GAME>/libdmhost.so
#   make -C android apk          build/<GAME>/<GAME>.apk: the library with the product and the shader bundle inside (android/run.sh installs it)
#   make -C android apk-data     build/<GAME>/<GAME>-data.apk: with the game's RomFS and fonts too (about 2.6 GB), for the player's own devices
#   make -C android test         the unit tests, built for the phone; run-tests runs them there
# DM_ROOT: the workspace, ../work without. PRODUCT, SHADERS: what the APK carries; PKG: its package name; RELEASE=1: not debuggable
NDK ?= /opt/homebrew/share/android-ndk
API ?= 35
CC := $(NDK)/toolchains/llvm/prebuilt/darwin-x86_64/bin/aarch64-linux-android$(API)-clang
GAME ?= manosaba
H := ../host
GAMEDIR := ../games/$(GAME)
B := build/$(GAME)
ifeq ($(wildcard $(GAMEDIR)/game.json),)
$(error no game profile $(GAMEDIR)/game.json)
endif
.DEFAULT_GOAL := lib

# host/Makefile's warnings; -Wno-format: uint64_t is unsigned long here, and the shared sources print it with %ll
WARN = -Wall -Wextra -Wswitch-enum -Werror -Wno-unused-function -Wno-unused-parameter -Wno-missing-field-initializers -Wno-format -Wno-unterminated-string-initialization
COMMON = -O1 -g $(WARN) -D_GNU_SOURCE -I$(H) -I../gfx/nvn/include -Icompat -include compat/darwin.h
STAMP := $(shell python3 ../tools/rewriter_stamp.py $(wildcard $(GAMEDIR)/rules.py) </dev/null)
CFLAGS = $(COMMON) -fPIC -fno-omit-frame-pointer -I$(GAMEDIR) -DDM_REWRITER_STAMP=0x$(STAMP)ull
SRC = $(wildcard ../host/*.c ../host/hle/*.c ../host/game/*.c ../host/diag/*.c ../host/front/*.c ../host/cloud/*.c ../host/runtime/*.S $(GAMEDIR)/*.c \
	../gfx/*.c ../gfx/nvn/*.c ../gfx/nvn/core/*.c ../gfx/nvn/vk/*.c ../gfx/tex/*.c ../android/*.c ../android/compat/*.c) \
	$(filter-out %/plat_apple.c,$(wildcard ../host/runtime/*.c))
OBJ = $(patsubst ../%,$(B)/obj/%.o,$(SRC)) $(B)/obj/game_profile.c.o

$(B)/flags.txt: FORCE   # (every object depends on the flags it was built with)
	@mkdir -p $(B); echo '$(CC) $(CFLAGS)' | cmp -s - $@ || echo '$(CC) $(CFLAGS)' > $@
$(B)/obj/%.o: ../% $(B)/flags.txt
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(if $(filter %/runtime/main.c,$<),-Dmain=dm_main) -MMD -MP -c -o $@ $<
$(B)/game_profile.c: $(GAMEDIR)/game.json ../tools/gen_game.py
	python3 ../tools/gen_game.py $< $@.tmp && mv $@.tmp $@
$(B)/obj/game_profile.c.o: $(B)/game_profile.c $(B)/flags.txt
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c -o $@ $<
-include $(OBJ:.o=.d)
# -Bsymbolic: the assembly reaches the library's own symbols without a PLT stub, which would take x16 / x17 from the thunks
$(B)/libdmhost.so: $(OBJ)
	$(CC) -shared -o $@ $^ -Wl,-soname,libdmhost.so -Wl,-Bsymbolic -Wl,--no-undefined -landroid -lnativewindow -llog -laaudio -lmediandk -lvulkan -lz -lm -ldl
lib: $(B)/libdmhost.so

# The app's Java classes: javac against the platform's android.jar, then d8
ANDROID_SDK ?= /opt/homebrew/share/android-commandlinetools
JAVA_HOME ?= /opt/homebrew/opt/openjdk@21
ANDROID_JAR ?= $(ANDROID_SDK)/platforms/android-$(API)/android.jar
D8 ?= $(ANDROID_SDK)/build-tools/35.0.1/d8
JAVA_SRC = $(wildcard java/io/github/iceorange_dev/dm/*.java)
$(B)/classes.dex: $(JAVA_SRC)
	@test -x "$(JAVA_HOME)/bin/javac" -a -f "$(ANDROID_JAR)" -a -x "$(D8)" || { echo "[red] no JDK / android.jar / d8: JAVA_HOME=$(JAVA_HOME) ANDROID_SDK=$(ANDROID_SDK)"; exit 1; }
	rm -rf $(B)/java && mkdir -p $(B)/java
	$(JAVA_HOME)/bin/javac --release 11 -Xlint:-options -classpath $(ANDROID_JAR) -d $(B)/java $(JAVA_SRC)
	JAVA_HOME=$(JAVA_HOME) $(D8) --min-api 34 --lib $(ANDROID_JAR) --output $(B) $$(find $(B)/java -name '*.class')

# The APKs, written each time: the workspace's paths may hold spaces, which make's prerequisites cannot, so they appear only quoted in the recipe
WS = $(or $(DM_ROOT),../work)
PRODUCT ?= $(WS)/build/android/$(GAME).b301
SHADERS ?= $(WS)/build/android/$(GAME).dmvk
PKG ?= io.github.iceorange_dev.$(GAME)
profile = $(shell python3 ../tools/gen_game.py $(GAMEDIR)/game.json --get $(1) </dev/null)
GAME_DATA = --data "romfs=$(WS)/$(call profile,workspace.romfs)" --data "sysfont=$(WS)/$(call profile,workspace.sysfont)"
$(B)/$(GAME).apk $(B)/$(GAME)-data.apk: $(B)/libdmhost.so $(B)/classes.dex tools/apk.py FORCE
	@test -f "$(SHADERS)" || { echo "[red] no shader bundle at $(SHADERS): DM_GAME=$(GAME) gfx/tools/dmsh_vk.py <captures> <it>"; exit 1; }
	sips -Z 432 -s format png "$(WS)/$(call profile,workspace.icon)" --out $(B)/icon.png > /dev/null
	python3 tools/apk.py --lib $(B)/libdmhost.so --dex $(B)/classes.dex --out $@ --package $(PKG) --label "$(call profile,title)" --icon $(B)/icon.png \
		--version-code $$(git rev-list --count HEAD) --version-name $$(git rev-parse --short HEAD) --product "$(PRODUCT)" --modules "$(call profile,modules)" \
		--asset "product/shaders.dmvk=$(SHADERS)" $(if $(filter 1,$(RELEASE)),--release) $(if $(filter %-data.apk,$@),$(GAME_DATA))
apk: $(B)/$(GAME).apk
apk-data: $(B)/$(GAME)-data.apk

# Unit tests: build/tests/<name> from tests/<name>.c and the sources its variable lists
T = build/tests
TESTS = $(patsubst tests/%.c,%,$(wildcard tests/t_*.c))
t_sha256 = compat/sha256.c
t_hthread = plat_linux.c
t_slots = slots.c
t_settings = settings.c
t_movie = movie_android.c
t_vk = $(wildcard ../gfx/nvn/vk/*.c) $(addprefix ../gfx/nvn/,core/exec.c core/state.c core/uniforms.c nvn_tex.c) ../gfx/tex/nvn_deswizzle.c
TEST_DATA = $(T)/movie.mp4 $(T)/movie1080.mp4 $(T)/t_vk.dmvk
test: $(addprefix $(T)/,$(TESTS)) $(TEST_DATA)
.SECONDEXPANSION:
$(addprefix $(T)/,$(TESTS)): $(T)/%: tests/%.c $$($$*) | $(T)
	$(CC) $(COMMON) -I. -o $@ $^ -landroid -lnativewindow -lmediandk -lvulkan -lz -lm
$(T):
	mkdir -p $@
# t_movie's clips: 1 s of red with a 440 Hz sine; 0.2 s of blue at 1080p
$(T)/movie.mp4: | $(T)
	ffmpeg -nostdin -loglevel error -y -f lavfi -i color=c=red:s=320x240:r=30:d=1 -f lavfi -i sine=frequency=440:sample_rate=48000:duration=1 -t 1 \
		-af volume=4 -ac 2 -c:v libx264 -pix_fmt yuv420p -g 10 -bf 0 -c:a aac -b:a 128k $@
$(T)/movie1080.mp4: | $(T)
	ffmpeg -nostdin -loglevel error -y -f lavfi -i color=c=blue:s=1920x1080:r=30:d=0.2 -c:v libx264 -pix_fmt yuv420p -bf 0 $@
$(T)/t_vk.dmvk: tests/mk_vk_bundle.py ../gfx/tools/dmsh_vk.py $(GAMEDIR)/game.json | $(T)
	python3 tests/mk_vk_bundle.py $@
SERIAL ?= $(shell adb devices </dev/null | awk 'NR > 1 && $$2 == "device" { print $$1; exit }')
run-tests: test
	sh tests/run_on_phone.sh "$(SERIAL)" "$(TEST_DATA)" $(TESTS)
.PHONY: lib apk apk-data test run-tests FORCE
