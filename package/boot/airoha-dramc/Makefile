# SPDX-License-Identifier: GPL-2.0-only
#
# Vendored from Sirherobrine23/mips_dramc (GPL-2.0-only)
# Upstream commit: 42060f85b9d4a93689d7155140543216997e1f47 (2026-11-26)
# Vendored in-tree so builds do not depend on external third-party Git hosts.

include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/kernel.mk

PKG_NAME:=airoha-dramc
PKG_VERSION:=2026.11.26
PKG_RELEASE:=2

AIROHA_DRAMC_DATE:=2026-11-26
AIROHA_DRAMC_REV:=42060f85b9d4a93689d7155140543216997e1f47

PKG_BUILD_DEPENDS:=airoha-dramc/host
PKG_BUILD_PARALLEL:=1
HOST_BUILD_PARALLEL:=1

include $(INCLUDE_DIR)/package.mk
include $(INCLUDE_DIR)/host-build.mk

AIROHA_OUT:=$(PKG_BUILD_DIR)/out
AIROHA_HOST_OUT:=$(HOST_BUILD_DIR)/out

define Package/airoha-dramc
  SECTION:=boot
  CATEGORY:=Boot Loaders
  TITLE:=Airoha/Econet DRAM initialization and TCBoot
  URL:=https://github.com/SanjayRavindran/tplink-xc220-g3v-v2-openwrt
  DEPENDS:=@(TARGET_airoha_en751221||TARGET_airoha_en751627||TARGET_airoha_en7528)
  DEFAULT:=y
  HIDDEN:=1
endef

define Host/Prepare
	mkdir -p $(HOST_BUILD_DIR)
	$(CP) ./src/. $(HOST_BUILD_DIR)/
endef

define Host/Compile
	+$(MAKE) -C $(HOST_BUILD_DIR) \
		O="$(AIROHA_HOST_OUT)" \
		HOSTCC="$(HOSTCC)" \
		HOSTCFLAGS="$(HOST_CFLAGS) -Wall -Wextra -Werror -std=c11" \
		hosttools
endef

define Host/Install
	$(INSTALL_DIR) $(STAGING_DIR_HOST)/bin
	$(INSTALL_BIN) \
		$(AIROHA_HOST_OUT)/host/econet-image \
		$(STAGING_DIR_HOST)/bin/econet-image
endef

AIROHA_MAKE_FLAGS = \
	O="$(AIROHA_OUT)" \
	CROSS_COMPILE="$(TARGET_CROSS)" \
	HOST_TOOL="$(STAGING_DIR_HOST)/bin/econet-image" \
	PLAIN_VERSION="$(AIROHA_DRAMC_DATE)-$(AIROHA_DRAMC_REV)"

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/. $(PKG_BUILD_DIR)/
endef

define Build/Configure
endef

define Build/Compile
	+$(MAKE) $(PKG_JOBS) -C $(PKG_BUILD_DIR) \
		$(AIROHA_MAKE_FLAGS) \
		$(SUBTARGET) \
		$(SUBTARGET)-tcboot
endef

define Build/InstallDev
	$(INSTALL_DIR) $(STAGING_DIR_IMAGE)

	$(INSTALL_DATA) \
		$(AIROHA_OUT)/$(SUBTARGET)/$(SUBTARGET)-dramc.bin \
		$(STAGING_DIR_IMAGE)/$(SUBTARGET)-dramc.bin

	$(INSTALL_DATA) \
		$(AIROHA_OUT)/$(SUBTARGET)/tcboot.bin \
		$(STAGING_DIR_IMAGE)/$(SUBTARGET)-tcboot.bin

	$(INSTALL_DATA) \
		$(AIROHA_OUT)/$(SUBTARGET)/bootext.bin \
		$(STAGING_DIR_IMAGE)/$(SUBTARGET)_bootext.bin
endef

define Package/airoha-dramc/install
endef

$(eval $(call HostBuild))
$(eval $(call BuildPackage,airoha-dramc))
