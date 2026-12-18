# TDL2048+ makefile

# C++ compiler options
# Use the C++20 draft spelling for compatibility with GCC 9.
STD ?= c++2a
OLEVEL ?= 3
ARCH ?= tune=native
INSTS ?= abm bmi bmi2 avx avx2
FLAGS ?= -Wall -fmessage-length=0
SOURCE ?= 2048.cpp
OUTPUT ?= $(basename $(word 1, $(SOURCE)))
SOLVER_OUTPUT ?= solver/solver2048
SOLVER_TEST_OUTPUT ?= solver/solver_tests
PROOF_CHECKER_OUTPUT ?= solver/proof_checker
RZ_VIEWER_EXPORT_OUTPUT ?= solver/rz_viewer_export
TREE_VIEWER_INDEX_OUTPUT ?= solver/tree_viewer_index
TREE_VIEWER_STD ?= c++2a
BUILD_SETTINGS ?= bin/.build-settings.json
# Shared implementations; the command-line entry points stay separate.
GAME_SOURCES := solver/game_api.cpp 2048.cpp
SOLVER_CORE_SOURCES := solver/config.cpp solver/rzone.cpp solver/rzone_ntuple.cpp solver/rz_file.cpp \
 solver/search.cpp solver/compact_trace.cpp solver/sgf.cpp solver/tt_file.cpp \
 solver/proof_sequence.cpp solver/proof_checker.cpp solver/rz_proof_file.cpp \
 solver/pcn.cpp proof_cost/inference.cpp $(GAME_SOURCES)
SOLVER_SOURCES := solver/main.cpp $(SOLVER_CORE_SOURCES)
SOLVER_TEST_SOURCES := solver/tests.cpp solver/pcn_tests.cpp $(SOLVER_CORE_SOURCES)
PROOF_CHECKER_SOURCES := solver/proof_checker_main.cpp solver/proof_checker.cpp \
 solver/proof_sequence.cpp solver/rz_proof_file.cpp $(GAME_SOURCES)
RZ_VIEWER_EXPORT_SOURCES := solver/rz_viewer_export.cpp solver/proof_sequence.cpp \
 solver/rz_proof_file.cpp $(GAME_SOURCES)
