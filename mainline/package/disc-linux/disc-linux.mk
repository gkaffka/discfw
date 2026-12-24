################################################################################
#
# disc-linux
#
################################################################################

DISC_LINUX_VERSION = 7.4
DISC_LINUX_SOURCE = linux-$(DISC_LINUX_VERSION).tar.gz
DISC_LINUX_SITE = https://git.kernel.org/torvalds/t
DISC_LINUX_LICENSE = GPL-2.0
DISC_LINUX_LICENSE_FILES = COPYING
DISC_LINUX_DEPENDENCIES = disc-radio-firmware discjump host-bison host-flex host-libopenssl
DISC_LINUX_TARGET = $(TARGET_DIR)/usr/lib/discfw/kernel

# git.kernel.org compresses its snapshots on the fly: check the tar stream (= git archive of v7.4), not the .gz
DISC_LINUX_TAR_SHA256 = 4161d838c96514d4624b47b110e30a3244ceb2b072d74bea8194decfd93a5f43

DISC_LINUX_NEEDS = DEVMEM COMPAT_32BIT_TIME SQUASHFS_LZO MIPS_O32_FP64_SUPPORT MTD_BLOCK_BBT_RO BT_RFCOMM

DISC_LINUX_KMAKE = $(HOST_MAKE_ENV) KBUILD_BUILD_USER=discfw KBUILD_BUILD_HOST=discfw $(MAKE) -C $(@D) ARCH=mips CROSS_COMPILE=$(TARGET_CROSS) HOSTCC="$(HOSTCC) $(HOST_CFLAGS) $(HOST_LDFLAGS)"

define DISC_LINUX_EXTRACT_CMDS
	echo "$(DISC_LINUX_TAR_SHA256)  -" > $(@D)/.tar.sha256
	gzip -dc $(DISC_LINUX_DL_DIR)/$(DISC_LINUX_SOURCE) | sha256sum -c $(@D)/.tar.sha256
	gzip -dc $(DISC_LINUX_DL_DIR)/$(DISC_LINUX_SOURCE) | $(TAR) --strip-components=1 -C $(@D) $(TAR_OPTIONS) -
endef

define DISC_LINUX_BUILD_CMDS
	$(DISC_LINUX_KMAKE) snowsky_disc_defconfig
	for o in $(DISC_LINUX_NEEDS); do \
		grep -qx "CONFIG_$$o=y" $(@D)/.config || { echo "disc-linux: CONFIG_$$o must be y" >&2; exit 1; }; \
	done
	$(DISC_LINUX_KMAKE) -j$(PARALLEL_JOBS) vmlinux modules
	$(TARGET_OBJCOPY) -O binary -R .reginfo -R .notes -R .note -R .comment -R .mdebug -R .note.gnu.build-id -R .MIPS.abiflags $(@D)/vmlinux $(@D)/vmlinux.bin
	$(TARGET_READELF) -h $(@D)/vmlinux | sed -n 's/.*Entry point address: *//p' > $(@D)/entry
	$(TARGET_CROSS)strings $(@D)/vmlinux | grep -m1 '^Linux version ' > $(@D)/version
endef

define DISC_LINUX_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/vmlinux.bin $(DISC_LINUX_TARGET)/vmlinux.bin
	$(INSTALL) -D -m 0644 $(@D)/entry $(DISC_LINUX_TARGET)/entry
	$(INSTALL) -D -m 0644 $(@D)/version $(DISC_LINUX_TARGET)/version
	rm -rf $(DISC_LINUX_TARGET)/modules
	mkdir -p $(DISC_LINUX_TARGET)/modules
	find $(@D) -name '*.ko' -exec cp {} $(DISC_LINUX_TARGET)/modules/ \;
	$(TARGET_STRIP) --strip-debug $(DISC_LINUX_TARGET)/modules/*.ko
endef

$(eval $(generic-package))
