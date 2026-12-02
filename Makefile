# DOOM Eternal on Recomp-Framework (framework/, a git submodule): static recompilation of the Windows release to
# native arm64 macOS, rendering natively on Metal as RE1-Remake-Recomp does: id Tech 7's Vulkan backend is rewritten at
# its call sites (tools/patches.txt, tools/native.txt -> src/render), so no Vulkan runs at all (no loader, no driver).
#   make gen gen-dll gen-bink gen-party   translate DOOMEternalx64vk.exe, oo2core_8_win64.dll, bink2w64.dll and
#                               PartyWin.dll
#   make -j8 boot               build the runtime + native Metal renderer + translated game
#   make app                    build/DOOM Eternal.app
#   make render                 compile check of the renderer alone
#
# RENDERER=vulkan builds the reference renderer instead (build-vk/, gen-vk/): the game's own Vulkan backend unchanged,
# on the framework's loader bridge (runtime/vulkan.c) and KosmicKrisp. For comparing against the native renderer:
#   make RENDERER=vulkan gen && make RENDERER=vulkan -j8 boot && make RENDERER=vulkan kosmickrisp-stage
FW        = framework
PYTHON    = .venv/bin/python
RENDERER ?= metal
ifeq ($(RENDERER),vulkan)
BUILD     = build-vk
GEN_DIR   = gen-vk
else
BUILD     = build
endif
GAME_EXE ?= orig.exe
APP_NAME  = DOOMEternal
APP_FILE  = DOOM Eternal
APP_DISPLAY = DOOM Eternal
BUNDLE_ID = com.nightsightproductions.doom-eternal-recomp
APP_CATEGORY = public.app-category.action-games
GAME_SRC  = src/game.c src/galaxy.c

# The edition of the game: the Steam and GOG releases of DOOMEternalx64vk.exe are different builds of the same code
# (neither has SteamStub or Denuvo; .text is plain), so the native replacements, the instruction patches and the
# engine addresses the renderer names (GA() in src/render/rn.h) differ. The GOG build talks to GOG Galaxy where the
# Steam build talks to Steam (src/galaxy.c). Detected from the exe's SHA-256 (scripts/build.sh and
# setup/macos/Installer.swift check the same hashes); EDITION=steam or EDITION=gog overrides.
SHA_STEAM = 69dc13e88d1c19133ead7950dc64ebcbd4a5a3f6bd6f9c336ebffe56df6a1c11
SHA_GOG   = 998c2d64f51259a1b30cfcd1e24f8c809808b562428d25a0f03b1dd1a16ff43c
ifndef EDITION
EDITION := $(shell sha=$$(shasum -a 256 "$(GAME_EXE)" 2>/dev/null | cut -d' ' -f1); \
             if [ "$$sha" = $(SHA_STEAM) ]; then echo steam; elif [ "$$sha" = $(SHA_GOG) ]; then echo gog; else echo unknown; fi)
endif
ifeq ($(RENDERER),vulkan)
NATIVE    = tools/native_vulkan.txt
PATCHES   = tools/patches_vulkan.txt
else ifeq ($(EDITION),gog)
NATIVE    = tools/native_gog.txt
PATCHES   = tools/patches_gog.txt
else
NATIVE    = tools/native.txt
PATCHES   = tools/patches.txt
endif

# the game's DLLs that contain code, translated as modules (rules below), and the native Metal renderer
EXTRA_LIBS_FORCE = $(BUILD)/liboo2core_8_win64.a $(BUILD)/libbink2w64.a $(BUILD)/libpartywin.a
ifneq ($(RENDERER),vulkan)
EXTRA_LIBS_FORCE += $(BUILD)/librender.a
endif

# The oldest macOS the app runs on. Metal 4 (macOS 26) is used where the system has it, Metal 3 otherwise: the Metal 4
# classes are weak-linked and only touched when the device reports the Metal 4 family (rn_device.m).
MACOS_MIN = 15.0
include $(FW)/recomp.mk
# id Tech synchronizes its threads through integer flags and locks (as in DOOM 2016 and Wolfenstein II), so float
# and vector accesses don't need x86 ordering (framework README, "Memory ordering")
GEN_CFLAGS += -DRT_RELAX_FP
# (the link takes the minimum too: without it the binary asks for the build machine's own macOS)
LDFLAGS += -mmacosx-version-min=$(MACOS_MIN)

