KORRA_SNTP_VERSION = 1.0.12
KORRA_SNTP_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-sntp
KORRA_SNTP_SITE_METHOD = local
KORRA_SNTP_LICENSE = MIT

define KORRA_SNTP_BUILD_CMDS
	rm -f $(@D)/korra-sntp
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -std=gnu11" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto"
endef

define KORRA_SNTP_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-sntp $(TARGET_DIR)/usr/sbin/korra-sntp
endef

$(eval $(generic-package))
