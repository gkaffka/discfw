include $(sort $(wildcard $(BR2_EXTERNAL_DISC_PATH)/package/*/*.mk))

DEJAVU_LICENSE = Bitstream Vera License, public domain

DISC_PACKAGES_TSV = $(TARGET_DIR)/usr/share/discfw/packages.tsv
DISC_PACKAGES_SKIP = host-% discd discfw-ota discrtp discsys discui libdisc linux-headers panelcut
disc-pkg-var = $(subst ','\'',$($(call UPPERCASE,$(1))_$(2)))

define DISC_PACKAGES_LIST
	mkdir -p $(dir $(DISC_PACKAGES_TSV))
	{ printf 'buildroot %s\tGPL-2.0+\n' '$(BR2_VERSION)'; $(foreach p,$(filter-out $(DISC_PACKAGES_SKIP),$(PACKAGES)),$(if $(call disc-pkg-var,$(p),VERSION),printf '%s %s\t%s\n' '$(p)' '$(call disc-pkg-var,$(p),VERSION)' '$(or $(call disc-pkg-var,$(p),LICENSE),unknown)';)) } | sed -E 's/ ([0-9a-f]{7})[0-9a-f]{33}\t/ \1\t/' | sort > $(DISC_PACKAGES_TSV)
endef
TARGET_FINALIZE_HOOKS += DISC_PACKAGES_LIST
