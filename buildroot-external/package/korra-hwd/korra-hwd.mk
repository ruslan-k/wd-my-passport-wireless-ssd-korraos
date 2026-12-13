KORRA_HWD_VERSION = 1.0.10
KORRA_HWD_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-hwd
KORRA_HWD_SITE_METHOD = local
KORRA_HWD_LICENSE = MIT

define KORRA_HWD_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) clean all CC="$(TARGET_CC)" CFLAGS="$(TARGET_CFLAGS) -O2 -Wall -Wextra -std=gnu11"
endef

define KORRA_HWD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-hwd $(TARGET_DIR)/usr/sbin/korra-hwd
endef

$(eval $(generic-package))
