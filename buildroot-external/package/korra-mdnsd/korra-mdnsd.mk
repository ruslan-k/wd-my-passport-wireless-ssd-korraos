KORRA_MDNSD_VERSION = 1.0.12
KORRA_MDNSD_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-mdnsd
KORRA_MDNSD_SITE_METHOD = local
KORRA_MDNSD_LICENSE = MIT

define KORRA_MDNSD_BUILD_CMDS
	rm -f $(@D)/korra-mdnsd
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -std=gnu11" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto"
endef

define KORRA_MDNSD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-mdnsd $(TARGET_DIR)/usr/sbin/korra-mdnsd
endef

$(eval $(generic-package))
