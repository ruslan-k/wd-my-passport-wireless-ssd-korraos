################################################################################
#
# korra-syncthing
#
################################################################################

KORRA_SYNCTHING_VERSION = 2.2.0
KORRA_SYNCTHING_SITE = https://github.com/syncthing/syncthing/releases/download/v$(KORRA_SYNCTHING_VERSION)
KORRA_SYNCTHING_SOURCE = syncthing-linux-arm-v$(KORRA_SYNCTHING_VERSION).tar.gz
KORRA_SYNCTHING_LICENSE = MPL-2.0
KORRA_SYNCTHING_LICENSE_FILES = LICENSE.txt

define KORRA_SYNCTHING_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/syncthing $(TARGET_DIR)/usr/bin/syncthing
endef

$(eval $(generic-package))
