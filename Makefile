BR_VERSION := 2026.02.3
BR_SHA256 := 5a59e7501b0b4ec52c41f4bfa79412320e0b37eae5f719605a258e8d0c6fc7fb
BR_TARBALL := dl/buildroot-$(BR_VERSION).tar.xz

TOP := $(CURDIR)
BR := $(TOP)/buildroot
ifeq ($(MAINLINE),1)
OUT := $(TOP)/output-mainline
EXTERNALS := $(TOP):$(TOP)/mainline
DEFCONFIG_FILE := $(OUT)/disc_mainline_defconfig
DEFCONFIG_GOAL := defconfig BR2_DEFCONFIG=$(DEFCONFIG_FILE)
else
OUT := $(TOP)/output
EXTERNALS := $(TOP)
DEFCONFIG_FILE := configs/disc_defconfig
DEFCONFIG_GOAL := disc_defconfig
endif
BRMAKE := $(MAKE) -C $(BR) O=$(OUT) BR2_EXTERNAL=$(EXTERNALS)
PATCHES := $(sort $(wildcard $(TOP)/patches/buildroot/*.patch))
FLASHER_BIN := $(or $(CARGO_TARGET_DIR),$(TOP)/flasher-app/target)/release/discfw-flasher
FLASHER ?= $(if $(wildcard $(FLASHER_BIN)),$(FLASHER_BIN),discfw-flasher)

.PHONY: all defconfig menuconfig savedefconfig clean distclean flasher flash-full flash-update
all: $(OUT)/.config
	$(BRMAKE)

$(BR_TARBALL):
	mkdir -p dl
	wget -O $@.tmp https://buildroot.org/downloads/buildroot-$(BR_VERSION).tar.xz
	mv $@.tmp $@

$(BR)/.disc-patched: $(BR_TARBALL) $(PATCHES)
	echo "$(BR_SHA256)  $(BR_TARBALL)" | sha256sum -c -
	rm -rf $(BR)
	mkdir -p $(BR)
	tar -xf $(BR_TARBALL) -C $(BR) --strip-components=1
	for p in $(PATCHES); do patch -d $(BR) -p1 < $$p || exit 1; done
	touch $@

$(OUT)/disc_mainline_defconfig: configs/disc_defconfig mainline/configs/mainline.fragment
	mkdir -p $(OUT)
	cat $^ > $@

$(OUT)/.config: $(BR)/.disc-patched $(DEFCONFIG_FILE)
	$(BRMAKE) $(DEFCONFIG_GOAL)

defconfig: $(BR)/.disc-patched $(DEFCONFIG_FILE)
	$(BRMAKE) $(DEFCONFIG_GOAL)

menuconfig savedefconfig clean: $(BR)/.disc-patched
	$(BRMAKE) $@

distclean:
	rm -rf $(OUT) $(BR)

br-%: $(OUT)/.config
	$(BRMAKE) $*

flasher:
	cargo build --release --manifest-path $(TOP)/flasher-app/Cargo.toml

flash-full: all
	$(FLASHER) install $(OUT)/images/rootfs.squashfs

flash-update: all
	$(FLASHER) update $(OUT)/images/rootfs.squashfs
