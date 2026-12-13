# The matching build: every unit of the original link from its source under src/ (or, for the third-party libraries
# config/thirdparty.csv maps, under thirdparty/), given the original's debug info and symbols from its piece under
# orig/, linked as the original was and checked against the original's SHA-256 (orig/originals.txt). No game files
# are needed: the pieces under orig/ carry no code or data (tools/orig.py, docs/source-layout.md#the-build).
#
#   make            build build/libGTASA.so and check that it's identical to the original
#   make compile    only compile the units into build/cc (needs src/, thirdparty/ and the NDK)
#   make diff       check the compiled units' functions against the original's (needs lib/, or an identical build)
#   make fakematches  list the workarounds marked FAKEMATCH in src/
#   make report     after the check, write build/report.json for decompilati.onl (docs/progress-tracking.md), with
#                   the built library as the reference (it is the original)
#   make report-arm64  the same for arm64: build/arm64/report.json, per function build/arm64/cc against the arm64
#                   build, and the units linked from source as linked
#   make split      (re)write the pieces and stub libraries into build/split from orig/armv7
#   make clean      remove the build's objects and output (not the pieces)
#   make orig-data  maintainer, with lib/: split the original (tools/split.py) into build/orig-split/armv7 and
#                   rewrite orig/armv7 from it (tools/orig.py pack)
#
#   make ARCH=arm64           build build/arm64/libGTASA.so from the units (all from source but
#                             config/nonmatching-arm64.csv's, from their pieces) and check it against arm64's hash
#   make compile ARCH=arm64   compile the same units for arm64 into build/arm64/cc
#   make diff ARCH=arm64      their functions against the arm64 original's (docs/toolchain.md#arm64-flags)
#   make split ARCH=arm64     (re)write the arm64 pieces and stubs into build/arm64/split from orig/arm64
#   make orig-data ARCH=arm64 maintainer, with lib/: rewrite orig/arm64 from lib/arm64-v8a/libGTASA.so
#
# Run inside the devenv shell (direnv exec . make). See docs/source-layout.md.

BIN   := lib/armeabi-v7a/libGTASA.so
PY    := python -B
PROFILE ?= original
BUILD ?= $(if $(filter standalone,$(PROFILE)),build/standalone,build)
export GTASA_BUILD_PROFILE := $(PROFILE)
SPLIT := $(BUILD)/split
SPLIT_STAMP := $(SPLIT)/.stamp
OUT   := $(BUILD)/libGTASA.so

.PHONY: all compile compare diff fakematches report report-arm64 split orig-data clean FORCE
.DELETE_ON_ERROR:

ARCH ?= armv7
ifneq ($(PROFILE),original)
ifneq ($(PROFILE),standalone)
$(error PROFILE is original or standalone)
endif
ifneq ($(ARCH),arm64)
$(error PROFILE=standalone is supported only with ARCH=arm64)
endif
endif
ifeq ($(ARCH),arm64)
# the arm64 build: orig/arm64's pieces (tools/split64.py's, via tools/orig.py) and the units built from source
# (tools/configure.py --arch arm64), linked and checked like armv7's (docs/source-layout.md#the-arm64-build)
BIN64 := lib/arm64-v8a/libGTASA.so
SPLIT64 := $(BUILD)/arm64/split
SPLIT64_STAMP := $(SPLIT64)/.stamp
OUT64 := $(BUILD)/arm64/libGTASA.so
ifeq ($(PROFILE),standalone)
all: $(OUT64)
else
all: compare
endif
SOURCES := $(shell find src thirdparty -type f 2>/dev/null | sort)
$(BUILD)/arm64/.sources: FORCE
	@mkdir -p $(@D)
	@echo '$(SOURCES)' | cmp -s - $@ || echo '$(SOURCES)' > $@
$(BUILD)/arm64/units.mk: config/units-arm64.csv config/nonmatching-arm64.csv config/thirdparty.csv tools/configure.py \
		$(BUILD)/arm64/.sources
	$(PY) tools/configure.py --arch arm64 --build-root $(BUILD) config/units-arm64.csv -o $@
	@touch $@
