# Build, wrap and flash Vindstille. Run `make` for the list of targets.
# Override defaults on the command line, for example `make firmware FW_VERSION=2`.

IMAGE      ?= vindstille-fw
PLATFORM   ?= linux/amd64
FW_VERSION ?= 1
PART       ?= MGM210L022JNF
OTA_NAME   ?= vindstille-v$(FW_VERSION)
OTA_DIR    ?= ota

APP_HEX := gen/build/debug/vindstille.hex
BTL_HEX := gen-btl/build/debug/vindstille-bootloader.hex
DOCKER  := docker run --platform $(PLATFORM) --rm -v "$(CURDIR)":/build

# SWD flashing with OpenOCD. The defaults suit a Raspberry Pi 1-4 driving the pads
# from its GPIO header (SWCLK on GPIO26, SWDIO on GPIO19, no reset wire).
# For another probe, set OPENOCD_IF, for example OPENOCD_IF="-f interface/cmsis-dap.cfg".
# Series 2 flash needs a recent OpenOCD built from source (see README).
OPENOCD    ?= openocd
OPENOCD_IF ?= -f interface/raspberrypi-native.cfg -c "adapter gpio swclk 26" -c "adapter gpio swdio 19"
OPENOCD_CMD = $(OPENOCD) $(OPENOCD_IF) -c "transport select swd" -f target/silabs/xg21.cfg -c init -c halt

.DEFAULT_GOAL := help
.PHONY: help image firmware bootloader ota index flash flash-app clean

# Keep standalone packaging and indexing available for existing build output.
ifneq ($(filter image,$(MAKECMDGOALS)),)
firmware bootloader: | image
endif
ifneq ($(filter firmware,$(MAKECMDGOALS)),)
ota flash flash-app: | firmware
endif
ifneq ($(filter bootloader,$(MAKECMDGOALS)),)
flash: | bootloader
endif
ifneq ($(filter ota,$(MAKECMDGOALS)),)
index: | ota
endif

help: ## list the targets
	@grep -E '^[a-z-]+:.*## ' $(MAKEFILE_LIST) | awk -F':.*## ' '{printf "  %-11s %s\n", $$1, $$2}'
	@echo
	@echo "  First time:   make image firmware bootloader flash FW_VERSION=1"
	@echo "  OTA update:   make firmware ota index FW_VERSION=2"

image: ## build the toolchain docker image (needs dl/slc_cli_linux.zip)
	@test -f dl/slc_cli_linux.zip || { echo "Put slc_cli_linux.zip from silabs.com in dl/ first (see README)."; exit 1; }
	docker build --platform $(PLATFORM) -t $(IMAGE) .

firmware: ## build the application hex (FW_VERSION=N)
	rm -rf gen
	$(DOCKER) -e FW_VERSION=$(FW_VERSION) -e PART=$(PART) $(IMAGE) bash /build/build_in_container.sh
	@ls -l $(APP_HEX)

bootloader: ## build the Gecko bootloader hex (needed once, for the first flash)
	rm -rf gen-btl
	# The linker target also emits the HEX used for direct SWD programming.
	# The SDK post-build target packages separate bootloader upgrade images.
	$(DOCKER) $(IMAGE) bash -c 'slc signature trust --sdk "$$SI_SDK" >/dev/null 2>&1; \
	  slc generate /build/bootloader/vindstille-bootloader.slcp -d /build/gen-btl -o makefile --with $(PART) --sdk-package-path "$$SI_SDK" --force && \
	  make -C /build/gen-btl -f vindstille-bootloader.Makefile --assume-old=post-build -j"$$(nproc)" ARM_GCC_DIR="$$ARM_GCC_DIR"'
	@ls -l $(BTL_HEX)

ota: ## wrap the built app into ota/vindstille-vN.ota and .gbl
	@mkdir -p $(OTA_DIR)
	python3 tools/make_ota.py $(APP_HEX) $(OTA_DIR)/$(OTA_NAME) --version $(FW_VERSION)

index: ## write ota/index.json for Zigbee2MQTT
	python3 tools/make_index.py $(OTA_DIR)

flash: ## first install over SWD: bootloader + app, then clear the OTA slot
	$(OPENOCD_CMD) -c "program $(BTL_HEX) verify" -c "program $(APP_HEX) verify" \
	  -c "flash erase_address 0x84000 0x70000" -c "reset run" -c shutdown

flash-app: ## reflash only the app over SWD (keeps pairing), then clear the OTA slot
	$(OPENOCD_CMD) -c "program $(APP_HEX) verify" \
	  -c "flash erase_address 0x84000 0x70000" -c "reset run" -c shutdown

clean: ## remove build output
	rm -rf gen gen-btl $(OTA_DIR)
