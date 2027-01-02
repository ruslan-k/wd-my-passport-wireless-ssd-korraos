KORRA_WEBD_VERSION = 1.10.0
KORRA_WEBD_SITE = $(BR2_EXTERNAL_KORRAOS_PATH)/../src/korra-webd
KORRA_WEBD_SITE_METHOD = local
KORRA_WEBD_LICENSE = MIT
KORRA_WEBD_DEPENDENCIES = gnutls zlib zstd xz sqlite

define KORRA_WEBD_BUILD_CMDS
	rm -f $(@D)/korra-webd
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) all CC="$(TARGET_CC)" \
		CFLAGS="$(TARGET_CFLAGS) -O2 -flto=auto -Wall -Wextra -std=gnu11 -D_FILE_OFFSET_BITS=64 -DKORRA_TLS -DKORRA_ZSTD -DKORRA_LZMA -DKORRA_SQLITE" \
		LDFLAGS="$(TARGET_LDFLAGS) -flto=auto -lcrypt -lgnutls -lz -lm -lzstd -llzma -lsqlite3" \
		TLS_CFLAGS="" TLS_LDFLAGS="" \
		ZSTD_CFLAGS="" ZSTD_LDFLAGS="" \
		LZMA_CFLAGS="" LZMA_LDFLAGS="" \
		SQLITE_CFLAGS="" SQLITE_LDFLAGS=""
endef

define KORRA_WEBD_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/korra-webd $(TARGET_DIR)/usr/sbin/korra-webd
	mkdir -p $(TARGET_DIR)/usr/share/korraos/webui
	cp -a $(BR2_EXTERNAL_KORRAOS_PATH)/../webui/* $(TARGET_DIR)/usr/share/korraos/webui/
endef

$(eval $(generic-package))