include $(BUILD)/arm64/units.mk
-include $(ARM64_CC_OBJS:=.d)
compile: $(ARM64_CC_OBJS)
split: $(SPLIT64_STAMP)
$(SPLIT64_STAMP): $(wildcard orig/arm64/*) tools/orig.py tools/split64.py
	$(PY) tools/orig.py unpack --arch arm64 -o $(SPLIT64) $(if $(filter standalone,$(PROFILE)),--standalone)
	@touch $@
orig-data:
	$(PY) tools/split.py $(BIN64) -o $(BUILD)/orig-split/arm64
	$(PY) tools/orig.py pack --arch arm64 $(BUILD)/orig-split/arm64
$(OUT64): $(ARM64_OBJS) $(SPLIT64_STAMP)
	$(SPLIT64)/link.sh $(BUILD)/arm64/obj $@
compare: $(OUT64)
	@$(PY) tools/orig.py check --arch arm64 $(OUT64) || { if [ -f $(BIN64) ]; then \
	  $(PY) tools/split.py $(BIN64) --diff $(OUT64); echo; fi; \
	  echo "a unit linked from source doesn't match: tools/arm64link.py finds which (config/nonmatching-arm64.csv)"; \
	  exit 1; }
diff: $(BUILD)/arm64/units.mk $(ARM64_CC_OBJS)
	$(PY) tools/funcdiff.py $(BIN64) --list $(BUILD)/arm64/decompiled.txt
clean:
	rm -rf $(BUILD)/arm64/cc $(BUILD)/arm64/obj $(BUILD)/arm64/units $(BUILD)/arm64/units.mk $(BUILD)/arm64/decompiled.txt \
	  $(BUILD)/arm64/linked.txt $(BUILD)/arm64/.sources $(OUT64) $(OUT64).map
else ifneq ($(ARCH),armv7)
$(error ARCH is armv7 or arm64)
else

all: compare

# per-unit rules; regenerated when the units or the set of source files change
SOURCES := $(shell find src thirdparty -type f 2>/dev/null | sort)
$(BUILD)/.sources: FORCE
	@mkdir -p $(@D)
	@echo '$(SOURCES)' | cmp -s - $@ || echo '$(SOURCES)' > $@
$(BUILD)/units.mk: config/units.csv config/nonmatching.csv config/thirdparty.csv tools/configure.py $(BUILD)/.sources
	$(PY) tools/configure.py --build-root $(BUILD) config/units.csv -o $@
	@touch $@
include $(BUILD)/units.mk
# header dependencies, written by the compiles
-include $(CC_OBJS:=.d)

compile: $(CC_OBJS)

split: $(SPLIT_STAMP)
$(SPLIT_STAMP): $(wildcard orig/armv7/*) tools/orig.py
	$(PY) tools/orig.py unpack --arch armv7 -o $(SPLIT)
	@touch $@

# maintainer: the committed pieces and stubs again, from the original (lib/)
orig-data:
	$(PY) tools/split.py $(BIN) -o $(BUILD)/orig-split/armv7
	$(PY) tools/orig.py pack --arch armv7 $(BUILD)/orig-split/armv7

$(OUT): $(OBJS) $(SPLIT_STAMP)
	$(SPLIT)/link.sh $(BUILD)/obj $@

# the original's SHA-256 and size (orig/originals.txt); with the original in lib/, a difference is shown per section
# and per function
compare: $(OUT)
	@$(PY) tools/orig.py check --arch armv7 $(OUT) || { if [ -f $(BIN) ]; then \
	$(PY) tools/split.py $(BIN) --diff $(OUT); echo; $(PY) tools/funcdiff.py $(BIN) --list $(BUILD)/decompiled.txt; \
	  fi; exit 1; }

# progress for decompilati.onl; only meaningful once the compare passed, so it depends on it. The built library is
# then the original, so it's the reference
report: compare
	$(PY) tools/report.py $(OUT) -o $(BUILD)/report.json --summary

# arm64's progress for decompilati.onl (version arm64): each function of a unit with an arm64 object in build/arm64/cc
# counts when its bytes match the original's, and the units the arm64 build links from source count whole (and
# linked) when that build is identical. The arm64 objects first (all jobs unless make already runs in parallel); a
# unit that doesn't compile is left out of the report rather than failing it
# The reference is the arm64 build when it's identical (it is the original then), or lib/arm64-v8a's original when
# it isn't and that's there
report-arm64:
	$(MAKE) -k ARCH=arm64 compile $(if $(filter -j% --jobserver%,$(MAKEFLAGS)),,-j$(shell nproc)) || \
	  echo "report-arm64: some arm64 objects didn't compile; their functions count as unmatched" >&2
	@if $(MAKE) ARCH=arm64 compare $(if $(filter -j% --jobserver%,$(MAKEFLAGS)),,-j$(shell nproc)); then \
	  ref=$(BUILD)/arm64/libGTASA.so linked="--linked $(BUILD)/arm64/linked.txt"; \
	elif [ -f lib/arm64-v8a/libGTASA.so ]; then ref=lib/arm64-v8a/libGTASA.so linked=; \
	  echo "report-arm64: the arm64 build isn't identical; nothing counts as linked" >&2; \
	else echo "report-arm64: the arm64 build isn't identical and there's no lib/arm64-v8a to compare with" >&2; \
	  exit 1; fi; \
	$(PY) tools/report.py $$ref -o $(BUILD)/arm64/report.json --objects $(BUILD)/arm64/cc $$linked --summary

# workarounds that match but probably aren't the original's code (docs/workflow.md)
fakematches:
	@grep -rn "FAKEMATCH" src || echo "none"

# the compiled units' functions against the original's
diff: $(BUILD)/units.mk $(DECOMPILED)
	$(PY) tools/funcdiff.py $(BIN) --list $(BUILD)/decompiled.txt

clean:
	rm -rf $(BUILD)/obj $(BUILD)/cc $(BUILD)/units $(BUILD)/units.mk $(BUILD)/decompiled.txt $(BUILD)/.sources $(OUT) $(OUT).map
endif