TREE_VIEWER_INDEX_SOURCES := solver/tree_viewer_index.cpp $(GAME_SOURCES)
PROJECT_HEADERS := 2048_api.h board.h $(wildcard moporgic/*.h solver/*.h proof_cost/*.h)
# other make options
TARGET ?= default
SCRIPT ?= make-profile.sh
PGO_ALPHA ?= 0 fixed
PGO_OPTI ?= 1x10000
PGO_EVAL ?= 1x10000
PGO_FLAGS ?= -s
# default command settings
MAKE ?= make
CXX ?= g++
RM ?= rm -f
OBJDUMP ?= objdump -S
PYTHON ?= python3
MAKEFLAGS += --no-print-directory

# fine-tune for specific architectures
CXXVER := $(shell $(CXX) -dumpversion)
MACROS := $(shell echo | $(CXX) -x c++ -march=native -dM -E -)
ifneq ($(filter WIN32 WIN64 WINNT, $(MACROS)),)
	override OUTPUT := $(OUTPUT)$(if $(filter %.EXE %.exe, $(OUTPUT)),,.exe)
	override SUFFIX := $(suffix $(OUTPUT))
endif
ifneq ($(findstring $(or $(BMI2), BMI2), $(MACROS)), BMI2)
	INSTS := $(filter-out abm bmi bmi2, popcnt $(INSTS) no-bmi2)
endif
ifneq ($(findstring $(or $(AVX2), AVX2), $(MACROS)), AVX2)
	INSTS := $(filter-out avx avx2, $(INSTS) no-avx2)
endif
ifneq ($(findstring x86_64, $(MACROS)), x86_64)
    INSTS :=
    FLAGS := -Wall -Wno-psabi -fmessage-length=0
endif

# commit id for building
COMMIT_ID ?= $(shell git log -n1 --format=%h 2>/dev/null)$(if \
	$(shell git status -uno 2>&1 | grep -i changes)$(filter-out 2048.cpp, $(SOURCE)),+x)
ifneq ($(if $(filter -DCOMMIT_ID=%, $(FLAGS)),, $(COMMIT_ID)),)
	FLAGS += -DCOMMIT_ID=$(COMMIT_ID)
endif

# Quote output paths in recipes and escape spaces only in Make target names.
empty :=
space := $(empty) $(empty)
make_path = $(subst $(space),\$(space),$(1))
PROJECT_CXXFLAGS = $(addprefix -m, $(ARCH) $(INSTS)) -pthread $(FLAGS)
PROJECT_CPPFLAGS = -DMOPORGIC_NO_MAIN -Wno-unused-parameter -Wno-deprecated-copy -I.

define build_program
	mkdir -p "$$(dirname -- "$@")"
	$(CXX) -std=$(1) $(2) $(PROJECT_CXXFLAGS) $(PROJECT_CPPFLAGS) -o "$@" $(3)
endef

define run_program
	$(PYTHON) -c 'import pathlib, subprocess, sys; subprocess.run([str(pathlib.Path(sys.argv[1]).resolve())], check=True)' "$(1)"
endef

default: # build with default
	mkdir -p "$$(dirname -- "$(OUTPUT)")"
	$(CXX) -std=$(STD) -O$(OLEVEL) $(PROJECT_CXXFLAGS) -o "$(OUTPUT)" $(SOURCE)

solver: $(call make_path,$(SOLVER_OUTPUT))
$(call make_path,$(SOLVER_OUTPUT)): $(SOLVER_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O$(OLEVEL),$(SOLVER_SOURCES))

solver-test: $(call make_path,$(SOLVER_TEST_OUTPUT))
	$(call run_program,$(SOLVER_TEST_OUTPUT))
$(call make_path,$(SOLVER_TEST_OUTPUT)): $(SOLVER_TEST_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2,$(SOLVER_TEST_SOURCES))

# Standalone cache races (no DFS workers). Override FLAGS to instrument with TSan.
CONCURRENCY_TEST_OUTPUT ?= bin/solver_concurrency_tests
CONCURRENCY_SOURCES := solver/concurrency_tests.cpp solver/rzone.cpp solver/rzone_ntuple.cpp solver/rz_file.cpp $(GAME_SOURCES)
.PHONY: solver-concurrency-test
solver-concurrency-test: $(call make_path,$(CONCURRENCY_TEST_OUTPUT))
	$(call run_program,$(CONCURRENCY_TEST_OUTPUT))
$(call make_path,$(CONCURRENCY_TEST_OUTPUT)): $(CONCURRENCY_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2,$(CONCURRENCY_SOURCES))

CONCURRENCY_BENCH_OUTPUT ?= bin/solver_concurrency_bench
CONCURRENCY_BENCH_SOURCES := solver/concurrency_bench.cpp solver/rzone.cpp solver/rzone_ntuple.cpp solver/rz_file.cpp $(GAME_SOURCES)
.PHONY: solver-concurrency-bench
solver-concurrency-bench: $(call make_path,$(CONCURRENCY_BENCH_OUTPUT))
$(call make_path,$(CONCURRENCY_BENCH_OUTPUT)): $(CONCURRENCY_BENCH_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O$(OLEVEL),$(CONCURRENCY_BENCH_SOURCES))

proof-checker: $(call make_path,$(PROOF_CHECKER_OUTPUT))
$(call make_path,$(PROOF_CHECKER_OUTPUT)): $(PROOF_CHECKER_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O$(OLEVEL),$(PROOF_CHECKER_SOURCES))

rz-viewer-export: $(call make_path,$(RZ_VIEWER_EXPORT_OUTPUT))
$(call make_path,$(RZ_VIEWER_EXPORT_OUTPUT)): $(RZ_VIEWER_EXPORT_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O$(OLEVEL),$(RZ_VIEWER_EXPORT_SOURCES))

tree-viewer-index: $(call make_path,$(TREE_VIEWER_INDEX_OUTPUT))
$(call make_path,$(TREE_VIEWER_INDEX_OUTPUT)): $(TREE_VIEWER_INDEX_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(TREE_VIEWER_STD),-O$(OLEVEL),$(TREE_VIEWER_INDEX_SOURCES))

static: # build with static executable
	@+$(MAKE) default ARCH="tune=generic" FLAGS="$(FLAGS) -static"

native: # build with native architecture
	@+$(MAKE) default ARCH="arch=native"

profile: # build with profiling by using a custom script
	@+$(MAKE) -B $(TARGET) FLAGS="$(FLAGS)$(if $(filter -fprofile-update=%, $(FLAGS)),, -fprofile-update=single) -fprofile-generate"
	$(eval GCDA ?= $(if $(filter 1, $(shell expr $(CXXVER) \>= 11)), $(if $(filter $(basename $(SOURCE))$(SUFFIX), $(notdir $(OUTPUT))), \
						$(dir $(OUTPUT)), $(OUTPUT:%$(SUFFIX)=%)-))$(basename $(SOURCE)).gcda)
	$(if $(wildcard $(GCDA)), @$(RM) $(GCDA))
	@sed "s|"\$$"(OUTPUT)|$(dir $(OUTPUT))$(notdir $(OUTPUT))|g" $(SCRIPT) | BASH_XTRACEFD=1 bash -x \
		| xargs -d\\n -n1 echo \> | $(if $(findstring s, $(filter-out -%, $(MAKEFLAGS))), grep -v "^> + ", sed "s|^> + ||g")
	@+$(MAKE) -B $(TARGET) FLAGS="$(filter-out -fprofile-update=%, $(FLAGS)) -fprofile-use"

4x6patt 5x6patt 6x6patt 7x6patt 8x6patt: # build with profiling by using predefined settings
	$(if $(wildcard $@.w),, [ -e $@.w.xz ] || curl -OJRf moporgic.info/2048/model/$@.w.xz && xz -vd $@.w.xz)
	@echo \$$"(OUTPUT) -n $@ -i $@.w -a $(PGO_ALPHA) -t $(PGO_OPTI) -e $(PGO_EVAL) -% none $(PGO_FLAGS)" > $(SCRIPT)
	@+$(MAKE) profile FLAGS="$(FLAGS) -fprofile-update=single"

dump: # build and dump the disassembly
	@+$(MAKE) $(word 1, $(TARGET)) TARGET="$(word 2, $(TARGET) default)" FLAGS="$(FLAGS) -g"
	$(OBJDUMP) $(OUTPUT) > $(OUTPUT:%$(SUFFIX)=%).dump

clean: # cleanup
	$(eval FILES ?= $(shell file -0 $(wildcard $(OUTPUT:%$(SUFFIX)=%)* .) | grep -Ea ": +(ELF|PE32|GCC gcda)" | cut -d '' -f1))
	$(if $(FILES), $(RM) $(FILES))

# Standalone PCN training and tests; no dependency on local experiment archives.
PCN_OUTPUT ?= bin/pcn-train
PCN8_OUTPUT ?= bin/pcn-train8x6
PCN_TEST_OUTPUT ?= bin/pcn_training_tests
PCN8_TEST_OUTPUT ?= bin/pcn_training_tests8x6
PCN_NETWORK_TEST_OUTPUT ?= bin/pcn_network_tests
PCN8_NETWORK_TEST_OUTPUT ?= bin/pcn_network_tests8x6
PCN_LOG_TEST_OUTPUT ?= bin/pcn_log_update_tests
PCN8_LOG_TEST_OUTPUT ?= bin/pcn_log_update_tests8x6
PCN_GAME_TEST_OUTPUT ?= bin/pcn_game_tests
# Integration tests require explicit external Q-model paths; never download them.
PCN_Q_MODEL ?=
PCN8_Q_MODEL ?=
PCN_COMMON_SOURCES := proof_cost/training.cpp proof_cost/training_io.cpp 2048.cpp
PCN_SOURCES := tools/pcn_train.cpp $(PCN_COMMON_SOURCES)
PCN_TEST_SOURCES := proof_cost/tests/training_test.cpp $(PCN_COMMON_SOURCES)

pcn-train: $(call make_path,$(PCN_OUTPUT))
$(call make_path,$(PCN_OUTPUT)): $(PCN_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O$(OLEVEL),$(PCN_SOURCES))

pcn-train8x6: $(call make_path,$(PCN8_OUTPUT))
$(call make_path,$(PCN8_OUTPUT)): $(PCN_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O$(OLEVEL) -DPROOF_COST_8X6,$(PCN_SOURCES))

pcn-training-test: $(call make_path,$(PCN_TEST_OUTPUT))
	$(call run_program,$(PCN_TEST_OUTPUT))
$(call make_path,$(PCN_TEST_OUTPUT)): $(PCN_TEST_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2,$(PCN_TEST_SOURCES))

pcn-training-test8x6: $(call make_path,$(PCN8_TEST_OUTPUT))
	$(call run_program,$(PCN8_TEST_OUTPUT))
$(call make_path,$(PCN8_TEST_OUTPUT)): $(PCN_TEST_SOURCES) $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2 -DPROOF_COST_8X6,$(PCN_TEST_SOURCES))

$(call make_path,$(PCN_NETWORK_TEST_OUTPUT)): proof_cost/tests/network_test.cpp $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2,proof_cost/tests/network_test.cpp)
$(call make_path,$(PCN8_NETWORK_TEST_OUTPUT)): proof_cost/tests/network_test.cpp $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2 -DPROOF_COST_8X6,proof_cost/tests/network_test.cpp)
$(call make_path,$(PCN_LOG_TEST_OUTPUT)): proof_cost/tests/log_delta_update_test.cpp $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2,proof_cost/tests/log_delta_update_test.cpp)
$(call make_path,$(PCN8_LOG_TEST_OUTPUT)): proof_cost/tests/log_delta_update_test.cpp $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2 -DPROOF_COST_8X6,proof_cost/tests/log_delta_update_test.cpp)
$(call make_path,$(PCN_GAME_TEST_OUTPUT)): proof_cost/tests/play_td_test.cpp 2048.cpp $(PROJECT_HEADERS) makefile $(call make_path,$(BUILD_SETTINGS))
	$(call build_program,$(STD),-O2,proof_cost/tests/play_td_test.cpp 2048.cpp)

pcn-core-test: $(call make_path,$(PCN_NETWORK_TEST_OUTPUT)) $(call make_path,$(PCN_LOG_TEST_OUTPUT)) $(call make_path,$(PCN_GAME_TEST_OUTPUT))
	$(PYTHON) proof_cost/tests/run_core_tests.py --network "$(PCN_NETWORK_TEST_OUTPUT)" --log-update "$(PCN_LOG_TEST_OUTPUT)" --physics "$(PCN_GAME_TEST_OUTPUT)"
pcn-core-test8x6: $(call make_path,$(PCN8_NETWORK_TEST_OUTPUT)) $(call make_path,$(PCN8_LOG_TEST_OUTPUT)) $(call make_path,$(PCN_GAME_TEST_OUTPUT))
	$(PYTHON) proof_cost/tests/run_core_tests.py --network "$(PCN8_NETWORK_TEST_OUTPUT)" --log-update "$(PCN8_LOG_TEST_OUTPUT)" --physics "$(PCN_GAME_TEST_OUTPUT)"

# Core/training tests need no pretrained Q models.
pcn-test: pcn-core-test pcn-core-test8x6 pcn-training-test pcn-training-test8x6

check-pcn-q-model:
	@test -n "$(PCN_Q_MODEL)" && test -f "$(PCN_Q_MODEL)" || { echo 'Set PCN_Q_MODEL to an existing 4x6 Q-model file.' >&2; exit 1; }
check-pcn8-q-model:
	@test -n "$(PCN8_Q_MODEL)" && test -f "$(PCN8_Q_MODEL)" || { echo 'Set PCN8_Q_MODEL to an existing 8x6 Q-model file.' >&2; exit 1; }

pcn-cli-test: check-pcn-q-model pcn-train
	$(PYTHON) proof_cost/tests/test_training_cli.py --binary "$(PCN_OUTPUT)" --q-model "$(PCN_Q_MODEL)"
pcn-cli-test8x6: check-pcn8-q-model pcn-train8x6
	$(PYTHON) proof_cost/tests/test_training_cli.py --binary "$(PCN8_OUTPUT)" --q-model "$(PCN8_Q_MODEL)"
solver-pcn-test: check-pcn-q-model solver
	$(PYTHON) solver/test_pcn_cli.py --solver "$(SOLVER_OUTPUT)" --base-model "$(PCN_Q_MODEL)"
pcn-integration-test: pcn-cli-test pcn-cli-test8x6 solver-pcn-test

# Only named binary outputs are unlinked, sequentially; never recurse through data.
solver-clean:
	$(PYTHON) tools/clean_build.py -- "$(SOLVER_OUTPUT)" "$(SOLVER_TEST_OUTPUT)" "$(PROOF_CHECKER_OUTPUT)" "$(RZ_VIEWER_EXPORT_OUTPUT)" "$(TREE_VIEWER_INDEX_OUTPUT)"
pcn-clean:
	$(PYTHON) tools/clean_build.py -- "$(PCN_OUTPUT)" "$(PCN8_OUTPUT)" "$(PCN_TEST_OUTPUT)" "$(PCN8_TEST_OUTPUT)" "$(PCN_NETWORK_TEST_OUTPUT)" "$(PCN8_NETWORK_TEST_OUTPUT)" "$(PCN_LOG_TEST_OUTPUT)" "$(PCN8_LOG_TEST_OUTPUT)" "$(PCN_GAME_TEST_OUTPUT)"

.PHONY: solver solver-test proof-checker rz-viewer-export tree-viewer-index solver-clean \
 pcn-train pcn-train8x6 pcn-training-test pcn-training-test8x6 \
 pcn-core-test pcn-core-test8x6 pcn-test check-pcn-q-model check-pcn8-q-model \
 pcn-cli-test pcn-cli-test8x6 solver-pcn-test pcn-integration-test pcn-clean

# Restat this dependency: unchanged settings keep their original timestamp.
$(call make_path,$(BUILD_SETTINGS)): FORCE_BUILD_SETTINGS
	$(PYTHON) tools/update_build_settings.py --output "$@" --compiler="$(CXX)" --compiler-version="$(CXXVER)" --std="$(STD)" --tree-std="$(TREE_VIEWER_STD)" --optimization="$(OLEVEL)" --flags="$(FLAGS)" --architecture="$(ARCH)" --instructions="$(INSTS)"

.PHONY: FORCE_BUILD_SETTINGS
