################################################################################
#
# korra-cloudflared
#
################################################################################

KORRA_CLOUDFLARED_VERSION = 2026.12.2
KORRA_CLOUDFLARED_SITE = https://github.com/cloudflare/cloudflared/releases/download/$(KORRA_CLOUDFLARED_VERSION)
KORRA_CLOUDFLARED_SOURCE = cloudflared-linux-arm
KORRA_CLOUDFLARED_LICENSE = Apache-2.0

define KORRA_CLOUDFLARED_EXTRACT_CMDS
	cp -f $(KORRA_CLOUDFLARED_DL_DIR)/$(KORRA_CLOUDFLARED_SOURCE) $(@D)/cloudflared
endef

define KORRA_CLOUDFLARED_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/cloudflared $(TARGET_DIR)/usr/sbin/cloudflared
endef

$(eval $(generic-package))
