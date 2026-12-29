################################################################################
#
# korra-cloudd
#
################################################################################

KORRA_CLOUDD_VERSION = 1.0.0
KORRA_CLOUDD_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-cloudd
KORRA_CLOUDD_SITE_METHOD = local
KORRA_CLOUDD_LICENSE = MIT
KORRA_CLOUDD_DEPENDENCIES = libcurl sqlite

define KORRA_CLOUDD_BUILD_CMDS
	rm -f $(@D)/korra-cloudd
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64" \
		CURL_CFLAGS="" CURL_LDFLAGS="-lcurl" \
		SQLITE_CFLAGS="" SQLITE_LDFLAGS="-lsqlite3" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto"
endef

define KORRA_CLOUDD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-cloudd $(TARGET_DIR)/usr/sbin/korra-cloudd
endef

$(eval $(generic-package))
