################################################################################
#
# discjump
#
################################################################################

DISCJUMP_VERSION = 0.1
DISCJUMP_SITE = $(BR2_EXTERNAL_DISC_MAINLINE_PATH)/src/discjump
DISCJUMP_SITE_METHOD = local
DISCJUMP_LICENSE = GPL-2.0
DISCJUMP_BOOT = $(BR2_EXTERNAL_DISC_MAINLINE_PATH)/boot

define DISCJUMP_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) CROSS_COMPILE=$(TARGET_CROSS)
endef

define DISCJUMP_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/discjump.ko $(TARGET_DIR)/usr/lib/discfw/kernel/discjump.ko
	$(INSTALL) -D -m 0644 $(DISCJUMP_BOOT)/hop $(TARGET_DIR)/usr/lib/discfw/kernel/hop
	$(INSTALL) -D -m 0644 $(DISCJUMP_BOOT)/inittab.rescue $(TARGET_DIR)/usr/lib/discfw/kernel/inittab.rescue
	$(INSTALL) -D -m 0755 $(DISCJUMP_BOOT)/powerkey $(TARGET_DIR)/usr/lib/discfw/kernel/powerkey
	$(INSTALL) -D -m 0755 $(DISCJUMP_BOOT)/modprobe $(TARGET_DIR)/usr/lib/discfw/kernel/modprobe
	$(INSTALL) -D -m 0755 $(DISCJUMP_BOOT)/usbpower $(TARGET_DIR)/usr/lib/discfw/kernel/usbpower
	$(INSTALL) -D -m 0755 $(DISCJUMP_BOOT)/bootlog $(TARGET_DIR)/usr/lib/discfw/kernel/bootlog
	$(INSTALL) -D -m 0755 $(DISCJUMP_BOOT)/S15mainline $(TARGET_DIR)/etc/init.d/S15mainline
endef

$(eval $(generic-package))