# ---- no Vulkan at all: the framework's loader bridge (runtime/vulkan.c) is left out of the link. The guest's
# vulkan-1.dll imports keep the translator's weak stubs, which log "unimplemented import": an engine call that src/render
# has not rewritten yet shows up in the log instead of reaching a driver. (recomp.mk already listed vulkan.o as a
# prerequisite of boot, so it is still compiled, but never linked.)
ifneq ($(RENDERER),vulkan)
FW_RT_C := $(filter-out vulkan.c,$(FW_RT_C))
# render-target dumps for debugging (src/render/rn_debug.m, RT_RN_DUMP_FRAME)
LDFLAGS += -framework CoreImage -framework ImageIO -framework MetalFX
# the app carries the shader library (make shaders) in Contents/Resources, and no Vulkan driver
# The shaders are one precompiled metallib when Apple's Metal compiler is installed (it comes with Xcode), else Metal
# source the app compiles itself (SHADERS=metallib|msl; scripts/build.sh runs the app once to do it).
SHADERS ?= $(shell xcrun -sdk macosx -f metal >/dev/null 2>&1 && echo metallib || echo msl)
# The app also carries the shader tools, for a shader the engine creates that the library does not have
# (src/render/rn_pipeline.m, rn_shader_late): the converter scripts and SPIRV-Cross (SPIRV_CROSS, else the Vulkan SDK's)
SHADERTOOLS_XC = $(or $(SPIRV_CROSS),$(lastword $(sort $(wildcard $(HOME)/VulkanSDK/*/macOS/bin/spirv-cross))))
$(BUILD)/shadertools: tools/shaders.py tools/rt_shaders.py tools/rt_glue.py
	rm -rf $@ && mkdir -p $@ && cp tools/shaders.py tools/rt_shaders.py tools/rt_glue.py $@/
	$(if $(SHADERTOOLS_XC),cp "$(SHADERTOOLS_XC)" $@/spirv-cross)
app: $(BUILD)/shadertools
APP_FLAGS += --resource $(BUILD)/shadertools
ifeq ($(SHADERS),metallib)
APP_FLAGS += --no-vulkan --resource $(BUILD)/shaders/doom.metallib --resource $(BUILD)/shaders/manifest.txt
else
APP_FLAGS += --no-vulkan --resource $(BUILD)/shaders/source=shaders_msl
endif
# (the framework's make_app.py writes its own minimum into Info.plist: ours, then signed again. APP_FLAGS ends the
# app rule's command line.)
APP_FLAGS += && plutil -replace LSMinimumSystemVersion -string $(MACOS_MIN) "$(BUILD)/$(APP_FILE).app/Contents/Info.plist" \
             && codesign --force --sign - "$(BUILD)/$(APP_FILE).app"
endif

# the reference renderer's driver: KosmicKrisp staged next to build-vk/boot (runtime/vulkan.c looks in <exe dir>/
# kosmickrisp). `make kosmickrisp` builds it from Mesa with the framework's patches; KK_PREBUILT copies a build.
KK_PREBUILT ?=
kosmickrisp-stage:
	@test -n "$(KK_PREBUILT)" || { echo "set KK_PREBUILT=<dir with kosmickrisp_icd.json>, or run make RENDERER=vulkan kosmickrisp" >&2; exit 1; }
	rm -rf $(BUILD)/kosmickrisp && mkdir -p $(BUILD) && cp -R "$(KK_PREBUILT)" $(BUILD)/kosmickrisp
	@cat $(BUILD)/kosmickrisp/VERSION 2>/dev/null || true
.PHONY: kosmickrisp-stage

# ---- the native Metal renderer (src/render): Objective-C and C, one static library, force-loaded so its natives
# (N_* for tools/native.txt and tools/patches.txt) are linked
RENDER_SRC = $(wildcard src/render/*.m) $(wildcard src/render/*.c)
RENDER_OBJ = $(patsubst %,$(BUILD)/render/%.o,$(notdir $(RENDER_SRC)))
RENDER_HDR = $(wildcard src/render/*.h) $(FW_HDR)
RENDER_CFLAGS = $(CFLAGS) -O2 -Isrc/render -Wall -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable \
                -Werror=implicit-function-declaration
$(BUILD)/render/%.m.o: src/render/%.m $(RENDER_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(RENDER_CFLAGS) -fobjc-arc -c $< -o $@
$(BUILD)/render/%.c.o: src/render/%.c $(RENDER_HDR)
	@mkdir -p $(dir $@)
	$(CC) $(RENDER_CFLAGS) -c $< -o $@
$(BUILD)/librender.a: $(RENDER_OBJ)
	rm -f $@; ar rcs $@ $^
render: $(BUILD)/librender.a
.PHONY: render

# Translating with another build's addresses would replace the wrong functions: refuse an unknown exe.
gen: check-exe
check-exe:
	@case "$(EDITION)" in steam|gog) echo "$(GAME_EXE): $(EDITION) release" ;; \
	  *) echo "error: $(GAME_EXE) is neither the supported Steam nor the GOG release of DOOMEternalx64vk.exe (SHA-256 $$(shasum -a 256 "$(GAME_EXE)" 2>/dev/null | cut -d' ' -f1))" >&2; exit 1 ;; esac
.PHONY: check-exe
# src/game.c and the renderer know the edition (-DDOOM_EDITION_GOG). $(BUILD)/edition holds the edition they were
# last compiled for, and is rewritten only when it changes, which rebuilds them.
ifeq ($(EDITION),gog)
CFLAGS += -DDOOM_EDITION_GOG
endif
$(BUILD)/edition: FORCE
	@mkdir -p $(BUILD); [ "$$(cat $@ 2>/dev/null)" = "$(EDITION)" ] || echo "$(EDITION)" > $@
FORCE:
$(GAME_OBJ) $(RENDER_OBJ): $(BUILD)/edition

# Both DLLs prefer 0x180000000, where arm64 macOS maps its shared cache, so they are translated rebased into the
# framework's DLL range (0x160000000-0x164000000).
# Oodle Data 2.8 (oo2core_8_win64.dll): the decompressor for the game's resource containers. It synchronizes only
# through kernel objects, so it needs no TSO ordering.
OODLE_DLL ?= orig_oodle.dll
$(eval $(call MODULE_RULES,oo2core_8_win64,$(OODLE_DLL),gen_oodle,--rebase 160000000,-DRT_TSO=0))
# RAD Bink 2 (bink2w64.dll): rebased to 0x161000000, after Oodle (0xfc000 bytes). Hand-written assembly: no ABI
# trimming.
BINK_DLL ?= orig_bink.dll
$(eval $(call MODULE_RULES,bink2w64,$(BINK_DLL),gen_bink,--rebase 161000000 --no-abi-trim,-DRT_TSO=0))

# PlayFab Party (PartyWin.dll): Battlemode's peer-to-peer networking (matches, voice), loaded with LoadLibrary when
# the game starts its multiplayer services. Rebased to 0x162000000, after Bink (0x7d000 bytes). Multithreaded C++:
# keeps TSO ordering.
PARTY_DLL ?= orig_party.dll
$(eval $(call MODULE_RULES,partywin,$(PARTY_DLL),gen_party,--rebase 162000000))

gen-dll: gen-oo2core_8_win64
gen-bink: gen-bink2w64
gen-party: gen-partywin
.PHONY: gen-dll gen-bink gen-party

# Steam Play (the Steam release only): Play on the game's own Steam entry starts the app (framework/tools/nsr.py,
# NightSight Recomp). Steam
# starts the game through idTechLauncher.exe: either exe starts the app, always on DOOMEternalx64vk.exe.
APP_PATH ?= $(CURDIR)/$(BUILD)/$(APP_FILE).app
steam-play:
	python3 $(FW)/tools/nsr.py install
	python3 $(FW)/tools/nsr.py add --appid 782330 --app "$(APP_PATH)" --pass-paths \
	    --exe 'idTechLauncher.exe|DOOMEternalx64vk.exe' --force-exe DOOMEternalx64vk.exe \
	    --name "DOOM Eternal"
.PHONY: steam-play

# ---- shaders: the game's SPIR-V (captured with RT_RN_SHADER_DUMP=1) -> MSL -> build/shaders/doom.metallib +
# manifest.txt (tools/shaders.py; SPIRV-Cross and Apple's Metal toolchain, build time only)
SPIRV_DIR ?= $(HOME)/Library/Caches/DOOMEternal-recomp/spirv
SPIRV_CROSS ?=
shaders:
	$(PYTHON) -I tools/shaders.py $(SPIRV_DIR) $(BUILD)/shaders $(if $(filter msl,$(SHADERS)),--source) $(if $(SPIRV_CROSS),--spirv-cross "$(SPIRV_CROSS)")
.PHONY: shaders
