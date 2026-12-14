KORRA_SLSKD_VERSION = 1.0.13
KORRA_SLSKD_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-slskd
KORRA_SLSKD_SITE_METHOD = local
KORRA_SLSKD_LICENSE = MIT
KORRA_SLSKD_DEPENDENCIES = zlib

define KORRA_SLSKD_BUILD_CMDS
	rm -f $(@D)/korra-slskd
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -std=gnu11 -D_FILE_OFFSET_BITS=64" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto -lz"
endef

define KORRA_SLSKD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-slskd $(TARGET_DIR)/usr/sbin/korra-slskd
endef

$(eval $(generic-package))
