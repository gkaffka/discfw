################################################################################
#
# font-droid-fallback
#
################################################################################

FONT_DROID_FALLBACK_VERSION = 6.0.1r16
FONT_DROID_FALLBACK_SITE = http://deb.debian.org/debian/pool/main/f/fonts-android
FONT_DROID_FALLBACK_SOURCE = fonts-android_$(FONT_DROID_FALLBACK_VERSION).orig.tar.gz
FONT_DROID_FALLBACK_STRIP_COMPONENTS = 0
FONT_DROID_FALLBACK_LICENSE = Apache-2.0
FONT_DROID_FALLBACK_LICENSE_FILES = NOTICE

# Not DroidSansFallbackFull.ttf: it has more rare Han characters, but almost no Hangul syllables.
define FONT_DROID_FALLBACK_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/DroidSansFallback.ttf $(TARGET_DIR)/usr/share/fonts/droid/DroidSansFallback.ttf
endef

$(eval $(generic-package))
