KORRA_DEBRIDD_VERSION = 1.5.0
KORRA_DEBRIDD_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-debridd
KORRA_DEBRIDD_SITE_METHOD = local
KORRA_DEBRIDD_LICENSE = MIT
KORRA_DEBRIDD_DEPENDENCIES = gnutls libarchive xz libcurl sqlite zlib zstd

define KORRA_DEBRIDD_BUILD_CMDS
	rm -f $(@D)/korra-debridd
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -std=gnu11 -D_FILE_OFFSET_BITS=64 -DKORRA_TLS" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto -lpthread -lgnutls" \
		TLS_CFLAGS="" TLS_LDFLAGS=""
endef

define KORRA_DEBRIDD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-debridd $(TARGET_DIR)/usr/sbin/korra-debridd
	$(INSTALL) -D -m 0755 $(@D)/korra-rucache $(TARGET_DIR)/usr/sbin/korra-rucache
endef

$(eval $(generic-package))
