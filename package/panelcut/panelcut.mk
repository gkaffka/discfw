################################################################################
#
# panelcut
#
################################################################################

PANELCUT_VERSION = 0.1
PANELCUT_SITE = $(BR2_EXTERNAL_DISC_PATH)/src/panelcut
PANELCUT_SITE_METHOD = local
PANELCUT_LICENSE = GPL-2.0

define PANELCUT_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) CROSS_COMPILE=$(TARGET_CROSS)
endef

define PANELCUT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/panelcut.ko $(TARGET_DIR)/usr/lib/discfw/panelcut.ko
endef

$(eval $(generic-package))
