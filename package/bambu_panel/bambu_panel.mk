################################################################################
#
# bambu_panel
#
################################################################################

BAMBU_PANEL_VERSION = 0.1
BAMBU_PANEL_SITE = $(TOPDIR)/package/bambu_panel/src
BAMBU_PANEL_SITE_METHOD = local
BAMBU_PANEL_DEPENDENCIES = libdrm lvgl mosquitto cjson libopenssl jpeg-turbo
BAMBU_PANEL_CONF_OPTS = -DCMAKE_BUILD_TYPE=Release

define BAMBU_PANEL_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/bambu_panel $(TARGET_DIR)/usr/bin/bambu_panel
	$(INSTALL) -D -m 0644 $(@D)/ca.pem \
		$(TARGET_DIR)/usr/share/bambu_panel/ca.pem
	$(INSTALL) -D -m 0644 $(@D)/bambulab.txt.example \
		$(TARGET_DIR)/assets/bambulab.txt.example
endef

$(eval $(cmake-package))
