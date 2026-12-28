# SPDX-License-Identifier: GPL-2.0-only

include $(TOPDIR)/rules.mk

PKG_NAME:=xc220-tools
PKG_VERSION:=1.0.0
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only
PKG_MAINTAINER:=Sanjay Ravindran <mail2snjyrvndrn@gmail.com>

include $(INCLUDE_DIR)/package.mk

define Package/xc220-tools
  SECTION:=utils
  CATEGORY:=Utilities
  SUBMENU:=Airoha
  TITLE:=TP-Link XC220-G3v v2 full hardware utility & FXS VoIP suite
  DEPENDS:=@TARGET_airoha +ucode +ucode-mod-fs +ucode-mod-uci +tc-tiny +kmod-sched-core +kmod-sched-ets +kmod-nft-bridge +kmod-crypto-user +kmod-en75xx-slic-si3219x +en75xx-proslic-firmware +rpcd
endef

define Package/xc220-tools/description
 Unified hardware management CLI (xc220ctl), FXS1 Si32192 ProSLIC CLI (xc220-fxs),
 lightweight G.711 SIP/RTP daemon (xc220-sipd), L2 switch loop detector (xc220-loopd),
 and factory misc/EIP-93 AF_ALG helper (xc220-hw-helper) for EN7528 XC220-G3v v2.
endef

define Package/xc220-tools/conffiles
/etc/config/xc220_hw
/etc/config/xc220_qos
/etc/config/xc220_voip
/etc/config/xc220_isp
endef

define Package/luci-app-xc220
  SECTION:=luci
  CATEGORY:=LuCI
  SUBMENU:=3. Applications
  TITLE:=LuCI interface for XC220 hardware telemetry, FXS1 VoIP, and HW QoS
  PKGARCH:=all
  DEPENDS:=+luci-base +xc220-tools
endef

define Build/Prepare
	rm -rf $(PKG_BUILD_DIR)
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src $(PKG_BUILD_DIR)/
	$(CP) ./include $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -Werror -O2 \
		-I$(PKG_BUILD_DIR)/include \
		-o $(PKG_BUILD_DIR)/xc220-fxs \
		$(PKG_BUILD_DIR)/src/xc220_fxs.c $(PKG_BUILD_DIR)/src/dtmf_codec.c \
		$(TARGET_LDFLAGS) -lm
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -Werror -O2 \
		-I$(PKG_BUILD_DIR)/include \
		-o $(PKG_BUILD_DIR)/xc220-sipd \
		$(PKG_BUILD_DIR)/src/xc220_sipd.c $(PKG_BUILD_DIR)/src/dtmf_codec.c \
		$(TARGET_LDFLAGS) -lm
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -Werror -O2 \
		-o $(PKG_BUILD_DIR)/xc220-loopd \
		$(PKG_BUILD_DIR)/src/xc220_loopd.c $(TARGET_LDFLAGS)
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -Werror -O2 \
		-o $(PKG_BUILD_DIR)/xc220-hw-helper \
		$(PKG_BUILD_DIR)/src/xc220_hw_helper.c $(TARGET_LDFLAGS)
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra -Werror -O2 \
		-o $(PKG_BUILD_DIR)/xc220-bob \
		$(PKG_BUILD_DIR)/src/xc220_bob.c $(TARGET_LDFLAGS) -lm
endef

define Package/xc220-tools/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/config $(1)/etc/init.d $(1)/etc/uci-defaults $(1)/etc/sysctl.d $(1)/etc/hotplug.d/iface $(1)/etc/hotplug.d/net
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/xc220-fxs $(1)/usr/sbin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/xc220-sipd $(1)/usr/sbin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/xc220-loopd $(1)/usr/sbin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/xc220-hw-helper $(1)/usr/sbin/
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/xc220-bob $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/usr/sbin/xc220ctl $(1)/usr/sbin/
	$(INSTALL_BIN) ./files/usr/sbin/xc220-autoxpon $(1)/usr/sbin/
	$(INSTALL_CONF) ./files/etc/config/xc220_hw $(1)/etc/config/
	$(INSTALL_CONF) ./files/etc/config/xc220_qos $(1)/etc/config/
	$(INSTALL_CONF) ./files/etc/config/xc220_voip $(1)/etc/config/
	$(INSTALL_CONF) ./files/etc/config/xc220_isp $(1)/etc/config/
	$(INSTALL_BIN) ./files/etc/init.d/xc220-loopd $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/etc/init.d/xc220-qos $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/etc/init.d/xc220-sipd $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/etc/init.d/xc220-bob $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/etc/init.d/xc220-hw $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/etc/init.d/xc220-autoxpon $(1)/etc/init.d/
	$(INSTALL_BIN) ./files/etc/hotplug.d/iface/90-xc220-wan-led $(1)/etc/hotplug.d/iface/
	$(INSTALL_BIN) ./files/etc/hotplug.d/net/90-xc220-wlan-led $(1)/etc/hotplug.d/net/
	$(INSTALL_BIN) ./files/etc/uci-defaults/95-xc220-soc-tune $(1)/etc/uci-defaults/
	$(INSTALL_DATA) ./files/etc/sysctl.d/99-xc220-perf.conf $(1)/etc/sysctl.d/
endef

define Package/luci-app-xc220/install
	$(INSTALL_DIR) $(1)/usr/libexec/rpcd $(1)/usr/share/rpcd/acl.d \
		$(1)/usr/share/luci/menu.d \
		$(1)/www/luci-static/resources/view/xc220
	$(INSTALL_BIN) ./files/usr/libexec/rpcd/xc220 $(1)/usr/libexec/rpcd/
	$(INSTALL_DATA) ./files/usr/share/rpcd/acl.d/luci-app-xc220.json $(1)/usr/share/rpcd/acl.d/
	$(INSTALL_DATA) ./files/usr/share/luci/menu.d/luci-app-xc220.json $(1)/usr/share/luci/menu.d/
	$(INSTALL_DATA) ./htdocs/luci-static/resources/view/xc220/*.js \
		$(1)/www/luci-static/resources/view/xc220/
endef

$(eval $(call BuildPackage,xc220-tools))
$(eval $(call BuildPackage,luci-app-xc220))
