################################################################################
#
# korra-tailscale
#
################################################################################

KORRA_TAILSCALE_VERSION = 1.106.6
KORRA_TAILSCALE_SITE = https://pkgs.tailscale.com/stable
KORRA_TAILSCALE_SOURCE = tailscale_$(KORRA_TAILSCALE_VERSION)_arm.tgz
KORRA_TAILSCALE_LICENSE = BSD-3-Clause

define KORRA_TAILSCALE_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/tailscaled $(TARGET_DIR)/usr/sbin/tailscaled
	$(INSTALL) -D -m 0755 $(@D)/tailscale $(TARGET_DIR)/usr/bin/tailscale
endef

$(eval $(generic-package))
