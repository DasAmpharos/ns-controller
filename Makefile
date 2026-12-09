# ns-controller: Pico firmware + nsctl. `make` lists the targets.
#
# Firmware builds use the Pico SDK where firmware/CMakeLists.txt looks for it (~/.pico-sdk/sdk/<version>) and the
# Arm toolchain under ~/.pico-sdk/toolchain (the VS Code Pico extension's layout); ~/.pico-sdk/bin (host cc/c++ for
# the SDK's picotool and pioasm builds) goes first on PATH when it exists. Override BOARD, HOST, PICO_TOOLCHAIN_PATH.

BOARD ?= pico2_w
HOST ?= homelab.lan
BUILD ?= firmware/build-$(subst _,,$(BOARD))
TEST_BUILD := firmware/build-test
UF2 = $(BUILD)/ns_controller_fw.uf2

PICO_HOME ?= $(HOME)/.pico-sdk
PICO_TOOLCHAIN_PATH ?= $(patsubst %/,%,$(firstword $(wildcard $(PICO_HOME)/toolchain/*/)))
ifneq ($(wildcard $(PICO_HOME)/bin),)
export PATH := $(PICO_HOME)/bin:$(PATH)
endif

.DEFAULT_GOAL := help
.PHONY: help build build-all test lint fmt check update flash status monitor clean proto

help: ## List the targets
	@awk 'BEGIN {FS = ":.*## "} /^[a-z-]+:.*## / {printf "  \033[36m%-10s\033[0m %s\n", $$1, $$2}' $(MAKEFILE_LIST)
	@echo
	@echo "  BOARD=$(BOARD) (pico_w, pico, pico2), HOST=$(HOST)"

# --- Firmware ---------------------------------------------------------------------------------------------------

build: ## Build the firmware for BOARD (default pico2_w) into firmware/build-<board>/
	@test -f $(BUILD)/CMakeCache.txt || cmake -S firmware -B $(BUILD) -DPICO_BOARD=$(BOARD) \
		$(if $(PICO_TOOLCHAIN_PATH),-DPICO_TOOLCHAIN_PATH=$(PICO_TOOLCHAIN_PATH))
	cmake --build $(BUILD) -j
	@ls -l $(UF2)

build-all: ## Build the firmware for all four boards
	@for b in pico2_w pico_w pico2 pico; do $(MAKE) --no-print-directory build BOARD=$$b || exit 1; done

test: ## Firmware host unit tests (ctest)
	@test -f $(TEST_BUILD)/CMakeCache.txt || cmake -S firmware/test -B $(TEST_BUILD)
	cmake --build $(TEST_BUILD) -j
	ctest --test-dir $(TEST_BUILD) --output-on-failure

flash: build ## Flash over USB: hold BOOTSEL while plugging the Pico into this machine; copies the .uf2 onto it
	@dev=$$(ls /dev/disk/by-label/RP2350 /dev/disk/by-label/RPI-RP2 2>/dev/null | head -n 1); \
	if [ -z "$$dev" ]; then echo "no Pico in BOOTSEL mode (drive RP2350 or RPI-RP2) on this machine" >&2; exit 1; fi; \
	mnt=$$(findmnt -rno TARGET -S "$$dev" | head -n 1); \
	if [ -z "$$mnt" ]; then udisksctl mount -b "$$dev" >/dev/null && mnt=$$(findmnt -rno TARGET -S "$$dev" | head -n 1); fi; \
	test -n "$$mnt" || { echo "couldn't mount $$dev" >&2; exit 1; }; \
	echo "cp $(UF2) $$mnt/" && cp $(UF2) "$$mnt/" && sync && echo "flashed; the Pico reboots into the firmware"

# --- nsctl ------------------------------------------------------------------------------------------------------

lint: ## ruff check + format check (nsctl)
	cd nsctl && uv run --locked ruff check && uv run --locked ruff format --check

fmt: ## Format and autofix (nsctl)
	cd nsctl && uv run ruff format && uv run ruff check --fix

update: ## Upgrade nsctl's locked dependencies (then push, and `make update-nsctl` in ns-shiny-hunter)
	cd nsctl && uv lock --upgrade && uv sync

status: ## nsctl status on HOST (refuses during a hunt)
	ssh -t $(HOST) nsctl status

monitor: ## nsctl monitor on HOST: the Pico's log lines (refuses during a hunt)
	ssh -t $(HOST) nsctl monitor

# --- Everything -------------------------------------------------------------------------------------------------

check: lint test build ## What CI checks: lint, host tests, firmware build
	cd nsctl && uv run --locked nsctl --help >/dev/null

clean: ## Remove the firmware build directories
	rm -rf firmware/build firmware/build-*

# --- Legacy (gRPC server, to be removed) ------------------------------------------------------------------------

proto:
	uv run python -m grpc_tools.protoc -Iprotos --python_out=ns_controller/pb --pyi_out=ns_controller/pb --grpc_python_out=ns_controller/pb protos/ns_controller.proto
	sed -i '' 's/^import ns_controller_pb2/from . import ns_controller_pb2/' ns_controller/pb/ns_controller_pb2_grpc.py
