KORRA_OTA_VERIFY_VERSION = 1.2.1
KORRA_OTA_VERIFY_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-ota-verify
KORRA_OTA_VERIFY_SITE_METHOD = local
KORRA_OTA_VERIFY_LICENSE = MIT

define KORRA_OTA_VERIFY_BUILD_CMDS
	rm -f $(@D)/korra-ota-verify $(@D)/korra-ota-verify-static
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -std=gnu11 -D_FILE_OFFSET_BITS=64" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto"
	$(TARGET_CC) $(TARGET_CFLAGS) -O2 -Wall -Wextra -std=gnu11 -D_FILE_OFFSET_BITS=64 -static \
		-o $(@D)/korra-ota-verify-static $(@D)/korra-ota-verify.c || true
endef

define KORRA_OTA_VERIFY_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-ota-verify $(TARGET_DIR)/usr/sbin/korra-ota-verify
	if [ -x $(@D)/korra-ota-verify-static ]; then \
		$(INSTALL) -D -m 0755 $(@D)/korra-ota-verify-static $(TARGET_DIR)/usr/sbin/korra-ota-verify-static; \
	fi
endef

$(eval $(generic-package))
