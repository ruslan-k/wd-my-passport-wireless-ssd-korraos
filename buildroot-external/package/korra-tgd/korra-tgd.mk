################################################################################
#
# korra-tgd
#
################################################################################

KORRA_TGD_VERSION = 1.0.0
KORRA_TGD_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-tgd
KORRA_TGD_SITE_METHOD = local
KORRA_TGD_LICENSE = MIT
KORRA_TGD_DEPENDENCIES = libcurl

define KORRA_TGD_BUILD_CMDS
	rm -f $(@D)/korra-tgd
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -Werror -std=gnu11 -D_FILE_OFFSET_BITS=64" \
		CURL_CFLAGS="" CURL_LDFLAGS="-lcurl" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto -lpthread"
endef

define KORRA_TGD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-tgd $(TARGET_DIR)/usr/sbin/korra-tgd
endef

$(eval $(generic-package))
